#pragma once

#include <nexus/core/event.hpp>
#include <nexus/core/types.hpp>

#include <string>
#include <vector>
#include <mutex>
#include <memory>
#include <filesystem>
#include <cstdint>

namespace nexus::storage {

struct ParquetWriterConfig {
    std::string data_directory{"data"};
    std::size_t batch_size{1000};
    bool auto_flush_on_destruction{true};
};

class ParquetWriter {
public:
    explicit ParquetWriter(ParquetWriterConfig config = {});
    ~ParquetWriter();

    // Ingest tick data into buffer
    void write_tick(const nexus::core::TickData& tick);

    // Ingest aggregated bar data into buffer
    void write_bar(const nexus::core::BarData& bar);

    // Ingest generic market event
    void write_event(const nexus::core::MarketEvent& event);

    // Force flush all buffered ticks and bars to disk
    void flush();

    // Close writer and flush remaining data
    void close();

    [[nodiscard]] std::size_t pending_ticks() const noexcept;
    [[nodiscard]] std::size_t pending_bars() const noexcept;
    [[nodiscard]] std::size_t total_ticks_written() const noexcept;
    [[nodiscard]] std::size_t total_bars_written() const noexcept;

    // Helper: format epoch nanoseconds timestamp into YYYY-MM-DD
    static std::string format_date(nexus::core::TimestampNs timestamp_ns);

private:
    void flush_ticks_unlocked();
    void flush_bars_unlocked();

    ParquetWriterConfig config_;
    mutable std::mutex mutex_;

    std::vector<nexus::core::TickData> tick_buffer_;
    std::vector<nexus::core::BarData>  bar_buffer_;

    std::size_t total_ticks_written_{0};
    std::size_t total_bars_written_{0};
    bool closed_{false};
};

} // namespace nexus::storage
