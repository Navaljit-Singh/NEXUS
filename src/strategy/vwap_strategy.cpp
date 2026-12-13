#include <nexus/strategy/vwap_strategy.hpp>

#include <nexus/core/logger.hpp>
#include <nexus/core/time.hpp>
#include <nexus/oms/order.hpp>

#include <algorithm>

namespace nexus::strategy {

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
        if (order.side == nexus::core::Side::Buy) {
            position_ += static_cast<std::int64_t>(delta);
        } else {
            position_ -= static_cast<std::int64_t>(delta);
        }
    }

    if (order.is_terminal()) {
        order_working_ = false;
        applied_fill_ = 0;
    }
}

void VwapSessionStrategy::on_bar(const nexus::core::BarData& bar) {
    const auto ist = nexus::core::TimeUtil::to_ist(bar.bar_open_ts);
    if (ist.ymd() != session_ymd_) {
        session_ymd_ = ist.ymd();
        saw_open_ = false;
        or_ready_ = false;
        have_opening_range_ = false;
        or_high_ = 0.0;
        or_low_ = 0.0;
        vwap_.reset();
    }

    const double high = bar.high.to_double();
    const double low = bar.low.to_double();
    const double close = bar.close.to_double();
    const double typical = (high + low + close) / 3.0;
    const double volume = bar.volume == 0 ? 1.0 : static_cast<double>(bar.volume);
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
    const bool can_enter = minute < settings_.flatten_minute;

    SignalResult sig{};
    sig.target_price = bar.close;

    if (pos == 0 && can_enter && close > vwap && close > or_high_) {
        sig.action = SignalResult::Action::Buy;
        sig.quantity = settings_.order_qty;
        sig.reason = "VWAP opening-range breakout long";
    } else if (pos == 0 && can_enter && close < vwap && close < or_low_) {
        sig.action = SignalResult::Action::Sell;
        sig.quantity = settings_.order_qty;
        sig.reason = "VWAP opening-range breakdown short";
    } else if (pos > 0 && (close < vwap || flatten)) {
        sig.action = SignalResult::Action::Sell;
        sig.quantity = static_cast<nexus::core::Quantity>(pos);
        sig.reason = flatten ? "VWAP session flatten" : "VWAP cross exit";
    } else if (pos < 0 && (close > vwap || flatten)) {
        sig.action = SignalResult::Action::Buy;
        sig.quantity = static_cast<nexus::core::Quantity>(-pos);
        sig.reason = flatten ? "VWAP session flatten" : "VWAP cross exit";
    } else {
        return;
    }

    NEXUS_LOG_INFO("VWAP signal ", sig.reason, " inst=", bar.instrument_id, " close=", close);
    if (on_signal_cb_) {
        on_signal_cb_(sig, bar.instrument_id);
    }
}

} // namespace nexus::strategy
