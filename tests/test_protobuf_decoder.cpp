#include <nexus/market_data/market_data_decoder.hpp>
#include <MarketDataFeed.pb.h>

#include <iostream>
#include <vector>
#include <cstdlib>
#include <cmath>

namespace proto = com::upstox::marketdatafeeder::rpc::proto;

#define NEXUS_CHECK(expr) \
    do { \
        if (!(expr)) { \
            std::cerr << "CHECK FAILED: " #expr " at " << __FILE__ << ":" << __LINE__ << '\n'; \
            std::abort(); \
        } \
    } while (0)

static bool approx_eq(double a, double b, double eps = 1e-4) {
    return std::fabs(a - b) < eps;
}

// ---------------------------------------------------------------------------
// test_ltpc_decode
// ---------------------------------------------------------------------------
static void test_ltpc_decode() {
    int tick_count = 0;
    nexus::core::TickData last_tick{};

    nexus::market_data::MarketDataDecoder decoder([&](const nexus::core::MarketEvent& ev) {
        if (std::holds_alternative<nexus::core::TickData>(ev)) {
            last_tick = std::get<nexus::core::TickData>(ev);
            tick_count++;
        }
    });

    proto::FeedResponse response;
    response.set_type(proto::Type::live_feed);
    response.set_currentts(1700000000000LL);

    proto::Feed feed;
    auto* ltpc = feed.mutable_ltpc();
    ltpc->set_ltp(2450.75);
    ltpc->set_ltt(1700000000000LL);
    ltpc->set_ltq(150);
    ltpc->set_cp(2440.00);

    (*response.mutable_feeds())["NSE_EQ|INE002A01018"] = feed;

    std::string serialized;
    NEXUS_CHECK(response.SerializeToString(&serialized));

    int count = decoder.decode(reinterpret_cast<const std::uint8_t*>(serialized.data()), serialized.size());
    NEXUS_CHECK(count == 1);
    NEXUS_CHECK(tick_count == 1);
    NEXUS_CHECK(approx_eq(last_tick.ltp.to_double(), 2450.75));
    NEXUS_CHECK(last_tick.volume == 150);

    std::cout << "[PASS] test_ltpc_decode\n";
}

// ---------------------------------------------------------------------------
// test_full_feed_decode
// ---------------------------------------------------------------------------
static void test_full_feed_decode() {
    int tick_count = 0;
    int book_count = 0;
    int bar_count = 0;
    nexus::core::BookUpdate last_book{};

    nexus::market_data::MarketDataDecoder decoder([&](const nexus::core::MarketEvent& ev) {
        if (std::holds_alternative<nexus::core::TickData>(ev)) {
            tick_count++;
        } else if (std::holds_alternative<nexus::core::BookUpdate>(ev)) {
            last_book = std::get<nexus::core::BookUpdate>(ev);
            book_count++;
        } else if (std::holds_alternative<nexus::core::BarData>(ev)) {
            bar_count++;
        }
    });

    proto::FeedResponse response;
    response.set_type(proto::Type::live_feed);

    proto::Feed feed;
    auto* full_feed = feed.mutable_fullfeed();
    auto* mff = full_feed->mutable_marketff();

    auto* ltpc = mff->mutable_ltpc();
    ltpc->set_ltp(3500.50);
    ltpc->set_ltt(1700000005000LL);
    ltpc->set_ltq(50);
    ltpc->set_cp(3490.00);

    auto* ml = mff->mutable_marketlevel();
    for (int i = 0; i < 5; ++i) {
        auto* q = ml->add_bidaskquote();
        q->set_bp(3500.0 - i * 0.5);
        q->set_bq(100 * (i + 1));
        q->set_ap(3500.5 + i * 0.5);
        q->set_aq(200 * (i + 1));
    }

    auto* ohlc_container = mff->mutable_marketohlc();
    auto* ohlc = ohlc_container->add_ohlc();
    ohlc->set_open(3495.0);
    ohlc->set_high(3510.0);
    ohlc->set_low(3490.0);
    ohlc->set_close(3500.5);
    ohlc->set_volume(5000);
    ohlc->set_ts(1700000000000LL);

    (*response.mutable_feeds())["NSE_EQ|INE467B01029"] = feed;

    std::string serialized;
    NEXUS_CHECK(response.SerializeToString(&serialized));

    int count = decoder.decode(reinterpret_cast<const std::uint8_t*>(serialized.data()), serialized.size());
    NEXUS_CHECK(count == 2); // tick and book; exchange OHLC is not a strategy bar
    NEXUS_CHECK(tick_count == 1);
    NEXUS_CHECK(book_count == 1);
    NEXUS_CHECK(bar_count == 0);

    // Verify depth ladder
    NEXUS_CHECK(approx_eq(last_book.bids[0].first.to_double(), 3500.0));
    NEXUS_CHECK(last_book.bids[0].second == 100);
    NEXUS_CHECK(approx_eq(last_book.asks[0].first.to_double(), 3500.5));
    NEXUS_CHECK(last_book.asks[0].second == 200);

    std::cout << "[PASS] test_full_feed_decode\n";
}

int main() {
    test_ltpc_decode();
    test_full_feed_decode();
    std::cout << "All Protobuf Decoder tests passed.\n";
    return 0;
}
