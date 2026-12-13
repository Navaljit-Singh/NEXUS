#include <nexus/oms/position_manager.hpp>

#include <algorithm>
#include <cstdlib>

namespace nexus::oms {

double Position::unrealized_pnl(nexus::core::Price mark_price) const noexcept {
    if (net_qty == 0 || mark_price.raw == 0) {
        return 0.0;
    }
    return (mark_price - avg_entry_price).to_double() * static_cast<double>(net_qty);
}

PositionFillResult PositionManager::on_fill(nexus::core::InstrumentId id,
                                            nexus::core::Side side,
                                            nexus::core::Quantity qty,
                                            nexus::core::Price fill_price) {
    if (qty == 0) {
        const auto pos = get_position(id);
        return {0.0, pos.net_qty, pos.avg_entry_price};
    }

    const std::int64_t signed_qty = (side == nexus::core::Side::Buy)
        ? static_cast<std::int64_t>(qty)
        : -static_cast<std::int64_t>(qty);

    std::lock_guard<std::mutex> lk(mutex_);
    auto& pos = positions_[id];
    pos.instrument_id = id;

    double realized_delta = 0.0;

    if (pos.net_qty == 0) {
        // Opening new position from flat
        pos.net_qty         = signed_qty;
        pos.avg_entry_price = fill_price;
    } else if ((pos.net_qty > 0 && signed_qty > 0) || (pos.net_qty < 0 && signed_qty < 0)) {
        // Adding to existing position on same side
        const std::int64_t abs_old = std::llabs(pos.net_qty);
        const std::int64_t abs_add = std::llabs(signed_qty);
        const std::int64_t abs_new = abs_old + abs_add;

        const double weighted =
            (pos.avg_entry_price.to_double() * static_cast<double>(abs_old) +
             fill_price.to_double() * static_cast<double>(abs_add)) /
            static_cast<double>(abs_new);

        pos.net_qty         += signed_qty;
        pos.avg_entry_price  = nexus::core::Price::from_double(weighted);
    } else {
        // Reducing, closing, or flipping opposite-side position
        const std::int64_t abs_old   = std::llabs(pos.net_qty);
        const std::int64_t abs_fill  = std::llabs(signed_qty);
        const std::int64_t closed    = std::min(abs_old, abs_fill);

        if (pos.net_qty > 0) {
            // Closing long with a sell
            realized_delta = (fill_price - pos.avg_entry_price).to_double() * static_cast<double>(closed);
        } else {
            // Closing short with a buy
            realized_delta = (pos.avg_entry_price - fill_price).to_double() * static_cast<double>(closed);
        }

        pos.realized_pnl += realized_delta;
        pos.net_qty      += signed_qty;

        if (pos.net_qty == 0) {
            pos.avg_entry_price = nexus::core::Price{0};
        } else if (abs_fill > abs_old) {
            // Flipped side: remaining quantity opens at fill_price
            pos.avg_entry_price = fill_price;
        }
    }

    return {realized_delta, pos.net_qty, pos.avg_entry_price};
}

Position PositionManager::get_position(nexus::core::InstrumentId id) const {
    std::lock_guard<std::mutex> lk(mutex_);
    auto it = positions_.find(id);
    if (it != positions_.end()) {
        return it->second;
    }
    Position empty{};
    empty.instrument_id = id;
    return empty;
}

std::int64_t PositionManager::net_qty(nexus::core::InstrumentId id) const {
    std::lock_guard<std::mutex> lk(mutex_);
    auto it = positions_.find(id);
    return (it != positions_.end()) ? it->second.net_qty : 0;
}

double PositionManager::total_realized_pnl() const {
    std::lock_guard<std::mutex> lk(mutex_);
    double total = 0.0;
    for (const auto& [id, pos] : positions_) {
        total += pos.realized_pnl;
    }
    return total;
}

double PositionManager::total_unrealized_pnl(
    const std::unordered_map<nexus::core::InstrumentId, nexus::core::Price>& mark_prices) const {
    std::lock_guard<std::mutex> lk(mutex_);
    double total = 0.0;
    for (const auto& [id, pos] : positions_) {
        auto it = mark_prices.find(id);
        if (it != mark_prices.end()) {
            total += pos.unrealized_pnl(it->second);
        }
    }
    return total;
}

} // namespace nexus::oms
