#include <nexus/strategy/sample_strategy.hpp>
#include <nexus/core/logger.hpp>

namespace nexus::strategy {

void EMACrossStrategy::on_bar(const nexus::core::BarData& bar) {
    const double close = bar.close.to_double();
    fast_ema_.update(close);
    slow_ema_.update(close);

    if (!fast_ema_.is_ready() || !slow_ema_.is_ready()) {
        return; // Not enough data yet
    }

    const double fast = fast_ema_.value();
    const double slow = slow_ema_.value();

    if (fast > slow && !last_signal_buy_) {
        last_signal_buy_ = true;
        NEXUS_LOG_INFO("EMA Cross BUY signal for instrument=", bar.instrument_id,
                       " close=", close);
        if (on_signal_cb_) {
            SignalResult sig{};
            sig.action       = SignalResult::Action::Buy;
            sig.target_price = bar.close;
            sig.quantity     = order_qty_;
            sig.reason       = "EMA fast crossed above slow";
            on_signal_cb_(sig, bar.instrument_id);
        }
    } else if (fast < slow && last_signal_buy_) {
        last_signal_buy_ = false;
        NEXUS_LOG_INFO("EMA Cross SELL signal for instrument=", bar.instrument_id,
                       " close=", close);
        if (on_signal_cb_) {
            SignalResult sig{};
            sig.action       = SignalResult::Action::Sell;
            sig.target_price = bar.close;
            sig.quantity     = order_qty_;
            sig.reason       = "EMA fast crossed below slow";
            on_signal_cb_(sig, bar.instrument_id);
        }
    }
}

void EMACrossStrategy::on_tick(const nexus::core::TickData& /*tick*/) {
    // Zero-allocation hot path: no heap string formatting per tick
    ++ticks_processed_;
}

} // namespace nexus::strategy
