#include <nexus/oms/upstox_order_client.hpp>
#include <nexus/core/http_client.hpp>

#include <boost/property_tree/json_parser.hpp>
#include <boost/property_tree/ptree.hpp>

#include <cmath>
#include <iomanip>
#include <sstream>
#include <utility>

namespace nexus::oms {

UpstoxOrderClient::UpstoxOrderClient(std::string base_url,
                                     std::string auth_token,
                                     std::string algo_name)
    : base_url_(std::move(base_url))
    , auth_token_(std::move(auth_token))
    , algo_name_(std::move(algo_name)) {
    while (!base_url_.empty() && base_url_.back() == '/') {
        base_url_.pop_back();
    }
}

std::string UpstoxOrderClient::build_place_order_json(const UpstoxOrderRequest& req) {
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(4)
        << "{"
        << "\"quantity\":" << req.quantity << ","
        << "\"product\":\"" << req.product << "\","
        << "\"validity\":\"" << req.validity << "\","
        << "\"price\":" << req.price << ","
        << "\"tag\":\"" << req.tag << "\","
        << "\"instrument_token\":\"" << req.instrument_token << "\","
        << "\"order_type\":\"" << req.order_type << "\","
        << "\"transaction_type\":\"" << req.transaction_type << "\","
        << "\"disclosed_quantity\":" << req.disclosed_quantity << ","
        << "\"trigger_price\":" << req.trigger_price << ","
        << "\"is_amo\":" << (req.is_amo ? "true" : "false") << ","
        << "\"slice\":" << (req.slice ? "true" : "false")
        << "}";
    return oss.str();
}

UpstoxOrderRequest UpstoxOrderClient::to_upstox_request(
    const Order& order,
    const std::string& instrument_token) {
    UpstoxOrderRequest req{};
    req.instrument_token = instrument_token;
    req.quantity         = order.quantity;
    req.validity         = (order.tif == nexus::core::TimeInForce::IOC) ? "IOC" : "DAY";
    req.transaction_type = (order.side == nexus::core::Side::Buy) ? "BUY" : "SELL";
    req.tag              = order.client_order_id.empty()
        ? ("nexus_" + std::to_string(order.order_id))
        : order.client_order_id;

    switch (order.type) {
        case nexus::core::OrderType::Market:
            req.order_type = "MARKET";
            req.price      = 0.0;
            break;
        case nexus::core::OrderType::StopLossLimit:
            req.order_type    = "SL";
            req.price         = order.limit_price.to_double();
            req.trigger_price = order.limit_price.to_double();
            break;
        case nexus::core::OrderType::StopLoss:
            req.order_type    = "SL-M";
            req.price         = 0.0;
            req.trigger_price = order.limit_price.to_double();
            break;
        case nexus::core::OrderType::Limit:
        default:
            req.order_type = "LIMIT";
            req.price      = order.limit_price.to_double();
            break;
    }
    return req;
}

namespace {

double read_number(const boost::property_tree::ptree& pt, const std::string& key) {
    if (auto value = pt.get_optional<double>(key)) {
        return *value;
    }
    if (auto text = pt.get_optional<std::string>(key)) {
        try {
            return std::stod(*text);
        } catch (const std::exception&) {
            return 0.0;
        }
    }
    return 0.0;
}

std::string first_error_message(const boost::property_tree::ptree& pt) {
    if (auto errs = pt.get_child_optional("errors")) {
        for (const auto& item : *errs) {
            const auto msg = item.second.get<std::string>("message", "");
            if (!msg.empty()) {
                return msg;
            }
        }
    }
    return {};
}

} // namespace

ExchangeOrderUpdate UpstoxOrderClient::parse_order_details(unsigned int http_status,
                                                           const std::string& body) {
    ExchangeOrderUpdate out{};
    if (body.empty()) {
        out.message = "Empty response body (HTTP " + std::to_string(http_status) + ")";
        return out;
    }

    try {
        std::istringstream iss(body);
        boost::property_tree::ptree pt;
        boost::property_tree::read_json(iss, pt);

        const auto status = pt.get<std::string>("status", "");
        if (http_status < 200 || http_status >= 300 || status != "success") {
            out.message = first_error_message(pt);
            if (out.message.empty()) {
                out.message = "HTTP " + std::to_string(http_status) + ": " + body;
            }
            return out;
        }

        out.success = true;
        out.status = pt.get<std::string>("data.status", "");
        out.message = pt.get<std::string>("data.status_message", "");
        const double filled = read_number(pt, "data.filled_quantity");
        if (filled > 0.0) {
            out.filled_quantity = static_cast<nexus::core::Quantity>(std::llround(filled));
        }
        const double average = read_number(pt, "data.average_price");
        if (average > 0.0) {
            out.average_price = nexus::core::Price::from_double(average);
        }
    } catch (const std::exception& e) {
        out.success = false;
        out.message = std::string("JSON parse error: ") + e.what();
    }
    return out;
}

UpstoxOrderResponse UpstoxOrderClient::parse_order_response(
    unsigned int http_status,
    const std::string& body,
    std::uint64_t round_trip_ns) {
    UpstoxOrderResponse out{};
    out.http_status   = http_status;
    out.round_trip_ns = round_trip_ns;

    if (body.empty()) {
        out.error_message = "Empty response body (HTTP " + std::to_string(http_status) + ")";
        return out;
    }

    try {
        std::istringstream iss(body);
        boost::property_tree::ptree pt;
        boost::property_tree::read_json(iss, pt);

        const auto status = pt.get<std::string>("status", "");
        if (http_status >= 200 && http_status < 300 && status == "success") {
            out.success = true;
            // v2 returns data.order_id; v3 may return data.order_ids[0]
            out.exchange_order_id = pt.get<std::string>("data.order_id", "");
            if (out.exchange_order_id.empty()) {
                if (auto ids = pt.get_child_optional("data.order_ids")) {
                    for (const auto& item : *ids) {
                        out.exchange_order_id = item.second.get_value<std::string>();
                        break;
                    }
                }
            }
            return out;
        }

        if (auto errs = pt.get_child_optional("errors")) {
            for (const auto& item : *errs) {
                const auto msg = item.second.get<std::string>("message", "");
                if (!msg.empty()) {
                    out.error_message = msg;
                    break;
                }
            }
        }
        if (out.error_message.empty()) {
            out.error_message = "HTTP " + std::to_string(http_status) + ": " + body;
        }
    } catch (const std::exception& e) {
        out.error_message = std::string("JSON parse error: ") + e.what();
    }

    return out;
}

UpstoxOrderResponse UpstoxOrderClient::place_order(const UpstoxOrderRequest& req) const {
    if (auth_token_.empty()) {
        UpstoxOrderResponse err{};
        err.error_message = "Missing Upstox auth_token for live order placement";
        return err;
    }

    std::vector<std::pair<std::string, std::string>> headers{
        {"Content-Type", "application/json"},
        {"Accept", "application/json"},
        {"Authorization", "Bearer " + auth_token_},
    };
    if (!algo_name_.empty()) {
        headers.emplace_back("X-Algo-Name", algo_name_);
    }

    const auto url  = base_url_ + "/order/place";
    const auto body = build_place_order_json(req);
    const auto http_resp = nexus::core::HttpClient::request("POST", url, headers, body);

    if (!http_resp.error.empty()) {
        UpstoxOrderResponse err{};
        err.round_trip_ns = http_resp.round_trip_ns;
        err.error_message = http_resp.error;
        return err;
    }
    return parse_order_response(http_resp.status_code, http_resp.body, http_resp.round_trip_ns);
}

UpstoxOrderResponse UpstoxOrderClient::cancel_order(const std::string& exchange_order_id) const {
    if (auth_token_.empty()) {
        UpstoxOrderResponse err{};
        err.error_message = "Missing Upstox auth_token for live order cancel";
        return err;
    }

    std::vector<std::pair<std::string, std::string>> headers{
        {"Accept", "application/json"},
        {"Authorization", "Bearer " + auth_token_},
    };
    if (!algo_name_.empty()) {
        headers.emplace_back("X-Algo-Name", algo_name_);
    }

    const auto url = base_url_ + "/order/cancel?order_id=" + exchange_order_id;
    const auto http_resp = nexus::core::HttpClient::request("DELETE", url, headers);

    if (!http_resp.error.empty()) {
        UpstoxOrderResponse err{};
        err.round_trip_ns = http_resp.round_trip_ns;
        err.error_message = http_resp.error;
        return err;
    }
    return parse_order_response(http_resp.status_code, http_resp.body, http_resp.round_trip_ns);
}

ExchangeOrderUpdate UpstoxOrderClient::fetch_order(const std::string& exchange_order_id) const {
    if (auth_token_.empty()) {
        ExchangeOrderUpdate err{};
        err.message = "Missing Upstox auth_token for order status";
        return err;
    }

    std::vector<std::pair<std::string, std::string>> headers{
        {"Accept", "application/json"},
        {"Authorization", "Bearer " + auth_token_},
    };
    if (!algo_name_.empty()) {
        headers.emplace_back("X-Algo-Name", algo_name_);
    }

    const auto url = base_url_ + "/order/details?order_id=" + exchange_order_id;
    const auto http_resp = nexus::core::HttpClient::request("GET", url, headers);
    if (!http_resp.error.empty()) {
        ExchangeOrderUpdate err{};
        err.message = http_resp.error;
        return err;
    }
    return parse_order_details(http_resp.status_code, http_resp.body);
}

} // namespace nexus::oms
