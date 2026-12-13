#pragma once

#include <nexus/strategy/indicators.hpp>
#include <nexus/strategy/strategy_base.hpp>

#include <cstdint>
#include <functional>
#include <mutex>

namespace nexus::strategy {

/// Intraday session-VWAP strategy for NSE cash hours.
/// After the opening range, buy a close above both VWAP and the range high,
/// short a close below both VWAP and the range low, and flatten on a VWAP
/// cross or at the configured session cutoff.
class VwapSessionStrategy : public StrategyBase {
public:
    struct Settings {
        int session_open_minute{9 * 60 + 15};
        int opening_range_minutes{15};
        int flatten_minute{15 * 60 + 10};
        nexus::core::Quantity order_qty{10};
    };

    using OnSignalCallback = std::function<bool(const SignalResult&, nexus::core::InstrumentId)>;

    VwapSessionStrategy(Settings settings, OnSignalCallback on_signal);

    void on_tick(const nexus::core::TickData& tick) override;
    void on_bar(const nexus::core::BarData& bar) override;
    void on_book_update(const nexus::core::BookUpdate& update) override;
    void on_order_update(const nexus::oms::Order& order) override;

    [[nodiscard]] std::int64_t position() const;

private:
    Settings settings_;
    OnSignalCallback on_signal_cb_;
    VWAP vwap_{};
    int session_ymd_{0};
    bool saw_open_{false};
    bool or_ready_{false};
    bool have_opening_range_{false};
    double or_high_{0.0};
    double or_low_{0.0};

    mutable std::mutex state_mu_;
    std::int64_t position_{0};
    nexus::core::Quantity applied_fill_{0};
    bool order_working_{false};
};

} // namespace nexus::strategy
