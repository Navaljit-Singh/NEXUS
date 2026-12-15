#include <nexus/market_data/market_data_decoder.hpp>
#include <MarketDataFeed.pb.h>

#include <nexus/core/types.hpp>
#include <nexus/core/time.hpp>
#include <nexus/core/logger.hpp>

#include <algorithm>

namespace nexus::market_data {

namespace proto = com::upstox::marketdatafeeder::rpc::proto;

nexus::core::TimestampNs to_epoch_ns(std::int64_t exchange_time, nexus::core::TimestampNs received_ns) {
    if (exchange_time <= 0) {
        return received_ns;
    }
    const auto value = static_cast<std::uint64_t>(exchange_time);
    if (value < 100'000'000'000ULL) {
        return value * 1'000'000'000ULL;
    }
    if (value < 100'000'000'000'000ULL) {
        return value * 1'000'000ULL;
    }
    return value;
}

MarketDataDecoder::MarketDataDecoder(EventCallback callback)
    : event_callback_(std::move(callback)) {}

nexus::core::InstrumentId MarketDataDecoder::register_instrument(const std::string& instrument_key) {
    auto it = key_to_id_.find(instrument_key);
    if (it != key_to_id_.end()) {
        return it->second;
    }
    const auto id = next_instrument_id_++;
    key_to_id_.emplace(instrument_key, id);
    id_to_key_.emplace(id, instrument_key);
    return id;
}

nexus::core::InstrumentId MarketDataDecoder::get_instrument_id(const std::string& instrument_key) const {
    auto it = key_to_id_.find(instrument_key);
    if (it != key_to_id_.end()) {
        return it->second;
    }
    return 0;
}

std::string MarketDataDecoder::get_instrument_key(nexus::core::InstrumentId instrument_id) const {
    auto it = id_to_key_.find(instrument_id);
    if (it != id_to_key_.end()) {
        return it->second;
    }
    return {};
}

void MarketDataDecoder::note_first_price(nexus::core::InstrumentId id, nexus::core::Price price) {
    if (!announced_prices_.insert(id).second) {
        return;
    }
    NEXUS_LOG_INFO("First price inst=", id, " ltp=", price.to_double());
}

int MarketDataDecoder::decode(const std::uint8_t* data, std::size_t length) {
    if (!data || length == 0) {
        return 0;
    }

    proto::FeedResponse response;
    if (!response.ParseFromArray(data, static_cast<int>(length))) {
        decode_errors_.fetch_add(1, std::memory_order_relaxed);
        NEXUS_LOG_ERROR("MarketDataDecoder: failed to parse protobuf payload of size ", length);
        return -1;
    }

    const auto recv_ts = nexus::core::TimeUtil::epoch_ns();
    int emitted_events = 0;

    for (const auto& [instrument_key, feed] : response.feeds()) {
        const auto inst_id = register_instrument(instrument_key);

        // Case 1: LTPC feed
        if (feed.has_ltpc()) {
            const auto& ltpc = feed.ltpc();
            nexus::core::TickData tick{};
            tick.instrument_id = inst_id;
            tick.exchange_ts   = to_epoch_ns(ltpc.ltt(), recv_ts);
            tick.recv_ts       = recv_ts;
            tick.ltp           = nexus::core::Price::from_double(ltpc.ltp());
            tick.volume        = static_cast<nexus::core::Quantity>(ltpc.ltq());
            note_first_price(inst_id, tick.ltp);

            event_callback_(nexus::core::MarketEvent{tick});
            emitted_events++;
        }
        // Case 2: Full Feed (Market or Index)
        else if (feed.has_fullfeed()) {
            const auto& full_feed = feed.fullfeed();

            if (full_feed.has_marketff()) {
                const auto& mff = full_feed.marketff();

                // Extract tick
                if (mff.has_ltpc()) {
                    const auto& ltpc = mff.ltpc();
                    nexus::core::TickData tick{};
                    tick.instrument_id = inst_id;
                    tick.exchange_ts   = to_epoch_ns(ltpc.ltt(), recv_ts);
                    tick.recv_ts       = recv_ts;
                    tick.ltp           = nexus::core::Price::from_double(ltpc.ltp());
                    tick.volume        = static_cast<nexus::core::Quantity>(ltpc.ltq());
                    note_first_price(inst_id, tick.ltp);

                    // Top of book if available
                    if (mff.has_marketlevel() && mff.marketlevel().bidaskquote_size() > 0) {
                        const auto& top_quote = mff.marketlevel().bidaskquote(0);
                        tick.bid     = nexus::core::Price::from_double(top_quote.bp());
                        tick.ask     = nexus::core::Price::from_double(top_quote.ap());
                        tick.bid_qty = static_cast<nexus::core::Quantity>(top_quote.bq());
                        tick.ask_qty = static_cast<nexus::core::Quantity>(top_quote.aq());
                    }

                    event_callback_(nexus::core::MarketEvent{tick});
                    emitted_events++;
                }

                // Extract L2 Order Book depth
                if (mff.has_marketlevel()) {
                    nexus::core::BookUpdate book{};
                    book.instrument_id = inst_id;
                    book.exchange_ts   = recv_ts;

                    const auto quote_count = std::min(mff.marketlevel().bidaskquote_size(), 5);
                    for (int i = 0; i < quote_count; ++i) {
                        const auto& q = mff.marketlevel().bidaskquote(i);
                        book.bids[i] = {nexus::core::Price::from_double(q.bp()), static_cast<nexus::core::Quantity>(q.bq())};
                        book.asks[i] = {nexus::core::Price::from_double(q.ap()), static_cast<nexus::core::Quantity>(q.aq())};
                    }

                    event_callback_(nexus::core::MarketEvent{book});
                    emitted_events++;
                }
            } else if (full_feed.has_indexff()) {
                const auto& iff = full_feed.indexff();
                if (iff.has_ltpc()) {
                    const auto& ltpc = iff.ltpc();
                    nexus::core::TickData tick{};
                    tick.instrument_id = inst_id;
                    tick.exchange_ts   = to_epoch_ns(ltpc.ltt(), recv_ts);
                    tick.recv_ts       = recv_ts;
                    tick.ltp           = nexus::core::Price::from_double(ltpc.ltp());
                    tick.volume        = static_cast<nexus::core::Quantity>(ltpc.ltq());
                    note_first_price(inst_id, tick.ltp);

                    event_callback_(nexus::core::MarketEvent{tick});
                    emitted_events++;
                }
            }
        }
    }

    messages_decoded_.fetch_add(1, std::memory_order_relaxed);
    return emitted_events;
}

} // namespace nexus::market_data
