#include <nexus/market_data/upstox_feed.hpp>
#include <nexus/core/logger.hpp>

namespace nexus::market_data {

UpstoxFeedClient::UpstoxFeedClient(
    std::string auth_token,
    std::vector<std::string> subscriptions,
    std::function<void(const nexus::core::MarketEvent&)> on_event,
    bool mock_mode)
    : auth_token_(std::move(auth_token))
    , subscriptions_(std::move(subscriptions))
    , on_event_cb_(std::move(on_event)) {

    decoder_ = std::make_unique<MarketDataDecoder>(on_event_cb_);

    WebSocketConfig config{};
    config.auth_token = auth_token_;
    config.subscriptions = subscriptions_;
    config.mock_mode = mock_mode || auth_token_.empty() || auth_token_ == "STUB";

    ws_client_ = std::make_unique<UpstoxWebSocketClient>(
        std::move(config),
        [this](const std::uint8_t* data, std::size_t len) {
            decoder_->decode(data, len);
        });
}

UpstoxFeedClient::~UpstoxFeedClient() {
    disconnect();
}

void UpstoxFeedClient::connect() {
    NEXUS_LOG_INFO("UpstoxFeedClient: connecting feed gateway...");
    ws_client_->start();
}

void UpstoxFeedClient::disconnect() {
    if (ws_client_) {
        ws_client_->stop();
    }
}

bool UpstoxFeedClient::is_connected() const noexcept {
    return ws_client_ && ws_client_->is_connected();
}

std::uint64_t UpstoxFeedClient::messages_received() const noexcept {
    return ws_client_ ? ws_client_->messages_received() : 0;
}

std::uint64_t UpstoxFeedClient::bytes_received() const noexcept {
    return ws_client_ ? ws_client_->bytes_received() : 0;
}

std::uint64_t UpstoxFeedClient::events_decoded() const noexcept {
    return decoder_ ? decoder_->total_messages_decoded() : 0;
}

} // namespace nexus::market_data
