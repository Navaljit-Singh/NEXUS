#include <nexus/strategy/vwap_strategy.hpp>

#include <nexus/core/logger.hpp>
#include <nexus/core/time.hpp>
#include <nexus/oms/order.hpp>

#include <algorithm>
#include <deque>
#include <mutex>
#include <numeric>
#include <unordered_map>

namespace nexus::strategy {

namespace {

struct NiftyRegimeState {
    int session_ymd{0};
    double or_high{0.0};
    double or_low{0.0};
    bool have_or{false};
    bool or_ready{false};
    double last_close{0.0};

    void update_bar(int ymd, int minute, int open_min, int range_end,
                    double high, double low, double close) {
        if (ymd != session_ymd) {
            session_ymd = ymd;
            or_high     = 0.0;
            or_low      = 0.0;
            have_or     = false;
            or_ready    = false;
            last_close  = 0.0;
        }
        if (minute >= open_min && minute < range_end) {
            if (!have_or) {
                or_high = high;
                or_low  = low;
                have_or = true;
            } else {
                or_high = std::max(or_high, high);
                or_low  = std::min(or_low, low);
            }
        }
        if (have_or && minute >= range_end) {
            or_ready = true;
        }
        if (close > 0.0) {
            last_close = close;
        }
    }

    // Allows Longs only when Nifty 50 is at or above its Opening Range Midpoint
    bool allows_long() const noexcept {
        if (!or_ready || last_close <= 0.0) return true;
        const double or_mid = (or_high + or_low) * 0.5;
        return last_close >= or_mid;
    }

    // Allows Shorts only when Nifty 50 is at or below its Opening Range Midpoint
    bool allows_short() const noexcept {
        if (!or_ready || last_close <= 0.0) return true;
        const double or_mid = (or_high + or_low) * 0.5;
        return last_close <= or_mid;
    }
};

struct StrategyRuntimeState {
    double entry_price{0.0};
    double peak_price{0.0};       // Highest price since long entry (or lowest price since short entry)
    bool trailing_active{false};  // Activated once unrealized gain reaches +0.60%
    int trades_today{0};
    int bars_since_exit{999};
    bool is_open{false};

    // Order-book imbalance state (updated via on_book_update)
    double last_mid_price{0.0};
    double last_micro_price{0.0};
    bool has_book_data{false};

    // Rolling 10-bar volume history for 1.25x volume surge confirmation
    std::deque<double> recent_volumes;

    void record_volume(double vol) {
        if (vol <= 0.0) return;
        recent_volumes.push_back(vol);
        if (recent_volumes.size() > 10) {
            recent_volumes.pop_front();
        }
    }

    double avg_prior_volume() const noexcept {
        if (recent_volumes.size() <= 1) return 0.0;
        const double sum = std::accumulate(
            recent_volumes.begin(), recent_volumes.end() - 1, 0.0);
        return sum / static_cast<double>(recent_volumes.size() - 1);
    }
};

struct InstanceKey {
    const void* instance;
    nexus::core::InstrumentId inst_id;

    bool operator==(const InstanceKey& other) const noexcept {
        return instance == other.instance && inst_id == other.inst_id;
    }
};

struct InstanceKeyHash {
    std::size_t operator()(const InstanceKey& k) const noexcept {
        return std::hash<const void*>{}(k.instance) ^
               (std::hash<nexus::core::InstrumentId>{}(k.inst_id) << 1);
    }
};

std::mutex& runtime_mu() {
    static std::mutex mu;
    return mu;
}

NiftyRegimeState& nifty_regime() {
    static NiftyRegimeState regime;
    return regime;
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

void VwapSessionStrategy::on_tick(const nexus::core::TickData& tick) {
    if (tick.ltp.raw <= 0 || tick.exchange_ts == 0) {
        return;
    }

    const auto ist = nexus::core::TimeUtil::to_ist(tick.exchange_ts);
    const int minute = ist.minutes_of_day();
    if (minute < settings_.flatten_minute) {
        return;
    }

    std::int64_t pos = 0;
    {
        std::lock_guard<std::mutex> lock(state_mu_);
        if (order_working_ || position_ == 0) {
            return;
        }
        pos = position_;
    }

    SignalResult sig{};
    sig.target_price = tick.ltp;
    sig.reason       = "VWAP tick session flatten";

    if (pos > 0) {
        sig.action   = SignalResult::Action::Sell;
        sig.quantity = static_cast<nexus::core::Quantity>(pos);
    } else {
        sig.action   = SignalResult::Action::Buy;
        sig.quantity = static_cast<nexus::core::Quantity>(-pos);
    }

    {
        std::lock_guard<std::mutex> rt_lock(runtime_mu());
        auto& rt = runtime_states()[InstanceKey{this, tick.instrument_id}];
        rt.bars_since_exit = 0;
        rt.trailing_active = false;
        rt.is_open         = false;
    }

    NEXUS_LOG_INFO("VWAP signal ", sig.reason,
                   " inst=", tick.instrument_id,
                   " qty=", sig.quantity,
                   " ltp=", tick.ltp.to_double());
    if (on_signal_cb_) {
        on_signal_cb_(sig, tick.instrument_id);
    }
}

void VwapSessionStrategy::on_book_update(const nexus::core::BookUpdate& upd) {
    const double bid_px  = upd.bids[0].first.to_double();
    const double bid_qty = static_cast<double>(upd.bids[0].second);
    const double ask_px  = upd.asks[0].first.to_double();
    const double ask_qty = static_cast<double>(upd.asks[0].second);

    if (bid_px <= 0.0 || ask_px <= 0.0 || ask_px < bid_px) {
        return;
    }

    const double mid = (bid_px + ask_px) * 0.5;
    const double total_qty = bid_qty + ask_qty;
    const double micro = (total_qty > 0.0)
        ? ((bid_px * ask_qty + ask_px * bid_qty) / total_qty)
        : mid;

    std::lock_guard<std::mutex> rt_lock(runtime_mu());
    auto& rt = runtime_states()[InstanceKey{this, upd.instrument_id}];
    rt.last_mid_price   = mid;
    rt.last_micro_price = micro;
    rt.has_book_data    = (total_qty > 0.0);
}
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
            const double fill_px = order.limit_price.to_double();
            rt.entry_price     = fill_px;
            rt.peak_price      = fill_px;
            rt.trailing_active = false;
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
    const auto ist      = nexus::core::TimeUtil::to_ist(bar.bar_open_ts);
    const double high   = bar.high.to_double();
    const double low    = bar.low.to_double();
    const double close  = bar.close.to_double();
    const int minute    = ist.minutes_of_day();
    const int range_end = settings_.session_open_minute + settings_.opening_range_minutes;

    // Zero-volume bars come from NSE_INDEX|Nifty 50: update global Nifty 50 regime filter and exit
    if (bar.volume == 0) {
        if (close > 0.0) {
            std::lock_guard<std::mutex> rt_lock(runtime_mu());
            nifty_regime().update_bar(ist.ymd(), minute, settings_.session_open_minute,
                                      range_end, high, low, close);
        }
        return;
    }

    if (ist.ymd() != session_ymd_) {
        session_ymd_        = ist.ymd();
        saw_open_           = false;
        or_ready_           = false;
        have_opening_range_ = false;
        or_high_            = 0.0;
        or_low_             = 0.0;
        vwap_.reset();

        std::lock_guard<std::mutex> rt_lock(runtime_mu());
        auto& rt = runtime_states()[InstanceKey{this, bar.instrument_id}];
        rt.entry_price     = 0.0;
        rt.peak_price      = 0.0;
        rt.trailing_active = false;
        rt.trades_today    = 0;
        rt.bars_since_exit = 999;
        rt.is_open         = false;
        rt.recent_volumes.clear();
    }

    if (close <= 0.0) {
        return;
    }

    const double typical = (high + low + close) / 3.0;
    const double volume  = static_cast<double>(bar.volume);
    vwap_.update(typical, volume);

    if (minute >= settings_.session_open_minute && minute < range_end) {
        saw_open_ = true;
        if (!have_opening_range_) {
            or_high_            = high;
            or_low_             = low;
            have_opening_range_ = true;
        } else {
            or_high_ = std::max(or_high_, high);
            or_low_  = std::min(or_low_, low);
        }
    }
    if (saw_open_ && minute >= range_end) {
        or_ready_ = true;
    }

    std::int64_t pos = 0;
    bool working = false;
    {
        std::lock_guard<std::mutex> lock(state_mu_);
        pos     = position_;
        working = order_working_;
    }

    const double vwap             = vwap_.value();
    const bool flatten            = minute >= settings_.flatten_minute;
    const bool use_dynamic_sizing = (settings_.order_qty == 0);

    SignalResult sig{};
    sig.target_price = bar.close;

    {
        std::lock_guard<std::mutex> rt_lock(runtime_mu());
        auto& rt = runtime_states()[InstanceKey{this, bar.instrument_id}];
        rt.record_volume(volume);

        if (working || !vwap_.is_ready() || !or_ready_) {
            return;
        }

        // Enforce 1 concentrated position at a time across all 10 subscribed stocks
        bool another_instrument_active = false;
        if (use_dynamic_sizing) {
            for (const auto& [key, other] : runtime_states()) {
                if (key.instance != this && other.is_open) {
                    another_instrument_active = true;
                    break;
                }
            }
        }

        // Restrict new entries to the morning/midday institutional window (09:30 to 13:15 IST)
        const int last_entry_minute = settings_.flatten_minute - 115;
        const bool can_enter = (minute >= range_end) &&
                               (minute <= last_entry_minute) &&
                               (rt.trades_today < 2) &&
                               (rt.bars_since_exit >= 3) &&
                               !another_instrument_active;

        if (pos == 0) {
            ++rt.bars_since_exit;
            if (!can_enter) {
                return;
            }

            constexpr double kTargetNotionalInr = 38000.0;
            const auto qty = use_dynamic_sizing
                ? static_cast<nexus::core::Quantity>(kTargetNotionalInr / close)
                : settings_.order_qty;
            if (qty == 0) {
                return;
            }

            // 1. Volume Surge Check: >= 1.25x average volume of prior bars
            bool volume_confirmed = true;
            if (use_dynamic_sizing && rt.recent_volumes.size() >= 4) {
                const double avg_vol = rt.avg_prior_volume();
                if (avg_vol > 0.0 && volume < avg_vol * 1.25) {
                    volume_confirmed = false;
                }
            }

            // 2. Order-Book Imbalance Check (micro_price vs mid_price)
            const bool ob_bullish = !use_dynamic_sizing || !rt.has_book_data ||
                                    (rt.last_micro_price >= rt.last_mid_price);
            const bool ob_bearish = !use_dynamic_sizing || !rt.has_book_data ||
                                    (rt.last_micro_price <= rt.last_mid_price);

            // 3. Nifty 50 Index Regime Filter
            const bool nifty_bullish = !use_dynamic_sizing || nifty_regime().allows_long();
            const bool nifty_bearish = !use_dynamic_sizing || nifty_regime().allows_short();

            // 4. Opening Range + VWAP Breakout with 0.05% buffer
            if (nifty_bullish && volume_confirmed && ob_bullish &&
                close > vwap && close > or_high_ * 1.0005) {
                sig.action         = SignalResult::Action::Buy;
                sig.quantity       = qty;
                sig.reason         = "VWAP ORB+Vol+OB+Nifty long";
                rt.entry_price     = close;
                rt.peak_price      = close;
                rt.trailing_active = false;
                ++rt.trades_today;
                rt.is_open         = true;
            } else if (nifty_bearish && volume_confirmed && ob_bearish &&
                       close < vwap && close < or_low_ * 0.9995) {
                sig.action         = SignalResult::Action::Sell;
                sig.quantity       = qty;
                sig.reason         = "VWAP ORB+Vol+OB+Nifty short";
                rt.entry_price     = close;
                rt.peak_price      = close;
                rt.trailing_active = false;
                ++rt.trades_today;
                rt.is_open         = true;
            } else {
                return;
            }
        } else if (pos > 0) {
            if (rt.entry_price > 0.0) {
                rt.peak_price = std::max(rt.peak_price, high);
                if (rt.peak_price >= rt.entry_price * (1.0 + 0.0060)) {
                    rt.trailing_active = true;
                }
            }

            double active_stop = rt.entry_price * (1.0 - 0.0040);
            if (rt.trailing_active) {
                const bool tier2                 = (rt.peak_price >= rt.entry_price * (1.0 + 0.0080));
                const double trail_pct           = tier2 ? 0.0030 : 0.0045;
                const double breakeven_plus_fees = rt.entry_price * (1.0 + 0.0020);
                const double peak_trail          = rt.peak_price * (1.0 - trail_pct);
                active_stop = std::max(breakeven_plus_fees, peak_trail);
            }

            const bool hit_stop = use_dynamic_sizing && (rt.entry_price > 0.0) && (close <= active_stop);
            if (flatten || hit_stop || close < vwap) {
                sig.action         = SignalResult::Action::Sell;
                sig.quantity       = static_cast<nexus::core::Quantity>(pos);
                sig.reason         = flatten ? "VWAP session flatten"
                                             : (hit_stop ? (rt.trailing_active ? "VWAP trailing stop" : "VWAP stop loss")
                                                         : "VWAP cross exit");
                rt.bars_since_exit = 0;
                rt.trailing_active = false;
                rt.is_open         = false;
            } else {
                return;
            }
        } else if (pos < 0) {
            if (rt.entry_price > 0.0) {
                rt.peak_price = (rt.peak_price > 0.0) ? std::min(rt.peak_price, low) : low;
                if (rt.peak_price <= rt.entry_price * (1.0 - 0.0060)) {
                    rt.trailing_active = true;
                }
            }

            double active_stop = rt.entry_price * (1.0 + 0.0040);
            if (rt.trailing_active) {
                const bool tier2                 = (rt.peak_price <= rt.entry_price * (1.0 - 0.0080));
                const double trail_pct           = tier2 ? 0.0030 : 0.0045;
                const double breakeven_plus_fees = rt.entry_price * (1.0 - 0.0020);
                const double trough_trail        = rt.peak_price * (1.0 + trail_pct);
                active_stop = std::min(breakeven_plus_fees, trough_trail);
            }

            const bool hit_stop = use_dynamic_sizing && (rt.entry_price > 0.0) && (close >= active_stop);
            if (flatten || hit_stop || close > vwap) {
                sig.action         = SignalResult::Action::Buy;
                sig.quantity       = static_cast<nexus::core::Quantity>(-pos);
                sig.reason         = flatten ? "VWAP session flatten"
                                             : (hit_stop ? (rt.trailing_active ? "VWAP trailing stop" : "VWAP stop loss")
                                                         : "VWAP cross exit");
                rt.bars_since_exit = 0;
                rt.trailing_active = false;
                rt.is_open         = false;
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
} // namespace nexus::strategy.
