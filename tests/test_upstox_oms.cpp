#include <nexus/core/http_client.hpp>
#include <nexus/oms/order_manager.hpp>
#include <nexus/oms/upstox_order_client.hpp>

#include <cstdlib>
#include <iostream>
#include <string>

#define NEXUS_CHECK(expr) \
    do { \
        if (!(expr)) { \
            std::cerr << "CHECK FAILED: " #expr " at " << __FILE__ << ":" << __LINE__ << '\n'; \
            std::abort(); \
        } \
    } while (0)

static void test_url_parsing() {
    const auto wss = nexus::core::HttpClient::parse_url(
        "wss://stream.upstox.com/v3/feed/market-data-feed?token=abc");
    NEXUS_CHECK(wss.valid);
    NEXUS_CHECK(wss.scheme == "wss");
    NEXUS_CHECK(wss.host == "stream.upstox.com");
    NEXUS_CHECK(wss.port == "443");
    NEXUS_CHECK(wss.target == "/v3/feed/market-data-feed?token=abc");

    const auto custom_port = nexus::core::HttpClient::parse_url("https://localhost:8443/v3/order/place");
    NEXUS_CHECK(custom_port.valid);
    NEXUS_CHECK(custom_port.host == "localhost");
    NEXUS_CHECK(custom_port.port == "8443");
    NEXUS_CHECK(custom_port.target == "/v3/order/place");

    std::cout << "[PASS] test_url_parsing\n";
}

static void test_upstox_order_json_and_response() {
    nexus::oms::Order o{};
    o.order_id        = 42;
    o.instrument_id   = 1;
    o.side            = nexus::core::Side::Buy;
    o.type            = nexus::core::OrderType::Limit;
    o.tif             = nexus::core::TimeInForce::Day;
    o.limit_price     = nexus::core::Price::from_double(2510.25);
    o.quantity        = 10;
    o.client_order_id = "nx_42";

    const auto req  = nexus::oms::UpstoxOrderClient::to_upstox_request(o, "NSE_EQ|INE002A01018");
    const auto json = nexus::oms::UpstoxOrderClient::build_place_order_json(req);

    NEXUS_CHECK(json.find("\"instrument_token\":\"NSE_EQ|INE002A01018\"") != std::string::npos);
    NEXUS_CHECK(json.find("\"transaction_type\":\"BUY\"") != std::string::npos);
    NEXUS_CHECK(json.find("\"order_type\":\"LIMIT\"") != std::string::npos);
    NEXUS_CHECK(json.find("\"quantity\":10") != std::string::npos);
    NEXUS_CHECK(json.find("\"tag\":\"nx_42\"") != std::string::npos);

    const auto ok_v3 = nexus::oms::UpstoxOrderClient::parse_order_response(
        200, R"({"status":"success","data":{"order_ids":["240101000012345"]}})", 1500);
    NEXUS_CHECK(ok_v3.success);
    NEXUS_CHECK(ok_v3.exchange_order_id == "240101000012345");

    const auto err_resp = nexus::oms::UpstoxOrderClient::parse_order_response(
        400, R"({"status":"error","errors":[{"message":"Insufficient funds"}]})", 1200);
    NEXUS_CHECK(!err_resp.success);
    NEXUS_CHECK(err_resp.error_message == "Insufficient funds");

    std::cout << "[PASS] test_upstox_order_json_and_response\n";
}

static void test_oms_paper_execution_handler() {
    nexus::risk::RiskLimits limits{};
    nexus::risk::RiskManager risk{limits};

    nexus::oms::OrderManager oms{
        risk,
        [](const nexus::oms::Order&) {},
        [](const nexus::oms::Order& ord, nexus::oms::OrderManager& mgr) {
            mgr.set_exchange_order_id(ord.order_id, "PAPER_" + std::to_string(ord.order_id));
            mgr.on_fill(ord.order_id, ord.limit_price, ord.quantity);
        }};

    const auto buy_id = oms.submit_order(
        1,
        nexus::core::Side::Buy,
        nexus::core::OrderType::Limit,
        nexus::core::Price::from_double(100.0),
        10,
        nexus::core::Price::from_double(100.0));
    NEXUS_CHECK(buy_id != 0);

    const auto* found = oms.find_order(buy_id);
    NEXUS_CHECK(found != nullptr);
    NEXUS_CHECK(found->status == nexus::core::OrderStatus::Filled);
    NEXUS_CHECK(found->exchange_order_id == "PAPER_1");
    NEXUS_CHECK(oms.open_order_count() == 0);

    std::cout << "[PASS] test_oms_paper_execution_handler\n";
}

int main() {
    test_url_parsing();
    test_upstox_order_json_and_response();
    test_oms_paper_execution_handler();
    std::cout << "All test_upstox_oms tests passed.\n";
    return 0;
}
