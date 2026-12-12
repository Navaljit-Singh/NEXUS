#include <nexus/storage/parquet_writer.hpp>
#include <nexus/core/event.hpp>
#include <nexus/core/types.hpp>

#include <iostream>
#include <filesystem>
#include <fstream>
#include <string>
#include <cstdlib>
#include <cmath>

#define NEXUS_CHECK(expr) \
    do { \
        if (!(expr)) { \
            std::cerr << "CHECK FAILED: " #expr " at " << __FILE__ << ":" << __LINE__ << '\n'; \
            std::abort(); \
        } \
    } while (0)

static void test_date_formatting() {
    // 1700000000 s in epoch ns = 1700000000000000000ULL -> 2023-11-14 (UTC)
    const nexus::core::TimestampNs ts = 1700000000ULL * 1000000000ULL;
    std::string date_str = nexus::storage::ParquetWriter::format_date(ts);
    NEXUS_CHECK(date_str == "2023-11-14");
    std::cout << "[PASS] test_date_formatting\n";
}

static void test_tick_writing_and_flush() {
    const std::string test_dir = "test_data_ticks";
    std::error_code ec;
    std::filesystem::remove_all(test_dir, ec);

    {
        nexus::storage::ParquetWriterConfig config;
        config.data_directory = test_dir;
        config.batch_size = 5;

        nexus::storage::ParquetWriter writer{config};

        // Write 3 ticks
        for (std::uint32_t i = 1; i <= 3; ++i) {
            nexus::core::TickData tick{};
            tick.instrument_id = 1;
            tick.exchange_ts = 1700000000ULL * 1000000000ULL + i;
            tick.recv_ts = tick.exchange_ts;
            tick.ltp = nexus::core::Price::from_double(2500.0 + i);
            tick.volume = 100 * i;
            writer.write_tick(tick);
        }

        NEXUS_CHECK(writer.pending_ticks() == 3);
        NEXUS_CHECK(writer.total_ticks_written() == 0);

        // Explicit flush
        writer.flush();
        NEXUS_CHECK(writer.pending_ticks() == 0);
        NEXUS_CHECK(writer.total_ticks_written() == 3);

        // Check file was generated
        const auto expected_file = std::filesystem::path(test_dir) / "ticks_1_2023-11-14.parquet";
        NEXUS_CHECK(std::filesystem::exists(expected_file));

#if defined(NEXUS_HAS_PARQUET)
        // Verify Parquet magic header and footer ("PAR1")
        std::ifstream in(expected_file, std::ios::binary);
        NEXUS_CHECK(in.is_open());
        char magic[4]{};
        in.read(magic, 4);
        NEXUS_CHECK(std::string(magic, 4) == "PAR1");
        in.seekg(-4, std::ios::end);
        in.read(magic, 4);
        NEXUS_CHECK(std::string(magic, 4) == "PAR1");
#endif

        // Second flush on same date/instrument should append without losing earlier rows
        for (std::uint32_t i = 4; i <= 5; ++i) {
            nexus::core::TickData tick{};
            tick.instrument_id = 1;
            tick.exchange_ts = 1700000000ULL * 1000000000ULL + i;
            tick.recv_ts = tick.exchange_ts;
            tick.ltp = nexus::core::Price::from_double(2500.0 + i);
            tick.volume = 100 * i;
            writer.write_event(nexus::core::MarketEvent{tick});
        }
        writer.flush();
        NEXUS_CHECK(writer.total_ticks_written() == 5);
    }

    std::filesystem::remove_all(test_dir, ec);
    std::cout << "[PASS] test_tick_writing_and_flush\n";
}

static void test_bar_auto_flush_on_batch_size() {
    const std::string test_dir = "test_data_bars";
    std::error_code ec;
    std::filesystem::remove_all(test_dir, ec);

    {
        nexus::storage::ParquetWriterConfig config;
        config.data_directory = test_dir;
        config.batch_size = 3;

        nexus::storage::ParquetWriter writer{config};

        for (std::uint32_t i = 1; i <= 3; ++i) {
            nexus::core::BarData bar{};
            bar.instrument_id = 2;
            bar.interval_seconds = 60;
            bar.bar_open_ts = 1700000000ULL * 1000000000ULL + i * 60;
            bar.open = nexus::core::Price::from_double(100.0);
            bar.high = nexus::core::Price::from_double(105.0);
            bar.low = nexus::core::Price::from_double(99.0);
            bar.close = nexus::core::Price::from_double(104.0);
            bar.volume = 500;
            writer.write_bar(bar);
        }

        // Batch size is 3 -> Should auto flush
        NEXUS_CHECK(writer.pending_bars() == 0);
        NEXUS_CHECK(writer.total_bars_written() == 3);

        const auto expected_file = std::filesystem::path(test_dir) / "bars_2_60s_2023-11-14.parquet";
        NEXUS_CHECK(std::filesystem::exists(expected_file));
    }

    std::filesystem::remove_all(test_dir, ec);
    std::cout << "[PASS] test_bar_auto_flush_on_batch_size\n";
}

int main() {
    std::cout << "Running test_parquet_writer...\n";
    test_date_formatting();
    test_tick_writing_and_flush();
    test_bar_auto_flush_on_batch_size();
    std::cout << "All test_parquet_writer tests passed successfully.\n";
    return 0;
}
