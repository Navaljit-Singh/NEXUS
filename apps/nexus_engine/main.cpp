#include "nexus/core/config.hpp"
#include "nexus/core/latency_tracker.hpp"
#include "nexus/core/logger.hpp"
#include "nexus/core/spsc_queue.hpp"
#include "nexus/core/thread_utils.hpp"
#include "nexus/core/time.hpp"
#include "nexus/core/types.hpp"
#include "nexus/market_data/upstox_feed.hpp"
#include "nexus/oms/order_manager.hpp"
#include "nexus/oms/upstox_order_client.hpp"
#include "nexus/order_book/bar_aggregator.hpp"
#include "nexus/order_book/order_book.hpp"
#include "nexus/risk/risk_manager.hpp"
#include "nexus/storage/parquet_writer.hpp"
#include "nexus/strategy/sample_strategy.hpp"

#include <atomic>
#include <chrono>
#include <csignal>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <unordered_map>

namespace {

std::atomic<bool> g_running{true};

void signal_handler(int /*signum*/) noexcept {
    g_running.store(false, std::memory_order_relaxed);
}

void print_usage(const char* prog) {
    std::cout << "Usage: " << prog << " [options]\n"
              << "Options:\n"
              << "  --config <path>            Path to JSON config (default: configs/nexus_config.json)\n"
              << "  --env <sim|paper|live>     Override execution environment\n"
              << "  --help                     Show this help message\n";
}

} // namespace

int main(int argc, char* argv[]) {
    std::string config_path = "configs/nexus_config.json";
    std::string env_override;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--help" || arg == "-h") {
            print_usage(argv[0]);
            return 0;
        } else if (arg == "--config" && i + 1 < argc) {
            config_path = argv[++i];
        } else if (arg == "--env" && i + 1 < argc) {
            env_override = argv[++i];
        }
    }

    std::signal(SIGINT, signal_handler);
    std::signal(SIGTERM, signal_handler);

    // 1. Load runtime configuration
    nexus::core::NexusConfig cfg{};
    if (std::filesystem::exists(config_path)) {
        try {
            cfg = nexus::core::ConfigLoader::load_from_file(config_path);
        } catch (const std::exception& e) {
            std::cerr << "Warning: failed to load config '" << config_path
                      << "' (" << e.what() << "); using defaults.\n";
        }
    }
    if (!env_override.empty()) {
        cfg.environment = nexus::core::ConfigLoader::parse_environment(env_override);
    }

    // 2. Initialize async SPSC logger
    std::error_code fs_ec;
    const auto log_parent = std::filesystem::path(cfg.logging.log_file).parent_path();
    if (!log_parent.empty()) {
        std::filesystem::create_directories(log_parent, fs_ec);
    }
    nexus::core::Logger::instance().init(
        cfg.logging.log_file, cfg.logging.level, cfg.logging.console_output);

    NEXUS_LOG_INFO("NEXUS engine [", cfg.engine_name, "] starting in [",
                   nexus::core::to_string(cfg.environment), "] mode with ",
                   cfg.market_data.subscriptions.size(), " instruments");

    // 3. Risk manager, Upstox REST client, and OMS
    nexus::risk::RiskManager risk_manager{cfg.risk};
    nexus::oms::UpstoxOrderClient upstox_order_client{
        cfg.upstox.order_api_base_url,
        cfg.upstox.auth_token,
        cfg.upstox.algo_name};

    std::atomic<std::uint64_t> orders_submitted{0};
    std::atomic<std::uint64_t> orders_filled{0};

    nexus::oms::OrderManager order_manager{
        risk_manager,
        [&orders_filled](const nexus::oms::Order& order) {
            if (order.status == nexus::core::OrderStatus::Filled) {
                orders_filled.fetch_add(1, std::memory_order_relaxed);
            }
            NEXUS_LOG_INFO("Order update: ID=", order.order_id,
                           " inst=", order.instrument_id,
                           " status=", nexus::core::to_string(order.status),
                           " px=", order.limit_price.to_double());
        }};

    // 4. Lock-free SPSC queues decoupling Market Data -> Strategy -> Storage
    using EventQueue = nexus::core::SPSCQueue<nexus::core::MarketEvent, 65536>;
    auto md_to_strategy_queue      = std::make_unique<EventQueue>();
    auto strategy_to_storage_queue = std::make_unique<EventQueue>();
    std::atomic<std::uint64_t> dropped_md_events{0};
    std::atomic<std::uint64_t> dropped_storage_events{0};

    // 5. Market data feed client (runs network/mock thread, pushes into md_to_strategy_queue)
    const bool force_mock = (cfg.environment == nexus::core::EngineEnvironment::Simulation) ||
                            cfg.upstox.auth_token.empty();
    if (cfg.environment == nexus::core::EngineEnvironment::Live && cfg.upstox.auth_token.empty()) {
        NEXUS_LOG_WARN("Live environment requested without auth_token/UPSTOX_ACCESS_TOKEN; running feed in mock mode");
    }

    nexus::market_data::UpstoxFeedClient feed_client{
        cfg.upstox.auth_token,
        cfg.market_data.subscriptions,
        [&md_to_strategy_queue, &dropped_md_events](const nexus::core::MarketEvent& event) {
            if (!md_to_strategy_queue->push(event)) {
                dropped_md_events.fetch_add(1, std::memory_order_relaxed);
            }
        },
        force_mock,
        cfg.market_data.feed_mode,
        cfg.upstox.market_data_authorize_url};

    // Configure OMS execution handler (Paper fill simulation vs Live Upstox REST)
    order_manager.set_execution_handler(
        [&cfg, &feed_client, &upstox_order_client](const nexus::oms::Order& order,
                                                   nexus::oms::OrderManager& oms) {
            if (cfg.environment == nexus::core::EngineEnvironment::Live &&
                !cfg.upstox.auth_token.empty()) {
                const auto inst_key = feed_client.get_instrument_key(order.instrument_id);
                const auto req      = nexus::oms::UpstoxOrderClient::to_upstox_request(order, inst_key);
                const auto resp     = upstox_order_client.place_order(req);
                if (resp.success) {
                    oms.set_exchange_order_id(order.order_id, resp.exchange_order_id);
                    NEXUS_LOG_INFO("Upstox live order placed: exch_id=", resp.exchange_order_id,
                                   " rtt_us=", resp.round_trip_ns / 1000.0);
                } else {
                    oms.on_reject(order.order_id, resp.error_message);
                }
            } else {
                // Paper / Simulation fill at limit price
                oms.on_fill(order.order_id, order.limit_price, order.quantity);
            }
        });

    // 6. Per-instrument OrderBooks, BarAggregators, and Strategies on Strategy thread
    std::unordered_map<nexus::core::InstrumentId, std::unique_ptr<nexus::order_book::OrderBook>> order_books;
    std::unordered_map<nexus::core::InstrumentId, std::unique_ptr<nexus::order_book::BarAggregator>> bar_aggs;
    std::unordered_map<nexus::core::InstrumentId, std::unique_ptr<nexus::strategy::EMACrossStrategy>> strategies;
    std::unordered_map<nexus::core::InstrumentId, nexus::core::Price> last_prices;

    for (const auto& sub : cfg.market_data.subscriptions) {
        const auto inst_id = feed_client.get_instrument_id(sub);
        if (inst_id == 0) continue;

        order_books.emplace(inst_id, std::make_unique<nexus::order_book::OrderBook>(inst_id));
        strategies.emplace(inst_id, std::make_unique<nexus::strategy::EMACrossStrategy>(
            9, 21,
            [&order_manager, &last_prices, &orders_submitted](const nexus::strategy::SignalResult& sig,
                                                              nexus::core::InstrumentId id) {
                const auto side = (sig.action == nexus::strategy::SignalResult::Action::Buy)
                    ? nexus::core::Side::Buy
                    : nexus::core::Side::Sell;
                const auto ref_px = last_prices.contains(id) ? last_prices[id] : sig.target_price;
                const auto oid = order_manager.submit_order(
                    id, side, nexus::core::OrderType::Limit, sig.target_price, sig.quantity, ref_px);
                if (oid != 0) {
                    orders_submitted.fetch_add(1, std::memory_order_relaxed);
                }
            },
            10));

        bar_aggs.emplace(inst_id, std::make_unique<nexus::order_book::BarAggregator>(
            inst_id,
            cfg.market_data.synthetic_bar_interval_seconds,
            [&strategies, &strategy_to_storage_queue, &dropped_storage_events](const nexus::core::BarData& bar) {
                if (auto it = strategies.find(bar.instrument_id); it != strategies.end()) {
                    it->second->on_bar(bar);
                }
                if (!strategy_to_storage_queue->push(nexus::core::MarketEvent{bar})) {
                    dropped_storage_events.fetch_add(1, std::memory_order_relaxed);
                }
            }));
    }

    // 7. Start Background Storage Thread (ParquetWriter isolated from hot path)
    nexus::storage::ParquetWriter parquet_writer{
        {cfg.storage.parquet_directory, cfg.storage.batch_size}};
    std::atomic<bool> storage_running{true};
    std::thread storage_thread([&]() {
        nexus::core::MarketEvent ev;
        while (storage_running.load(std::memory_order_acquire) ||
               !strategy_to_storage_queue->empty()) {
            if (strategy_to_storage_queue->pop(ev)) {
                parquet_writer.write_event(ev);
            } else {
                std::this_thread::sleep_for(std::chrono::microseconds{100});
            }
        }
        parquet_writer.close();
    });

    // 8. Start Strategy Hot Thread (consumes md_to_strategy_queue)
    nexus::core::LatencyTracker<65536> latency_tracker;
    std::atomic<bool> strategy_running{true};
    std::thread strategy_thread([&]() {
        if (nexus::core::ThreadUtil::pin_current_thread(cfg.cpu_affinity.strategy_thread)) {
            NEXUS_LOG_INFO("Strategy thread pinned to CPU core ", cfg.cpu_affinity.strategy_thread);
        }

        nexus::core::MarketEvent ev;
        while (strategy_running.load(std::memory_order_acquire) ||
               !md_to_strategy_queue->empty()) {
            if (md_to_strategy_queue->pop(ev)) {
                const auto t_start = nexus::core::TimeUtil::monotonic_ns();

                std::visit([&](auto&& item) {
                    using T = std::decay_t<decltype(item)>;
                    const auto id = item.instrument_id;

                    if constexpr (std::is_same_v<T, nexus::core::BookUpdate>) {
                        if (auto it = order_books.find(id); it != order_books.end()) {
                            it->second->update(item);
                        }
                        if (auto it = strategies.find(id); it != strategies.end()) {
                            it->second->on_book_update(item);
                        }
                    } else if constexpr (std::is_same_v<T, nexus::core::TickData>) {
                        last_prices[id] = item.ltp;
                        if (auto it = bar_aggs.find(id); it != bar_aggs.end()) {
                            it->second->on_tick(item);
                        }
                        if (auto it = strategies.find(id); it != strategies.end()) {
                            it->second->on_tick(item);
                        }
                        if (!strategy_to_storage_queue->push(ev)) {
                            dropped_storage_events.fetch_add(1, std::memory_order_relaxed);
                        }
                    } else if constexpr (std::is_same_v<T, nexus::core::BarData>) {
                        if (auto it = strategies.find(id); it != strategies.end()) {
                            it->second->on_bar(item);
                        }
                        if (!strategy_to_storage_queue->push(ev)) {
                            dropped_storage_events.fetch_add(1, std::memory_order_relaxed);
                        }
                    }
                }, ev);

                const auto proc_ns = nexus::core::TimeUtil::monotonic_ns() - t_start;
                latency_tracker.record(proc_ns);
            } else {
                std::this_thread::sleep_for(std::chrono::microseconds{10});
            }
        }

        for (auto& [id, agg] : bar_aggs) {
            agg->flush();
        }
    });

    // 9. Connect Market Data Feed
    feed_client.connect();
    NEXUS_LOG_INFO("NEXUS engine running. Press Ctrl+C to stop.");

    while (g_running.load(std::memory_order_relaxed)) {
        std::this_thread::sleep_for(std::chrono::milliseconds{100});
    }

    NEXUS_LOG_INFO("Shutting down NEXUS engine...");

    // 10. Ordered pipeline drain & shutdown
    feed_client.disconnect();

    strategy_running.store(false, std::memory_order_release);
    if (strategy_thread.joinable()) {
        strategy_thread.join();
    }

    storage_running.store(false, std::memory_order_release);
    if (storage_thread.joinable()) {
        storage_thread.join();
    }

    // 11. Print telemetry & latency stats
    const auto stats = latency_tracker.compute_stats();
    NEXUS_LOG_INFO("Telemetry: msgs_rx=", feed_client.messages_received(),
                   " events_decoded=", feed_client.events_decoded(),
                   " orders_submitted=", orders_submitted.load(),
                   " orders_filled=", orders_filled.load(),
                   " ticks_parquet=", parquet_writer.total_ticks_written(),
                   " bars_parquet=", parquet_writer.total_bars_written(),
                   " dropped_md=", dropped_md_events.load(),
                   " dropped_storage=", dropped_storage_events.load(),
                   " realised_pnl_inr=", risk_manager.realised_pnl());

    if (stats.count > 0) {
        NEXUS_LOG_INFO("Hot-Path Processing Latency (ns) [samples=", stats.count,
                       "]: min=", stats.min_ns,
                       " p50=", stats.p50_ns,
                       " p95=", stats.p95_ns,
                       " p99=", stats.p99_ns,
                       " max=", stats.max_ns);
    }

    nexus::core::Logger::instance().shutdown();
    return 0;
}
