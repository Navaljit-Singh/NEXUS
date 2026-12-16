#include <nexus/strategy/vwap_strategy.hpp>

#include <nexus/core/logger.hpp>
#include <nexus/core/time.hpp>
#include <nexus/oms/order.hpp>

#include <algorithm>
#include <mutex>
#include <unordered_map>

namespace nexus::strategy {

namespace {

struct StrategyRuntimeState {
    double entry_price{0.0};
    int trades_today{0};
    int bars_since_exit{999};
    bool is_open{false};
};

// Keyed by strategy instance pointer + instrument_id so parallel unit tests never collide
struct InstanceKey {
    const void* instance;
    nexus::core::InstrumentId inst_id;

    bool operator==(const InstanceKey& other) const noexcept {
        return instance == other.instance && inst_id == other.inst_id;
    }
};

struct InstanceKeyHash {
    std::size_t operator()(const InstanceKey& k) const noexcept {
        return std::hash<const void*>{}(k.instance) ^ (std::hash<nexus::core::InstrumentId>{}(k.inst_id) << 1);
    }
};

std::mutex& runtime_mu() {
    static std::mutex mu;
    return mu;
}

std::unordered_map<InstanceKey, StrategyRuntimeState, InstanceKeyHash>& runtime_states() {
    static std::unordered_map<InstanceKey, StrategyRuntimeState, InstanceKeyHash> states;
    return states;
}

} // namespace

VwapSessionStrategy::VwapSessionStrategy(Settings settings, OnSignalCallback on_signal)
    : StrategyBase("VWAP_Session")
    , settings_(settings)
    , on_signal_cb_(std::move(on_signal)) {}

void VwapSessionStrategy::on_tick(const nexus::core::TickData&) {}

void VwapSessionStrategy::on_book_update(const nexus::core::BookUpdate&) {}

std::int64_t VwapSessionStrategy::position() const {
    std::lock_guard<std::mutex> lock(state_mu_);
    return position_;
}

void VwapSessionStrategy::on_order_update(const nexus::oms::Order& order) {
    std::lock_guard<std::mutex> lock(state_mu_);
    if (order.status == nexus::core::OrderStatus::PendingNew ||
        order.status == nexus::core::OrderStatus::New) {
        order_working_ = true;
        return;
    }

    if (order.filled_quantity > applied_fill_) {
        const auto delta = order.filled_quantity - applied_fill_;
        applied_fill_ = order.filled_quantity;

        const std::int64_t prev_pos = position_;
        if (order.side == nexus::core::Side::Buy) {
            position_ += static_cast<std::int64_t>(delta);
        } else {
            position_ -= static_cast<std::int64_t>(delta);
        }

        std::lock_guard<std::mutex> rt_lock(runtime_mu());
        auto& rt = runtime_states()[InstanceKey{this, order.instrument_id}];
        if (prev_pos == 0 && position_ != 0 && order.limit_price.raw != 0) {
            rt.entry_price = order.limit_price.to_double();
        }
        rt.is_open = (position_ != 0);
    }

    if (order.is_terminal()) {
        order_working_ = false;
        applied_fill_ = 0;

        std::lock_guard<std::mutex> rt_lock(runtime_mu());
        runtime_states()[InstanceKey{this, order.instrument_id}].is_open = (position_ != 0);
    }
}

void VwapSessionStrategy::on_bar(const nexus::core::BarData& bar) {
    // Skip non-tradable index feeds (zero volume)
    if (bar.volume == 0) {
        return;
    }

    const auto ist = nexus::core::TimeUtil::to_ist(bar.bar_open_ts);
    if (ist.ymd() != session_ymd_) {
        session_ymd_ = ist.ymd();
        saw_open_ = false;
        or_ready_ = false;
        have_opening_range_ = false;
        or_high_ = 0.0;
        or_low_ = 0.0;
        vwap_.reset();

        std::lock_guard<std::mutex> rt_lock(runtime_mu());
        auto& rt = runtime_states()[InstanceKey{this, bar.instrument_id}];
        rt.entry_price = 0.0;
        rt.trades_today = 0;
        rt.bars_since_exit = 999;
        rt.is_open = false;
    }

    const double high = bar.high.to_double();
    const double low = bar.low.to_double();
    const double close = bar.close.to_double();
    if (close <= 0.0) {
        return;
    }

    const double typical = (high + low + close) / 3.0;
    const double volume = static_cast<double>(bar.volume);
    vwap_.update(typical, volume);

    const int minute = ist.minutes_of_day();
    const int range_end = settings_.session_open_minute + settings_.opening_range_minutes;
    if (minute >= settings_.session_open_minute && minute < range_end) {
        saw_open_ = true;
        if (!have_opening_range_) {
            or_high_ = high;
            or_low_ = low;
            have_opening_range_ = true;
        } else {
            or_high_ = std::max(or_high_, high);
            or_low_ = std::min(or_low_, low);
        }
    }
    if (saw_open_ && minute >= range_end) {
        or_ready_ = true;
    }

    std::int64_t pos = 0;
    bool working = false;
    {
        std::lock_guard<std::mutex> lock(state_mu_);
        pos = position_;
        working = order_working_;
    }
    if (working || !vwap_.is_ready() || !or_ready_) {
        return;
    }

    const double vwap = vwap_.value();
    const bool flatten = minute >= settings_.flatten_minute;
    const bool use_dynamic_sizing = (settings_.order_qty == 0);

    SignalResult sig{};
    sig.target_price = bar.close;

    {
        std::lock_guard<std::mutex> rt_lock(runtime_mu());
        auto& rt = runtime_states()[InstanceKey{this, bar.instrument_id}];

        // Enforce 1 concentrated position at a time across live dynamic-sized instances
        bool another_instrument_active = false;
        if (use_dynamic_sizing) {
            for (const auto& [key, other] : runtime_states()) {
                if (key.instance != this && other.is_open) {
                    another_instrument_active = true;
                    break;
                }
            }
        }

        const bool can_enter = (minute >= range_end) &&
                               (minute <= settings_.flatten_minute - 60) && // No new entries after 14:10 IST
                               (rt.trades_today < 2) &&                        // Max 2 trades/day per stock
                               (rt.bars_since_exit >= 3) &&                    // 3-bar cooldown after exit
                               !another_instrument_active;

        if (pos == 0) {
            ++rt.bars_since_exit;
            if (!can_enter) {
                return;
            }

            // Use explicit settings_.order_qty when provided (e.g., unit tests),
            // or dynamic ~Rs 38,000 notional sizing when settings_.order_qty == 0
            constexpr double kTargetNotionalInr = 38000.0;
            const auto qty = use_dynamic_sizing
                ? static_cast<nexus::core::Quantity>(kTargetNotionalInr / close)
                : settings_.order_qty;
            if (qty == 0) {
                return;
            }

            // Require a 0.05% breakout buffer beyond Opening Range to filter false ticks
            if (close > vwap && close > or_high_ * 1.0005) {
                sig.action = SignalResult::Action::Buy;
                sig.quantity = qty;
                sig.reason = "VWAP opening-range breakout long";
                rt.entry_price = close;
                ++rt.trades_today;
                rt.is_open = true;
            } else if (close < vwap && close < or_low_ * 0.9995) {
                sig.action = SignalResult::Action::Sell;
                sig.quantity = qty;
                sig.reason = "VWAP opening-range breakdown short";
                rt.entry_price = close;
                ++rt.trades_today;
                rt.is_open = true;
            } else {
                return;
            }
        } else if (pos > 0) {
            const bool hit_sl = use_dynamic_sizing && (rt.entry_price > 0.0) &&
                                (close <= rt.entry_price * (1.0 - 0.0040)); // -0.40% SL
            const bool hit_tp = use_dynamic_sizing && (rt.entry_price > 0.0) &&
                                (close >= rt.entry_price * (1.0 + 0.0085)); // +0.85% TP
            if (flatten || hit_sl || hit_tp || close < vwap) {
                sig.action = SignalResult::Action::Sell;
                sig.quantity = static_cast<nexus::core::Quantity>(pos);
                sig.reason = flatten ? "VWAP session flatten"
                                     : (hit_tp ? "VWAP take profit"
                                               : (hit_sl ? "VWAP stop loss" : "VWAP cross exit"));
                rt.bars_since_exit = 0;
                rt.is_open = false;
            } else {
                return;
            }
        } else if (pos < 0) {
            const bool hit_sl = use_dynamic_sizing && (rt.entry_price > 0.0) &&
                                (close >= rt.entry_price * (1.0 + 0.0040)); // -0.40% SL
            const bool hit_tp = use_dynamic_sizing && (rt.entry_price > 0.0) &&
                                (close <= rt.entry_price * (1.0 - 0.0085)); // +0.85% TP
            if (flatten || hit_sl || hit_tp || close > vwap) {
                sig.action = SignalResult::Action::Buy;
                sig.quantity = static_cast<nexus::core::Quantity>(-pos);
                sig.reason = flatten ? "VWAP session flatten"
                                     : (hit_tp ? "VWAP take profit"
                                               : (hit_sl ? "VWAP stop loss" : "VWAP cross exit"));
                rt.bars_since_exit = 0;
                rt.is_open = false;
            } else {
                return;
            }
        }
    }

    NEXUS_LOG_INFO("VWAP signal ", sig.reason,
                   " inst=", bar.instrument_id,
                   " qty=", sig.quantity,
                   " close=", close);
    if (on_signal_cb_) {
        on_signal_cb_(sig, bar.instrument_id);
    }
}

} // namespace nexus::strategy
