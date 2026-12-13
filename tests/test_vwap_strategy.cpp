#include <nexus/core/time.hpp>
#include <nexus/oms/order.hpp>
#include <nexus/strategy/vwap_strategy.hpp>

#include <cstdlib>
#include <iostream>
#include <vector>

#define NEXUS_CHECK(expr) \
    do { \
        if (!(expr)) { \
            std::cerr << "CHECK FAILED: " #expr " at " << __FILE__ << ":" << __LINE__ << '\n'; \
            std::abort(); \
        } \
    } while (0)

static nexus::core::BarData make_bar(nexus::core::TimestampNs ts, double px) {
    nexus::core::BarData bar{};
    bar.instrument_id = 1;
    bar.bar_open_ts = ts;
    bar.interval_seconds = 60;
    bar.open = bar.high = bar.low = bar.close = nexus::core::Price::from_double(px);
    bar.volume = 1;
    return bar;
}

static void fill_from_signal(nexus::strategy::VwapSessionStrategy& strategy,
                             const nexus::strategy::SignalResult& sig) {
    nexus::oms::Order order{};
    order.instrument_id = 1;
    order.side = sig.action == nexus::strategy::SignalResult::Action::Buy
        ? nexus::core::Side::Buy
        : nexus::core::Side::Sell;
    order.quantity = sig.quantity;
    order.filled_quantity = sig.quantity;
    order.status = nexus::core::OrderStatus::Filled;
    strategy.on_order_update(order);
}

static void test_ist_round_trip() {
    const auto ns = nexus::core::TimeUtil::epoch_ns_from_ist(2024, 1, 2, 9, 15, 0);
    const auto ist = nexus::core::TimeUtil::to_ist(ns);
    NEXUS_CHECK(ist.year == 2024);
    NEXUS_CHECK(ist.month == 1);
    NEXUS_CHECK(ist.day == 2);
    NEXUS_CHECK(ist.hour == 9);
    NEXUS_CHECK(ist.minute == 15);
    NEXUS_CHECK(ist.ymd() == 20240102);
    std::cout << "[PASS] test_ist_round_trip\n";
}

static void test_vwap_breakout_then_exit() {
    std::vector<nexus::strategy::SignalResult::Action> actions;
    nexus::strategy::VwapSessionStrategy::Settings settings{};
    nexus::strategy::VwapSessionStrategy strategy{
        settings,
        [&](const nexus::strategy::SignalResult& sig, nexus::core::InstrumentId) {
            actions.push_back(sig.action);
            fill_from_signal(strategy, sig);
            return true;
        }};

    const auto open_ns = nexus::core::TimeUtil::epoch_ns_from_ist(2024, 1, 2, 9, 15, 0);
    for (int i = 0; i < 15; ++i) {
        strategy.on_bar(make_bar(open_ns + static_cast<nexus::core::TimestampNs>(i) * 60000000000ULL, 100.0));
    }
    NEXUS_CHECK(actions.empty());

    strategy.on_bar(make_bar(nexus::core::TimeUtil::epoch_ns_from_ist(2024, 1, 2, 9, 30, 0), 110.0));
    NEXUS_CHECK(actions.size() == 1);
    NEXUS_CHECK(actions[0] == nexus::strategy::SignalResult::Action::Buy);
    NEXUS_CHECK(strategy.position() == 10);

    strategy.on_bar(make_bar(nexus::core::TimeUtil::epoch_ns_from_ist(2024, 1, 2, 9, 31, 0), 90.0));
    NEXUS_CHECK(actions.size() == 2);
    NEXUS_CHECK(actions[1] == nexus::strategy::SignalResult::Action::Sell);
    NEXUS_CHECK(strategy.position() == 0);

    std::cout << "[PASS] test_vwap_breakout_then_exit\n";
}

static void test_vwap_flattens_at_cutoff() {
    nexus::strategy::VwapSessionStrategy::Settings settings{};
    int sells = 0;
    nexus::strategy::VwapSessionStrategy strategy{
        settings,
        [&](const nexus::strategy::SignalResult& sig, nexus::core::InstrumentId) {
            if (sig.action == nexus::strategy::SignalResult::Action::Sell) {
                ++sells;
            }
            fill_from_signal(strategy, sig);
            return true;
        }};

    const auto open_ns = nexus::core::TimeUtil::epoch_ns_from_ist(2024, 1, 2, 9, 15, 0);
    for (int i = 0; i < 15; ++i) {
        strategy.on_bar(make_bar(open_ns + static_cast<nexus::core::TimestampNs>(i) * 60000000000ULL, 100.0));
    }
    strategy.on_bar(make_bar(nexus::core::TimeUtil::epoch_ns_from_ist(2024, 1, 2, 9, 30, 0), 110.0));
    NEXUS_CHECK(strategy.position() == 10);

    strategy.on_bar(make_bar(nexus::core::TimeUtil::epoch_ns_from_ist(2024, 1, 2, 15, 10, 0), 120.0));
    NEXUS_CHECK(sells == 1);
    NEXUS_CHECK(strategy.position() == 0);
    std::cout << "[PASS] test_vwap_flattens_at_cutoff\n";
}

int main() {
    test_ist_round_trip();
    test_vwap_breakout_then_exit();
    test_vwap_flattens_at_cutoff();
    std::cout << "All test_vwap_strategy tests passed.\n";
    return 0;
}
