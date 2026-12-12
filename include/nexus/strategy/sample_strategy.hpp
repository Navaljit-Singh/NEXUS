#pragma once

#include <nexus/strategy/strategy_base.hpp>
#include <nexus/strategy/indicators.hpp>

#include <functional>

namespace nexus::strategy {

/// EMA crossover strategy.
/// Generates Buy/Sell signals when the fast EMA crosses the slow EMA.
class EMACrossStrategy : public StrategyBase {
public:
    using OnSignalCallback = std::function<void(const SignalResult&, nexus::core::InstrumentId)>;

    EMACrossStrategy(std::size_t fast_period = 9,
                     std::size_t slow_period = 21,
                     OnSignalCallback on_signal = nullptr,
                     nexus::core::Quantity order_qty = 10)
        : StrategyBase("EMA_Cross_" + std::to_string(fast_period) + "_" + std::to_string(slow_period)),
          fast_ema_(fast_period),
          slow_ema_(slow_period),
          on_signal_cb_(std::move(on_signal)),
          order_qty_(order_qty) {}

    void on_tick(const nexus::core::TickData& tick) override;
    void on_bar(const nexus::core::BarData& bar) override;
    void on_book_update(const nexus::core::BookUpdate& /*update*/) override {}
    void on_order_update(const nexus::oms::Order& /*order*/) override {}

    [[nodiscard]] std::uint64_t ticks_processed() const noexcept { return ticks_processed_; }

private:
    EMA              fast_ema_;
    EMA              slow_ema_;
    OnSignalCallback on_signal_cb_;
    nexus::core::Quantity order_qty_{10};
    bool             last_signal_buy_{false};
    std::uint64_t    ticks_processed_{0};
};

} // namespace nexus::strategy
