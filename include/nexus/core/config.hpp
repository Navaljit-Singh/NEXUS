#pragma once

#include <nexus/core/logger.hpp>
#include <nexus/risk/risk_manager.hpp>

#include <cstdint>
#include <string>
#include <vector>

namespace nexus::core {

enum class EngineEnvironment : std::uint8_t {
    Simulation = 0, // Synthetic mock Protobuf feed + simulated paper fills
    Paper      = 1, // Live market data (if token set, else mock) + simulated paper fills
    Live       = 2  // Live Upstox market data + live Upstox REST order execution
};

inline const char* to_string(EngineEnvironment env) noexcept {
    switch (env) {
        case EngineEnvironment::Simulation: return "simulation";
        case EngineEnvironment::Paper:      return "paper";
        case EngineEnvironment::Live:       return "live";
        default:                            return "unknown";
    }
}

struct CpuAffinityConfig {
    int market_data_thread{-1};
    int strategy_thread{-1};
    int oms_thread{-1};
    int logging_thread{-1};
};

struct UpstoxConfig {
    std::string api_key{};
    std::string api_secret{};
    std::string redirect_uri{"http://127.0.0.1:5000/callback"};
    std::string auth_token{};
    std::string market_data_authorize_url{"https://api.upstox.com/v3/feed/market-data-feed/authorize"};
    std::string market_data_ws_url{"wss://api.upstox.com/v2/feed/market-data-feed"};
    std::string order_api_base_url{"https://api-hft.upstox.com/v3"};
    std::string algo_name{};
    int order_poll_interval_ms{500};
};

struct StrategyConfig {
    std::string name{"vwap_session"};
    std::uint32_t order_quantity{10};
    std::size_t fast_period{9};
    std::size_t slow_period{21};
    int session_open_minute{9 * 60 + 15};
    int opening_range_minutes{15};
    int flatten_minute{15 * 60 + 10};
};

struct MarketDataConfig {
    std::string feed_mode{"full"};
    std::vector<std::string> subscriptions{"NSE_EQ|INE002A01018"};
    std::size_t buffer_capacity{65536};
    std::uint32_t synthetic_bar_interval_seconds{60};
};

struct StorageConfig {
    std::string parquet_directory{"data"};
    std::size_t batch_size{1000};
};

struct LoggingConfig {
    LogLevel level{LogLevel::INFO};
    std::string log_file{"logs/nexus.log"};
    bool console_output{true};
};

struct NexusConfig {
    std::string engine_name{"NEXUS_CORE_V1"};
    EngineEnvironment environment{EngineEnvironment::Simulation};
    CpuAffinityConfig cpu_affinity{};
    UpstoxConfig upstox{};
    MarketDataConfig market_data{};
    StrategyConfig strategy{};
    nexus::risk::RiskLimits risk{};
    bool kill_switch_enabled{false};
    StorageConfig storage{};
    LoggingConfig logging{};
};

class ConfigLoader {
public:
    static NexusConfig load_from_file(const std::string& filepath);
    static EngineEnvironment parse_environment(const std::string& env_str);
    static LogLevel parse_log_level(const std::string& level_str);
};

} // namespace nexus::core
