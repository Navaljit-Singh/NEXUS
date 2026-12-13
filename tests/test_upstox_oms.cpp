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

static void test_order_details_and_fill_delta() {
    const auto details = nexus::oms::UpstoxOrderClient::parse_order_details(
        200,
        R"({"status":"success","data":{"status":"complete","filled_quantity":10,"average_price":100.5,"status_message":""}})");
    NEXUS_CHECK(details.success);
    NEXUS_CHECK(details.status == "complete");
    NEXUS_CHECK(details.filled_quantity == 10);
    NEXUS_CHECK(details.average_price.to_double() > 100.49 && details.average_price.to_double() < 100.51);

    const auto rejected = nexus::oms::UpstoxOrderClient::parse_order_details(
        401, R"({"status":"error","errors":[{"message":"Invalid token"}]})");
    NEXUS_CHECK(!rejected.success);
    NEXUS_CHECK(rejected.message == "Invalid token");

    nexus::risk::RiskLimits limits{};
    nexus::risk::RiskManager risk{limits};
    nexus::oms::OrderManager oms{risk, [](const nexus::oms::Order&) {}};

    const auto id = oms.submit_order(
        7,
        nexus::core::Side::Buy,
        nexus::core::OrderType::Limit,
        nexus::core::Price::from_double(100.0),
        10,
        nexus::core::Price::from_double(100.0));
    NEXUS_CHECK(id != 0);
    oms.set_exchange_order_id(id, "EX123");

    nexus::oms::ExchangeOrderUpdate partial{};
    partial.success = true;
    partial.status = "open";
    partial.filled_quantity = 4;
    partial.average_price = nexus::core::Price::from_double(100.5);
    oms.apply_exchange_update(id, partial);
    NEXUS_CHECK(oms.find_order(id)->status == nexus::core::OrderStatus::PartiallyFilled);
    NEXUS_CHECK(oms.position_manager().net_qty(7) == 4);

    nexus::oms::ExchangeOrderUpdate full{};
    full.success = true;
    full.status = "complete";
    full.filled_quantity = 10;
    full.average_price = nexus::core::Price::from_double(100.4);
    oms.apply_exchange_update(id, full);
    NEXUS_CHECK(oms.find_order(id)->status == nexus::core::OrderStatus::Filled);
    NEXUS_CHECK(oms.position_manager().net_qty(7) == 10);
    NEXUS_CHECK(oms.working_orders().empty());

    const auto cancel_id = oms.submit_order(
        8,
        nexus::core::Side::Buy,
        nexus::core::OrderType::Limit,
        nexus::core::Price::from_double(50.0),
        2,
        nexus::core::Price::from_double(50.0));
    nexus::oms::ExchangeOrderUpdate still_open{};
    still_open.success = true;
    still_open.status = "not cancelled";
    oms.apply_exchange_update(cancel_id, still_open);
    NEXUS_CHECK(oms.find_order(cancel_id)->status == nexus::core::OrderStatus::New);

    nexus::oms::ExchangeOrderUpdate cancelled{};
    cancelled.success = true;
    cancelled.status = "cancelled";
    oms.apply_exchange_update(cancel_id, cancelled);
    NEXUS_CHECK(oms.find_order(cancel_id)->status == nexus::core::OrderStatus::Cancelled);

    std::cout << "[PASS] test_order_details_and_fill_delta\n";
}

int main() {
    test_url_parsing();
    test_upstox_order_json_and_response();
    test_oms_paper_execution_handler();
    test_order_details_and_fill_delta();
    std::cout << "All test_upstox_oms tests passed.\n";
    return 0;
}
