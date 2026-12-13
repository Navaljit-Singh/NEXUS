#include <nexus/core/config.hpp>

#include <boost/property_tree/json_parser.hpp>
#include <boost/property_tree/ptree.hpp>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <stdexcept>

namespace nexus::core {

namespace {

int parse_hhmm(const std::string& text, int fallback) {
    const auto colon = text.find(':');
    if (colon == std::string::npos) {
        return fallback;
    }
    try {
        const int hour = std::stoi(text.substr(0, colon));
        const int minute = std::stoi(text.substr(colon + 1));
        if (hour < 0 || hour > 23 || minute < 0 || minute > 59) {
            return fallback;
        }
        return hour * 60 + minute;
    } catch (const std::exception&) {
        return fallback;
    }
}

std::string to_lower_ascii(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

} // namespace

EngineEnvironment ConfigLoader::parse_environment(const std::string& env_str) {
    const auto lower = to_lower_ascii(env_str);
    if (lower == "live") return EngineEnvironment::Live;
    if (lower == "paper") return EngineEnvironment::Paper;
    return EngineEnvironment::Simulation;
}

LogLevel ConfigLoader::parse_log_level(const std::string& level_str) {
    const auto lower = to_lower_ascii(level_str);
    if (lower == "debug") return LogLevel::DEBUG;
    if (lower == "warn" || lower == "warning") return LogLevel::WARN;
    if (lower == "error") return LogLevel::ERROR;
    if (lower == "critical" || lower == "crit") return LogLevel::CRITICAL;
    return LogLevel::INFO;
}

NexusConfig ConfigLoader::load_from_file(const std::string& filepath) {
    boost::property_tree::ptree pt;
    boost::property_tree::read_json(filepath, pt);

    NexusConfig cfg{};

    cfg.engine_name = pt.get<std::string>("system.engine_name", cfg.engine_name);
    cfg.environment = parse_environment(
        pt.get<std::string>("system.environment", "simulation"));

    cfg.cpu_affinity.market_data_thread = pt.get<int>("system.cpu_affinity.market_data_thread", -1);
    cfg.cpu_affinity.strategy_thread    = pt.get<int>("system.cpu_affinity.strategy_thread", -1);
    cfg.cpu_affinity.oms_thread         = pt.get<int>("system.cpu_affinity.oms_thread", -1);
    cfg.cpu_affinity.logging_thread     = pt.get<int>("system.cpu_affinity.logging_thread", -1);

    cfg.upstox.api_key                   = pt.get<std::string>("upstox.api_key", "");
    cfg.upstox.api_secret                = pt.get<std::string>("upstox.api_secret", "");
    cfg.upstox.redirect_uri              = pt.get<std::string>("upstox.redirect_uri", cfg.upstox.redirect_uri);
    cfg.upstox.auth_token                = pt.get<std::string>("upstox.auth_token", "");
    cfg.upstox.market_data_authorize_url = pt.get<std::string>(
        "upstox.market_data_authorize_url", cfg.upstox.market_data_authorize_url);
    cfg.upstox.market_data_ws_url        = pt.get<std::string>(
        "upstox.market_data_ws_url", cfg.upstox.market_data_ws_url);
    cfg.upstox.order_api_base_url        = pt.get<std::string>(
        "upstox.order_api_base_url", cfg.upstox.order_api_base_url);
    cfg.upstox.algo_name                 = pt.get<std::string>("upstox.algo_name", "");
    cfg.upstox.order_poll_interval_ms    = pt.get<int>("upstox.order_poll_interval_ms", cfg.upstox.order_poll_interval_ms);
    if (cfg.upstox.order_poll_interval_ms < 50) {
        cfg.upstox.order_poll_interval_ms = 50;
    }

    // Allow secure token injection via environment variable
    if (const char* env_token = std::getenv("UPSTOX_ACCESS_TOKEN"); env_token && *env_token != '\0') {
        cfg.upstox.auth_token = env_token;
    }

    cfg.market_data.feed_mode = pt.get<std::string>("market_data.feed_mode", cfg.market_data.feed_mode);
    cfg.market_data.buffer_capacity = pt.get<std::size_t>(
        "market_data.buffer_capacity", cfg.market_data.buffer_capacity);
    cfg.market_data.synthetic_bar_interval_seconds = pt.get<std::uint32_t>(
        "market_data.synthetic_bar_interval_seconds", cfg.market_data.synthetic_bar_interval_seconds);

    if (auto subs = pt.get_child_optional("market_data.subscriptions")) {
        cfg.market_data.subscriptions.clear();
        for (const auto& item : *subs) {
            const auto key = item.second.get_value<std::string>();
            if (!key.empty()) {
                cfg.market_data.subscriptions.push_back(key);
            }
        }
    }
    if (cfg.market_data.subscriptions.empty()) {
        cfg.market_data.subscriptions.push_back("NSE_EQ|INE002A01018");
    }

    cfg.strategy.name = pt.get<std::string>("strategy.name", cfg.strategy.name);
    cfg.strategy.order_quantity = pt.get<std::uint32_t>("strategy.order_quantity", cfg.strategy.order_quantity);
    cfg.strategy.fast_period = pt.get<std::size_t>("strategy.fast_period", cfg.strategy.fast_period);
    cfg.strategy.slow_period = pt.get<std::size_t>("strategy.slow_period", cfg.strategy.slow_period);
    cfg.strategy.opening_range_minutes = pt.get<int>(
        "strategy.opening_range_minutes", cfg.strategy.opening_range_minutes);
    cfg.strategy.session_open_minute = parse_hhmm(
        pt.get<std::string>("strategy.session_open", "09:15"), cfg.strategy.session_open_minute);
    cfg.strategy.flatten_minute = parse_hhmm(
        pt.get<std::string>("strategy.flatten_time", "15:10"), cfg.strategy.flatten_minute);

    cfg.kill_switch_enabled = pt.get<bool>("risk.kill_switch_enabled", cfg.kill_switch_enabled);
    cfg.risk.max_order_quantity = pt.get<Quantity>("risk.max_order_quantity", cfg.risk.max_order_quantity);
    cfg.risk.max_order_value_inr = pt.get<double>("risk.max_order_value_inr", cfg.risk.max_order_value_inr);
    cfg.risk.max_daily_loss_inr  = pt.get<double>("risk.max_daily_loss_inr", cfg.risk.max_daily_loss_inr);
    cfg.risk.price_collar_pct    = pt.get<double>("risk.price_collar_pct", cfg.risk.price_collar_pct);
    cfg.risk.max_open_orders     = pt.get<std::uint32_t>("risk.max_open_orders", cfg.risk.max_open_orders);
    cfg.risk.rate_limit_orders_per_second = pt.get<std::uint32_t>(
        "risk.rate_limit_orders_per_second", cfg.risk.rate_limit_orders_per_second);

    cfg.storage.parquet_directory = pt.get<std::string>("storage.parquet_directory", cfg.storage.parquet_directory);
    cfg.storage.batch_size        = pt.get<std::size_t>("storage.batch_size", cfg.storage.batch_size);

    cfg.logging.level          = parse_log_level(pt.get<std::string>("logging.level", "INFO"));
    cfg.logging.log_file       = pt.get<std::string>("logging.log_file", cfg.logging.log_file);
    cfg.logging.console_output = pt.get<bool>("logging.console_output", cfg.logging.console_output);

    return cfg;
}

} // namespace nexus::core
