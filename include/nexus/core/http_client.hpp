#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace nexus::core {

struct ParsedUrl {
    std::string scheme{};
    std::string host{};
    std::string port{};
    std::string target{"/"};
    bool valid{false};
};

struct HttpResponse {
    unsigned int status_code{0};
    std::string body{};
    std::string error{};
    std::uint64_t round_trip_ns{0};

    [[nodiscard]] bool ok() const noexcept {
        return error.empty() && status_code >= 200 && status_code < 300;
    }
};

class HttpClient {
public:
    static ParsedUrl parse_url(const std::string& url);

    static HttpResponse request(
        const std::string& method,
        const std::string& url,
        const std::vector<std::pair<std::string, std::string>>& headers = {},
        const std::string& body = "",
        bool verify_ssl = true);
};

} // namespace nexus::core
