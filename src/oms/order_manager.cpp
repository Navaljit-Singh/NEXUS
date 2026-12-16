#include <nexus/oms/order_manager.hpp>
#include <nexus/core/time.hpp>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <vector>

namespace nexus::oms {

// ---------------------------------------------------------------------------
// Order helpers
// ---------------------------------------------------------------------------

bool Order::is_terminal() const noexcept {
    return status == nexus::core::OrderStatus::Filled    ||
           status == nexus::core::OrderStatus::Cancelled ||
           status == nexus::core::OrderStatus::Rejected  ||
           status == nexus::core::OrderStatus::Expired;
}

// ---------------------------------------------------------------------------
// OrderManager
// ---------------------------------------------------------------------------

OrderManager::OrderManager(nexus::risk::RiskManager& risk_mgr,
                           OnOrderUpdate on_update,
                           ExecutionHandler exec_handler)
    : risk_mgr_(risk_mgr)
    , on_update_cb_(std::move(on_update))
    , exec_handler_(std::move(exec_handler)) {
    orders_.reserve(4096);
}

void OrderManager::set_execution_handler(ExecutionHandler handler) {
    std::lock_guard<std::mutex> lk(mutex_);
    exec_handler_ = std::move(handler);
}

nexus::core::OrderId OrderManager::submit_order(nexus::core::InstrumentId instrument_id,
                                                 nexus::core::Side         side,
                                                 nexus::core::OrderType    type,
                                                 nexus::core::Price        price,
                                                 nexus::core::Quantity     qty,
                                                 nexus::core::Price        ref_price) {
    // Risk check (non-blocking — no mutex needed here)
    const auto result = risk_mgr_.check_order(instrument_id, side, price, qty, ref_price);
    if (result != nexus::risk::RiskCheckResult::Approved) {
        if (result == nexus::risk::RiskCheckResult::KillSwitch ||
            result == nexus::risk::RiskCheckResult::RejectedDailyLoss) {
            NEXUS_LOG_CRIT("Order blocked by risk: ", nexus::risk::to_string(result));
        } else {
            NEXUS_LOG_WARN("Order rejected by risk: ", nexus::risk::to_string(result));
        }
        return 0;
    }

    // Allocate order ID
    const nexus::core::OrderId oid = next_order_id_.fetch_add(1, std::memory_order_relaxed);

    Order order;
    order.order_id      = oid;
    order.instrument_id = instrument_id;
    order.side          = side;
    order.type          = type;
    order.quantity      = qty;
    order.limit_price   = price;
    order.status        = nexus::core::OrderStatus::PendingNew;
    order.created_ts    = nexus::core::TimeUtil::epoch_ns();
    order.client_order_id = "nx_" + std::to_string(oid);

    {
        std::lock_guard<std::mutex> lk(mutex_);
        orders_.emplace(oid, order);
    }

    // Notify risk that a new open order exists
    risk_mgr_.on_order_opened();

    // Transition to New and fire callback
    Order order_snapshot;
    ExecutionHandler handler_copy;
    {
        std::lock_guard<std::mutex> lk(mutex_);
        auto& o  = orders_.at(oid);
        o.status = nexus::core::OrderStatus::New;
        order_snapshot = o;
        handler_copy   = exec_handler_;
    }

    if (on_update_cb_) {
        on_update_cb_(order_snapshot);
    }
    if (handler_copy) {
        handler_copy(order_snapshot, *this);
    }

    return oid;
}

void OrderManager::set_exchange_order_id(nexus::core::OrderId order_id,
                                         std::string exchange_order_id) {
    std::lock_guard<std::mutex> lk(mutex_);
    auto it = orders_.find(order_id);
    if (it != orders_.end()) {
        it->second.exchange_order_id = std::move(exchange_order_id);
        it->second.updated_ts        = nexus::core::TimeUtil::epoch_ns();
    }
}

bool OrderManager::cancel_order(nexus::core::OrderId order_id) {
    std::lock_guard<std::mutex> lk(mutex_);

    auto it = orders_.find(order_id);
    if (it == orders_.end()) return false;

    Order& o = it->second;
    if (o.is_terminal()) return false;

    o.status = nexus::core::OrderStatus::PendingCancel;
    on_update_cb_(o);

    o.status     = nexus::core::OrderStatus::Cancelled;
    o.updated_ts = nexus::core::TimeUtil::epoch_ns();
    on_update_cb_(o);

    risk_mgr_.on_order_closed();
    return true;
}

void OrderManager::on_fill(nexus::core::OrderId  order_id,
                            nexus::core::Price    fill_price,
                            nexus::core::Quantity fill_qty) {
    Order order_snapshot;
    {
        std::lock_guard<std::mutex> lk(mutex_);

        auto it = orders_.find(order_id);
        if (it == orders_.end()) {
            NEXUS_LOG_WARN("on_fill: unknown order_id=", order_id);
            return;
        }

        Order& o = it->second;
        if (o.is_terminal() || fill_qty == 0) {
            return;
        }

        const nexus::core::Quantity applied_qty =
            std::min(fill_qty, o.leaves_qty());

        // Running weighted-average fill price
        const nexus::core::Quantity prev_filled = o.filled_quantity;
        o.filled_quantity += applied_qty;
        o.updated_ts       = nexus::core::TimeUtil::epoch_ns();

        if (o.filled_quantity > 0) {
            const double new_avg = (o.avg_fill_price.to_double() * static_cast<double>(prev_filled) +
                                    fill_price.to_double()       * static_cast<double>(applied_qty))
                                   / static_cast<double>(o.filled_quantity);
            o.avg_fill_price = nexus::core::Price::from_double(new_avg);
        }

        const auto pos_res = position_manager_.on_fill(
            o.instrument_id, o.side, applied_qty, fill_price);
        if (pos_res.realized_delta != 0.0) {
            // Deduct estimated Upstox MIS round-trip statutory + brokerage charges (~0.16% of notional)
            // so RiskManager tracks true net P&L toward the Rs 300 daily loss limit.
            const double est_round_trip_fees =
                fill_price.to_double() * static_cast<double>(applied_qty) * 0.0016;
            risk_mgr_.add_realized_pnl(pos_res.realized_delta - est_round_trip_fees);
        }

        if (o.filled_quantity >= o.quantity) {
            o.status = nexus::core::OrderStatus::Filled;
            risk_mgr_.on_order_closed();
        } else {
            o.status = nexus::core::OrderStatus::PartiallyFilled;
        }

        order_snapshot = o;
    }

    if (on_update_cb_) {
        on_update_cb_(order_snapshot);
    }
}

void OrderManager::on_reject(nexus::core::OrderId order_id, std::string reason) {
    std::lock_guard<std::mutex> lk(mutex_);

    auto it = orders_.find(order_id);
    if (it == orders_.end()) {
        NEXUS_LOG_WARN("on_reject: unknown order_id=", order_id);
        return;
    }

    Order& o = it->second;
    if (o.is_terminal()) {
        return;
    }
    o.status       = nexus::core::OrderStatus::Rejected;
    o.reject_reason = std::move(reason);
    o.updated_ts   = nexus::core::TimeUtil::epoch_ns();

    on_update_cb_(o);
    risk_mgr_.on_order_closed();
}

const Order* OrderManager::find_order(nexus::core::OrderId order_id) const {
    std::lock_guard<std::mutex> lk(mutex_);

    auto it = orders_.find(order_id);
    if (it == orders_.end()) return nullptr;
    return &it->second;
}

std::size_t OrderManager::open_order_count() const noexcept {
    std::lock_guard<std::mutex> lk(mutex_);

    std::size_t count = 0;
    for (const auto& [id, order] : orders_) {
        if (!order.is_terminal()) ++count;
    }
    return count;
}

void OrderManager::mark_cancelled(nexus::core::OrderId order_id) {
    std::lock_guard<std::mutex> lk(mutex_);

    auto it = orders_.find(order_id);
    if (it == orders_.end() || it->second.is_terminal()) {
        return;
    }

    Order& o = it->second;
    o.status = nexus::core::OrderStatus::Cancelled;
    o.updated_ts = nexus::core::TimeUtil::epoch_ns();
    if (on_update_cb_) {
        on_update_cb_(o);
    }
    risk_mgr_.on_order_closed();
}

std::vector<Order> OrderManager::working_orders() const {
    std::lock_guard<std::mutex> lk(mutex_);
    std::vector<Order> out;
    out.reserve(orders_.size());
    for (const auto& [id, order] : orders_) {
        if (!order.is_terminal()) {
            out.push_back(order);
        }
    }
    return out;
}

namespace {

std::string lower_ascii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

enum class ExchangeState { Open, Complete, Rejected, Cancelled };

ExchangeState classify_exchange_status(const std::string& status) {
    const auto lower = lower_ascii(status);
    if (lower.find("reject") != std::string::npos) {
        return ExchangeState::Rejected;
    }
    if (lower.find("not cancel") != std::string::npos) {
        return ExchangeState::Open;
    }
    if (lower.find("cancel") != std::string::npos) {
        return ExchangeState::Cancelled;
    }
    if (lower.find("complete") != std::string::npos || lower == "filled") {
        return ExchangeState::Complete;
    }
    return ExchangeState::Open;
}

} // namespace

void OrderManager::apply_exchange_update(nexus::core::OrderId order_id,
                                         const ExchangeOrderUpdate& update) {
    if (!update.success) {
        NEXUS_LOG_WARN("Order status poll failed for id=", order_id, ": ", update.message);
        return;
    }

    const auto state = classify_exchange_status(update.status);
    nexus::core::Quantity delta = 0;
    nexus::core::Price fill_px{};
    bool do_reject = false;
    bool do_cancel = false;

    {
        std::lock_guard<std::mutex> lk(mutex_);
        auto it = orders_.find(order_id);
        if (it == orders_.end() || it->second.is_terminal()) {
            return;
        }

        const Order& o = it->second;
        if (update.filled_quantity > o.filled_quantity) {
            delta = update.filled_quantity - o.filled_quantity;
            const double new_filled = static_cast<double>(update.filled_quantity);
            const double old_filled = static_cast<double>(o.filled_quantity);
            const double new_avg = update.average_price.raw != 0
                ? update.average_price.to_double()
                : o.limit_price.to_double();
            const double old_avg = o.avg_fill_price.to_double();
            const double incremental =
                (new_avg * new_filled - old_avg * old_filled) / static_cast<double>(delta);
            fill_px = nexus::core::Price::from_double(incremental > 0.0 ? incremental : new_avg);
        } else if (state == ExchangeState::Complete && o.filled_quantity < o.quantity) {
            delta = o.quantity - o.filled_quantity;
            fill_px = update.average_price.raw != 0 ? update.average_price : o.limit_price;
        }

        do_reject = state == ExchangeState::Rejected;
        do_cancel = state == ExchangeState::Cancelled;
    }

    if (delta > 0) {
        on_fill(order_id, fill_px, delta);
    }
    if (do_reject) {
        on_reject(order_id, update.message.empty() ? "exchange rejected" : update.message);
    } else if (do_cancel) {
        mark_cancelled(order_id);
    }
}

} // namespace nexus::oms
