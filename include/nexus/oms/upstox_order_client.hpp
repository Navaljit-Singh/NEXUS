#pragma once

#include <nexus/core/types.hpp>
#include <nexus/oms/order.hpp>

#include <cstdint>
#include <string>

namespace nexus::oms {

struct UpstoxOrderRequest {
    std::string instrument_token{};
    nexus::core::Quantity quantity{0};
    std::string product{"I"}; // "I" = Intraday (MIS), "D" = Delivery (CNC)
    std::string validity{"DAY"};
    double price{0.0};
    double trigger_price{0.0};
    std::string order_type{"LIMIT"};      // "MARKET", "LIMIT", "SL", "SL-M"
    std::string transaction_type{"BUY"};  // "BUY", "SELL"
    std::string tag{};
    nexus::core::Quantity disclosed_quantity{0};
    bool is_amo{false};
    bool slice{true};
};

struct UpstoxOrderResponse {
    bool success{false};
    unsigned int http_status{0};
    std::string exchange_order_id{};
    std::string error_message{};
    std::uint64_t round_trip_ns{0};
};

class UpstoxOrderClient {
public:
    UpstoxOrderClient(std::string base_url,
                      std::string auth_token,
                      std::string algo_name = "");

    [[nodiscard]] UpstoxOrderResponse place_order(const UpstoxOrderRequest& req) const;
    [[nodiscard]] UpstoxOrderResponse cancel_order(const std::string& exchange_order_id) const;
    [[nodiscard]] ExchangeOrderUpdate fetch_order(const std::string& exchange_order_id) const;

    static std::string build_place_order_json(const UpstoxOrderRequest& req);
    static UpstoxOrderRequest to_upstox_request(const Order& order,
                                                const std::string& instrument_token);
    static UpstoxOrderResponse parse_order_response(unsigned int http_status,
                                                    const std::string& body,
                                                    std::uint64_t round_trip_ns);
    static ExchangeOrderUpdate parse_order_details(unsigned int http_status,
                                                   const std::string& body);

private:
    std::string base_url_;
    std::string auth_token_;
    std::string algo_name_;
};

} // namespace nexus::oms
