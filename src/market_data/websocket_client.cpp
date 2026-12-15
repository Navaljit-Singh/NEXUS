#include <nexus/market_data/websocket_client.hpp>
#include <MarketDataFeed.pb.h>

#include <nexus/core/http_client.hpp>
#include <nexus/core/logger.hpp>
#include <nexus/core/thread_utils.hpp>
#include <nexus/core/time.hpp>

#include <boost/asio/connect.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/ssl/stream.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/ssl.hpp>
#include <boost/beast/websocket.hpp>
#include <boost/beast/websocket/ssl.hpp>
#include <boost/property_tree/json_parser.hpp>
#include <boost/property_tree/ptree.hpp>

#include <chrono>
#include <random>
#include <sstream>

namespace nexus::market_data {

namespace beast = boost::beast;
namespace http = beast::http;
namespace websocket = beast::websocket;
namespace net = boost::asio;
namespace ssl = boost::asio::ssl;
using tcp = boost::asio::ip::tcp;
namespace proto = com::upstox::marketdatafeeder::rpc::proto;

UpstoxWebSocketClient::UpstoxWebSocketClient(WebSocketConfig config, MessageHandler handler)
    : config_(std::move(config))
    , message_handler_(std::move(handler)) {}

UpstoxWebSocketClient::~UpstoxWebSocketClient() {
    stop();
}

void UpstoxWebSocketClient::start() {
    if (running_.load()) return;
    running_.store(true);

    if (config_.mock_mode || config_.auth_token.empty()) {
        NEXUS_LOG_INFO("UpstoxWebSocketClient starting in MOCK/SIMULATION Protobuf stream mode");
        worker_thread_ = std::thread(&UpstoxWebSocketClient::mock_thread_loop, this);
    } else {
        NEXUS_LOG_INFO("UpstoxWebSocketClient starting live TLS connection to ", config_.host);
        worker_thread_ = std::thread(&UpstoxWebSocketClient::network_thread_loop, this);
    }
}

void UpstoxWebSocketClient::stop() {
    if (!running_.load()) return;
    running_.store(false);
    connected_.store(false);

    if (worker_thread_.joinable()) {
        worker_thread_.join();
    }
    NEXUS_LOG_INFO("UpstoxWebSocketClient stopped");
}

void UpstoxWebSocketClient::network_thread_loop() {
    if (nexus::core::ThreadUtil::pin_current_thread(config_.cpu_core)) {
        NEXUS_LOG_INFO("Market-data thread pinned to CPU core ", config_.cpu_core);
    }
    while (running_.load()) {
        try {
            connect_and_run();
        } catch (const std::exception& e) {
            NEXUS_LOG_ERROR("UpstoxWebSocketClient exception: ", e.what());
        }

        connected_.store(false);
        if (!running_.load() || !config_.auto_reconnect) {
            break;
        }

        NEXUS_LOG_WARN("UpstoxWebSocketClient disconnected. Reconnecting in ",
                       config_.reconnect_interval_ms, " ms...");
        std::this_thread::sleep_for(std::chrono::milliseconds(config_.reconnect_interval_ms));
    }
}

void UpstoxWebSocketClient::connect_and_run() {
    std::string ws_host = config_.host;
    std::string ws_port = config_.port;
    std::string ws_path = config_.path;

    if (config_.use_authorize_endpoint && !config_.authorize_url.empty()) {
        const auto auth_resp = nexus::core::HttpClient::request(
            "GET",
            config_.authorize_url,
            {
                {"Authorization", "Bearer " + config_.auth_token},
                {"Accept", "application/json"},
            });

        if (!auth_resp.ok()) {
            throw std::runtime_error(
                "Upstox feed authorize failed (HTTP " + std::to_string(auth_resp.status_code) +
                "): " + (auth_resp.error.empty() ? auth_resp.body : auth_resp.error));
        }

        std::istringstream iss(auth_resp.body);
        boost::property_tree::ptree pt;
        boost::property_tree::read_json(iss, pt);
        auto redirect_uri = pt.get<std::string>("data.authorizedRedirectUri", "");
        if (redirect_uri.empty()) {
            redirect_uri = pt.get<std::string>("data.authorized_redirect_uri", "");
        }
        const auto parsed = nexus::core::HttpClient::parse_url(redirect_uri);
        if (!parsed.valid) {
            throw std::runtime_error("Upstox authorize response missing valid authorizedRedirectUri");
        }
        ws_host = parsed.host;
        ws_port = parsed.port;
        ws_path = parsed.target;
        NEXUS_LOG_INFO("UpstoxWebSocketClient authorized WSS host=", ws_host);
    }

    net::io_context ioc;
    ssl::context ctx{ssl::context::tlsv12_client};
    ctx.set_default_verify_paths();
    ctx.set_verify_mode(ssl::verify_peer);

    tcp::resolver resolver{ioc};
    websocket::stream<beast::ssl_stream<beast::tcp_stream>> ws{ioc, ctx};

    auto const results = resolver.resolve(ws_host, ws_port);
    beast::get_lowest_layer(ws).connect(results);

    // Set SNI Hostname (required for TLS virtual hosting)
    if (!SSL_set_tlsext_host_name(ws.next_layer().native_handle(), ws_host.c_str())) {
        throw beast::system_error(
            beast::error_code(static_cast<int>(::ERR_get_error()), net::error::get_ssl_category()),
            "Failed to set SNI Hostname");
    }

    ws.next_layer().handshake(ssl::stream_base::client);

    ws.set_option(websocket::stream_base::decorator([this](websocket::request_type& req) {
        req.set(http::field::user_agent, "NEXUS-TradingEngine/1.0");
        if (!config_.auth_token.empty()) {
            req.set(http::field::authorization, "Bearer " + config_.auth_token);
        }
    }));

    // A Wi-Fi change can leave the socket open with no error and no prices.
    // Give up after 15 seconds of silence and let the outer loop authorize again.
    websocket::stream_base::timeout timeouts{};
    timeouts.handshake_timeout = std::chrono::seconds(15);
    timeouts.idle_timeout = std::chrono::seconds(15);
    timeouts.keep_alive_pings = false;
    ws.set_option(timeouts);

    ws.handshake(ws_host, ws_path);
    connected_.store(true);
    NEXUS_LOG_INFO("UpstoxWebSocketClient connected to wss://", ws_host, ws_path);

    // Send Upstox v3 subscription JSON
    std::ostringstream json_sub;
    json_sub << "{\"guid\":\"nexus_client_1\",\"method\":\"sub\",\"data\":{\"mode\":\""
             << config_.feed_mode << "\",\"instrumentKeys\":[";
    for (std::size_t i = 0; i < config_.subscriptions.size(); ++i) {
        if (i > 0) json_sub << ",";
        json_sub << "\"" << config_.subscriptions[i] << "\"";
    }
    json_sub << "]}}";

    // V3 requires the subscription JSON as a binary WebSocket frame.
    ws.binary(true);
    ws.write(net::buffer(json_sub.str()));
    NEXUS_LOG_INFO("Sent Upstox subscription: ", json_sub.str());
    beast::flat_buffer buffer;

    while (running_.load()) {
        buffer.clear();
        ws.read(buffer);

        const auto size = buffer.size();
        if (size > 0) {
            bytes_received_.fetch_add(size, std::memory_order_relaxed);
            messages_received_.fetch_add(1, std::memory_order_relaxed);

            const auto* data_ptr = static_cast<const std::uint8_t*>(buffer.data().data());
            message_handler_(data_ptr, size);
        }
    }

    beast::error_code ec;
    ws.close(websocket::close_code::normal, ec);
}

void UpstoxWebSocketClient::mock_thread_loop() {
    if (nexus::core::ThreadUtil::pin_current_thread(config_.cpu_core)) {
        NEXUS_LOG_INFO("Market-data thread pinned to CPU core ", config_.cpu_core);
    }
    connected_.store(true);
    std::mt19937 rng{std::random_device{}()};
    std::uniform_real_distribution<double> price_dist{2500.0, 2520.0};
    std::uniform_int_distribution<int> qty_dist{10, 500};

    std::size_t sub_idx = 0;
    while (running_.load()) {
        const std::string& symbol = config_.subscriptions.empty()
            ? std::string("NSE_EQ|INE002A01018")
            : config_.subscriptions[sub_idx % config_.subscriptions.size()];
        ++sub_idx;

        proto::FeedResponse response;
        response.set_type(proto::Type::live_feed);
        response.set_currentts(nexus::core::TimeUtil::epoch_ns() / 1000000ULL);

        auto* feeds_map = response.mutable_feeds();
        proto::Feed feed;

        const double ltp = price_dist(rng);
        const auto now_ms = static_cast<std::int64_t>(nexus::core::TimeUtil::epoch_ns() / 1000000ULL);

        if (config_.feed_mode == "full") {
            auto* full_feed = feed.mutable_fullfeed();
            auto* mff = full_feed->mutable_marketff();

            auto* ltpc = mff->mutable_ltpc();
            ltpc->set_ltp(ltp);
            ltpc->set_ltt(now_ms);
            ltpc->set_ltq(qty_dist(rng));
            ltpc->set_cp(2500.0);

            auto* ml = mff->mutable_marketlevel();
            for (int i = 0; i < 5; ++i) {
                auto* quote = ml->add_bidaskquote();
                quote->set_bp(ltp - 0.05 * (i + 1));
                quote->set_bq(qty_dist(rng));
                quote->set_bno(i + 1);
                quote->set_ap(ltp + 0.05 * (i + 1));
                quote->set_aq(qty_dist(rng));
                quote->set_ano(i + 1);
            }
        } else {
            auto* ltpc = feed.mutable_ltpc();
            ltpc->set_ltp(ltp);
            ltpc->set_ltt(now_ms);
            ltpc->set_ltq(qty_dist(rng));
            ltpc->set_cp(2500.0);
        }

        (*feeds_map)[symbol] = feed;

        std::string serialized;
        response.SerializeToString(&serialized);

        bytes_received_.fetch_add(serialized.size(), std::memory_order_relaxed);
        messages_received_.fetch_add(1, std::memory_order_relaxed);

        message_handler_(reinterpret_cast<const std::uint8_t*>(serialized.data()), serialized.size());

        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
}

} // namespace nexus::market_data
