#include <nexus/core/config.hpp>
#include <nexus/core/latency_tracker.hpp>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>

#define NEXUS_CHECK(expr) \
    do { \
        if (!(expr)) { \
            std::cerr << "CHECK FAILED: " #expr " at " << __FILE__ << ":" << __LINE__ << '\n'; \
            std::abort(); \
        } \
    } while (0)

static void test_config_loader() {
    const std::string tmp_cfg = "test_nexus_config.json";
    {
        std::ofstream out(tmp_cfg);
        out << R"({
            "system": {
                "engine_name": "NEXUS_TEST",
                "environment": "paper",
                "cpu_affinity": { "strategy_thread": 1 }
            },
            "upstox": {
                "auth_token": "tok_123",
                "order_api_base_url": "https://api-hft.upstox.com/v3"
            },
            "market_data": {
                "feed_mode": "ltpc",
                "subscriptions": ["NSE_EQ|INE002A01018", "NSE_INDEX|Nifty 50"],
                "synthetic_bar_interval_seconds": 5
            },
            "risk": {
                "max_order_quantity": 2500,
                "max_order_value_inr": 500000.0
            },
            "storage": {
                "parquet_directory": "./data_test",
                "batch_size": 250
            },
            "strategy": {
                "name": "vwap_session",
                "order_quantity": 25,
                "session_open": "09:20",
                "flatten_time": "15:05",
                "opening_range_minutes": 20
            },
            "logging": {
                "level": "WARN",
                "console_output": false
            }
        })";
    }

    const auto cfg = nexus::core::ConfigLoader::load_from_file(tmp_cfg);
    std::filesystem::remove(tmp_cfg);

    NEXUS_CHECK(cfg.engine_name == "NEXUS_TEST");
    NEXUS_CHECK(cfg.environment == nexus::core::EngineEnvironment::Paper);
    NEXUS_CHECK(cfg.cpu_affinity.strategy_thread == 1);
    NEXUS_CHECK(cfg.upstox.order_api_base_url == "https://api-hft.upstox.com/v3");
    NEXUS_CHECK(cfg.market_data.feed_mode == "ltpc");
    NEXUS_CHECK(cfg.market_data.subscriptions.size() == 2);
    NEXUS_CHECK(cfg.market_data.synthetic_bar_interval_seconds == 5);
    NEXUS_CHECK(cfg.risk.max_order_quantity == 2500);
    NEXUS_CHECK(cfg.storage.batch_size == 250);
    NEXUS_CHECK(cfg.logging.level == nexus::core::LogLevel::WARN);
    NEXUS_CHECK(cfg.logging.console_output == false);
    NEXUS_CHECK(cfg.strategy.name == "vwap_session");
    NEXUS_CHECK(cfg.strategy.order_quantity == 25);
    NEXUS_CHECK(cfg.strategy.session_open_minute == 9 * 60 + 20);
    NEXUS_CHECK(cfg.strategy.flatten_minute == 15 * 60 + 5);
    NEXUS_CHECK(cfg.strategy.opening_range_minutes == 20);

    std::cout << "[PASS] test_config_loader\n";
}

static void test_latency_tracker() {
    nexus::core::LatencyTracker<16> tracker;
    for (std::uint64_t i = 1; i <= 10; ++i) {
        tracker.record(i * 100);
    }
    const auto stats = tracker.compute_stats();
    NEXUS_CHECK(stats.count == 10);
    NEXUS_CHECK(stats.min_ns == 100);
    NEXUS_CHECK(stats.max_ns == 1000);
    NEXUS_CHECK(stats.p50_ns >= 500 && stats.p50_ns <= 600);
    NEXUS_CHECK(stats.p99_ns >= 900);

    std::cout << "[PASS] test_latency_tracker\n";
}

int main() {
    test_config_loader();
    test_latency_tracker();
    std::cout << "All test_config tests passed.\n";
    return 0;
}
