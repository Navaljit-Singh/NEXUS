#include <nexus/core/http_client.hpp>
#include <nexus/core/time.hpp>

#include <boost/asio/connect.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/ssl/error.hpp>
#include <boost/asio/ssl/stream.hpp>
#include <boost/beast/core.hpp>
#include <boost/beast/http.hpp>
#include <boost/beast/ssl.hpp>
#include <boost/beast/version.hpp>

#include <stdexcept>

namespace nexus::core {

namespace beast = boost::beast;
namespace http  = beast::http;
namespace net   = boost::asio;
namespace ssl   = boost::asio::ssl;
using tcp       = net::ip::tcp;

ParsedUrl HttpClient::parse_url(const std::string& url) {
    ParsedUrl out{};
    const auto scheme_pos = url.find("://");
    if (scheme_pos == std::string::npos) {
        return out;
    }

    out.scheme = url.substr(0, scheme_pos);
    const std::size_t host_start = scheme_pos + 3;
    const auto path_pos = url.find('/', host_start);
    const std::string authority = (path_pos == std::string::npos)
        ? url.substr(host_start)
        : url.substr(host_start, path_pos - host_start);

    out.target = (path_pos == std::string::npos) ? "/" : url.substr(path_pos);

    const auto colon_pos = authority.rfind(':');
    if (colon_pos != std::string::npos) {
        out.host = authority.substr(0, colon_pos);
        out.port = authority.substr(colon_pos + 1);
    } else {
        out.host = authority;
        out.port = (out.scheme == "http" || out.scheme == "ws") ? "80" : "443";
    }

    out.valid = !out.host.empty() && !out.port.empty();
    return out;
}

HttpResponse HttpClient::request(
    const std::string& method,
    const std::string& url,
    const std::vector<std::pair<std::string, std::string>>& headers,
    const std::string& body,
    bool verify_ssl) {
    HttpResponse resp{};
    const auto start_ns = TimeUtil::monotonic_ns();

    const ParsedUrl parsed = parse_url(url);
    if (!parsed.valid) {
        resp.error = "Invalid URL: " + url;
        resp.round_trip_ns = TimeUtil::monotonic_ns() - start_ns;
        return resp;
    }

    try {
        net::io_context ioc;
        ssl::context ctx{ssl::context::tlsv12_client};
        ctx.set_default_verify_paths();
        ctx.set_verify_mode(verify_ssl ? ssl::verify_peer : ssl::verify_none);

        tcp::resolver resolver{ioc};
        beast::ssl_stream<beast::tcp_stream> stream{ioc, ctx};

        if (!SSL_set_tlsext_host_name(stream.native_handle(), parsed.host.c_str())) {
            resp.error = "Failed to set TLS SNI hostname";
            resp.round_trip_ns = TimeUtil::monotonic_ns() - start_ns;
            return resp;
        }

        const auto results = resolver.resolve(parsed.host, parsed.port);
        beast::get_lowest_layer(stream).connect(results);
        stream.handshake(ssl::stream_base::client);

        http::verb verb = http::verb::get;
        if (method == "POST")        verb = http::verb::post;
        else if (method == "DELETE") verb = http::verb::delete_;
        else if (method == "PUT")    verb = http::verb::put;

        http::request<http::string_body> req{verb, parsed.target, 11};
        req.set(http::field::host, parsed.host);
        req.set(http::field::user_agent, "NEXUS-TradingEngine/1.0");
        for (const auto& [k, v] : headers) {
            req.set(k, v);
        }
        if (!body.empty()) {
            req.body() = body;
            req.prepare_payload();
        }

        http::write(stream, req);

        beast::flat_buffer buffer;
        http::response<http::string_body> res;
        http::read(stream, buffer, res);

        resp.status_code = res.result_int();
        resp.body        = std::move(res.body());

        beast::error_code ec;
        stream.shutdown(ec);
    } catch (const std::exception& e) {
        resp.error = e.what();
    }

    resp.round_trip_ns = TimeUtil::monotonic_ns() - start_ns;
    return resp;
}

} // namespace nexus::core
