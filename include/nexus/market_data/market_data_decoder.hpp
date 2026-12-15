#pragma once

#include <nexus/core/event.hpp>
#include <nexus/core/types.hpp>
#include <nexus/core/time.hpp>
#include <nexus/core/logger.hpp>

#include <cstdint>
#include <cstddef>
#include <string>
#include <string_view>
#include <functional>
#include <unordered_map>
#include <unordered_set>
#include <atomic>

namespace nexus::market_data {

class MarketDataDecoder {
public:
    using EventCallback = std::function<void(const nexus::core::MarketEvent&)>;

    explicit MarketDataDecoder(EventCallback callback);
    ~MarketDataDecoder() = default;

    // Register or get mapped InstrumentId for a symbol string (e.g. "NSE_EQ|INE002A01018")
    nexus::core::InstrumentId register_instrument(const std::string& instrument_key);
    [[nodiscard]] nexus::core::InstrumentId get_instrument_id(const std::string& instrument_key) const;
    [[nodiscard]] std::string get_instrument_key(nexus::core::InstrumentId instrument_id) const;

    /**
     * @brief Decode binary Protobuf payload received from Upstox WebSocket feed.
     * @param data Pointer to raw binary payload bytes
     * @param length Size of payload in bytes
     * @return Number of MarketEvents emitted, or -1 on decode failure
     */
    int decode(const std::uint8_t* data, std::size_t length);

    void note_first_price(nexus::core::InstrumentId id, nexus::core::Price price);

    [[nodiscard]] std::uint64_t total_messages_decoded() const noexcept {
        return messages_decoded_.load(std::memory_order_relaxed);
    }

    [[nodiscard]] std::uint64_t total_decode_errors() const noexcept {
        return decode_errors_.load(std::memory_order_relaxed);
    }

private:
    EventCallback event_callback_;

    // Instrument key string to internal integer ID lookup table
    std::unordered_map<std::string, nexus::core::InstrumentId> key_to_id_;
    std::unordered_map<nexus::core::InstrumentId, std::string> id_to_key_;
    std::unordered_map<nexus::core::InstrumentId, nexus::core::TimestampNs> last_ltt_map_;
    std::unordered_set<nexus::core::InstrumentId> announced_prices_;
    nexus::core::InstrumentId next_instrument_id_{1};

    std::atomic<std::uint64_t> messages_decoded_{0};
    std::atomic<std::uint64_t> decode_errors_{0};
};

} // namespace nexus::market_data
