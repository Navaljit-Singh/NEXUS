#pragma once

#include <nexus/core/event.hpp>
#include <nexus/market_data/market_data_decoder.hpp>

#include <string>
#include <vector>
#include <atomic>
#include <thread>
#include <memory>
#include <functional>

namespace nexus::market_data {

struct WebSocketConfig {
    std::string authorize_url{"https://api.upstox.com/v3/feed/market-data-feed/authorize"};
    bool use_authorize_endpoint{true};
    std::string host{"api.upstox.com"};
    std::string port{"443"};
    std::string path{"/v2/feed/market-data-feed"};
    std::string auth_token{};
    std::vector<std::string> subscriptions{"NSE_EQ|INE002A01018"};
    std::string feed_mode{"full"}; // "full" or "ltpc"
    bool auto_reconnect{true};
    std::uint32_t reconnect_interval_ms{2000};
    bool mock_mode{false}; // Set true to run synthetic protobuf stream
    int cpu_core{-1};
};

class UpstoxWebSocketClient {
public:
    using MessageHandler = std::function<void(const std::uint8_t*, std::size_t)>;

    UpstoxWebSocketClient(WebSocketConfig config, MessageHandler handler);
    ~UpstoxWebSocketClient();

    void start();
    void stop();
    void set_cpu_affinity(int cpu_core) noexcept { config_.cpu_core = cpu_core; }

    [[nodiscard]] bool is_connected() const noexcept {
        return connected_.load(std::memory_order_acquire);
    }

    [[nodiscard]] std::uint64_t bytes_received() const noexcept {
        return bytes_received_.load(std::memory_order_relaxed);
    }

    [[nodiscard]] std::uint64_t messages_received() const noexcept {
        return messages_received_.load(std::memory_order_relaxed);
    }

private:
    void network_thread_loop();
    void mock_thread_loop();
    void connect_and_run();

    WebSocketConfig config_;
    MessageHandler message_handler_;

    std::atomic<bool> running_{false};
    std::atomic<bool> connected_{false};
    std::atomic<std::uint64_t> bytes_received_{0};
    std::atomic<std::uint64_t> messages_received_{0};

    std::thread worker_thread_;
};

} // namespace nexus::market_data
