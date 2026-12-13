#pragma once

#include <nexus/core/event.hpp>
#include <nexus/core/logger.hpp>
#include <nexus/market_data/market_data_decoder.hpp>
#include <nexus/market_data/websocket_client.hpp>

#include <string>
#include <vector>
#include <functional>
#include <memory>
#include <cstdint>

namespace nexus::market_data {

class UpstoxFeedClient {
public:
    UpstoxFeedClient(
        std::string auth_token,
        std::vector<std::string> subscriptions,
        std::function<void(const nexus::core::MarketEvent&)> on_event,
        bool mock_mode = false,
        std::string feed_mode = "full",
        std::string authorize_url = "https://api.upstox.com/v3/feed/market-data-feed/authorize");

    ~UpstoxFeedClient();

    void connect();
    void disconnect();
    void set_cpu_affinity(int cpu_core);
    [[nodiscard]] bool is_connected() const noexcept;

    [[nodiscard]] nexus::core::InstrumentId get_instrument_id(const std::string& key) const;
    [[nodiscard]] std::string get_instrument_key(nexus::core::InstrumentId id) const;

    [[nodiscard]] std::uint64_t messages_received() const noexcept;
    [[nodiscard]] std::uint64_t bytes_received() const noexcept;
    [[nodiscard]] std::uint64_t events_decoded() const noexcept;

private:
    std::string auth_token_;
    std::vector<std::string> subscriptions_;
    std::function<void(const nexus::core::MarketEvent&)> on_event_cb_;

    std::unique_ptr<MarketDataDecoder> decoder_;
    std::unique_ptr<UpstoxWebSocketClient> ws_client_;
};

} // namespace nexus::market_data
