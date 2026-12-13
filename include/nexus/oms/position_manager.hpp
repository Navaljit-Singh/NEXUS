#pragma once

#include <nexus/core/types.hpp>

#include <cstdint>
#include <mutex>
#include <unordered_map>

namespace nexus::oms {

struct Position {
    nexus::core::InstrumentId instrument_id{0};
    std::int64_t net_qty{0}; // >0 long, <0 short, 0 flat
    nexus::core::Price avg_entry_price{};
    double realized_pnl{0.0};

    [[nodiscard]] double unrealized_pnl(nexus::core::Price mark_price) const noexcept;
};

struct PositionFillResult {
    double realized_delta{0.0};
    std::int64_t new_net_qty{0};
    nexus::core::Price new_avg_entry{};
};

class PositionManager {
public:
    PositionFillResult on_fill(nexus::core::InstrumentId id,
                               nexus::core::Side side,
                               nexus::core::Quantity qty,
                               nexus::core::Price fill_price);

    [[nodiscard]] Position get_position(nexus::core::InstrumentId id) const;
    [[nodiscard]] std::int64_t net_qty(nexus::core::InstrumentId id) const;
    [[nodiscard]] double total_realized_pnl() const;
    [[nodiscard]] double total_unrealized_pnl(
        const std::unordered_map<nexus::core::InstrumentId, nexus::core::Price>& mark_prices) const;

private:
    mutable std::mutex mutex_;
    std::unordered_map<nexus::core::InstrumentId, Position> positions_;
};

} // namespace nexus::oms
