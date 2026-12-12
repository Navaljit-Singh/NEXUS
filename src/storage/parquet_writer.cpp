#include <nexus/storage/parquet_writer.hpp>
#include <nexus/core/logger.hpp>
#include <nexus/core/time.hpp>

#include <ctime>
#include <fstream>
#include <sstream>
#include <map>
#include <utility>

#if defined(NEXUS_HAS_PARQUET)
#include <arrow/api.h>
#include <arrow/io/api.h>
#include <parquet/arrow/reader.h>
#include <parquet/arrow/writer.h>
#endif

namespace nexus::storage {

#if defined(NEXUS_HAS_PARQUET)
namespace {

bool write_parquet_table(const std::string& filepath,
                         const std::shared_ptr<arrow::Table>& new_table) {
    std::shared_ptr<arrow::Table> table_to_write = new_table;

    std::error_code ec;
    if (std::filesystem::exists(filepath, ec) &&
        std::filesystem::file_size(filepath, ec) > 0) {
        auto infile_result = arrow::io::ReadableFile::Open(filepath);
        if (infile_result.ok()) {
            auto reader_result = parquet::arrow::OpenFile(*infile_result, arrow::default_memory_pool());
            if (reader_result.ok()) {
                auto existing_result = (*reader_result)->ReadTable();
                if (existing_result.ok()) {
                    auto concat_result = arrow::ConcatenateTables({*existing_result, new_table});
                    if (concat_result.ok()) {
                        table_to_write = *concat_result;
                    } else {
                        NEXUS_LOG_WARN("ParquetWriter: failed to concatenate existing table in ",
                                       filepath, ": ", concat_result.status().ToString());
                    }
                } else {
                    NEXUS_LOG_WARN("ParquetWriter: failed to read existing table in ",
                                   filepath, ": ", existing_result.status().ToString());
                }
            }
            (void)(*infile_result)->Close();
        }
    }

    const std::string tmp_path = filepath + ".tmp";
    auto outfile_result = arrow::io::FileOutputStream::Open(tmp_path);
    if (!outfile_result.ok()) {
        NEXUS_LOG_ERROR("ParquetWriter: failed to open ", tmp_path,
                        " for writing: ", outfile_result.status().ToString());
        return false;
    }

    auto outfile = *outfile_result;
    auto write_status = parquet::arrow::WriteTable(
        *table_to_write, arrow::default_memory_pool(), outfile, 4096);
    auto close_status = outfile->Close();

    if (!write_status.ok() || !close_status.ok()) {
        NEXUS_LOG_ERROR("ParquetWriter: failed to write Parquet table to ", filepath,
                        ": ", (!write_status.ok() ? write_status.ToString() : close_status.ToString()));
        std::filesystem::remove(tmp_path, ec);
        return false;
    }

    std::filesystem::rename(tmp_path, filepath, ec);
    if (ec) {
        NEXUS_LOG_ERROR("ParquetWriter: failed to rename ", tmp_path, " to ", filepath, ": ", ec.message());
        std::filesystem::remove(tmp_path, ec);
        return false;
    }
    return true;
}

} // namespace
#endif

ParquetWriter::ParquetWriter(ParquetWriterConfig config)
    : config_(std::move(config)) {
    std::error_code ec;
    std::filesystem::create_directories(config_.data_directory, ec);
    if (ec) {
        NEXUS_LOG_WARN("ParquetWriter: failed to create directory ", config_.data_directory, ": ", ec.message());
    }
}

ParquetWriter::~ParquetWriter() {
    if (config_.auto_flush_on_destruction) {
        close();
    }
}

std::string ParquetWriter::format_date(nexus::core::TimestampNs timestamp_ns) {
    if (timestamp_ns == 0) {
        timestamp_ns = nexus::core::TimeUtil::epoch_ns();
    }
    std::time_t sec = static_cast<std::time_t>(timestamp_ns / 1000000000ULL);
    std::tm tm_buf{};
#if defined(_WIN32)
    gmtime_s(&tm_buf, &sec);
#else
    gmtime_r(&sec, &tm_buf);
#endif
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d",
                  tm_buf.tm_year + 1900, tm_buf.tm_mon + 1, tm_buf.tm_mday);
    return std::string(buf);
}

void ParquetWriter::write_tick(const nexus::core::TickData& tick) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (closed_) return;

    tick_buffer_.push_back(tick);
    if (tick_buffer_.size() >= config_.batch_size) {
        flush_ticks_unlocked();
    }
}

void ParquetWriter::write_bar(const nexus::core::BarData& bar) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (closed_) return;

    bar_buffer_.push_back(bar);
    if (bar_buffer_.size() >= config_.batch_size) {
        flush_bars_unlocked();
    }
}

void ParquetWriter::write_event(const nexus::core::MarketEvent& event) {
    std::visit([this](auto&& ev) {
        using T = std::decay_t<decltype(ev)>;
        if constexpr (std::is_same_v<T, nexus::core::TickData>) {
            write_tick(ev);
        } else if constexpr (std::is_same_v<T, nexus::core::BarData>) {
            write_bar(ev);
        }
    }, event);
}

void ParquetWriter::flush() {
    std::lock_guard<std::mutex> lock(mutex_);
    flush_ticks_unlocked();
    flush_bars_unlocked();
}

void ParquetWriter::close() {
    std::lock_guard<std::mutex> lock(mutex_);
    if (closed_) return;
    flush_ticks_unlocked();
    flush_bars_unlocked();
    closed_ = true;
}

std::size_t ParquetWriter::pending_ticks() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    return tick_buffer_.size();
}

std::size_t ParquetWriter::pending_bars() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    return bar_buffer_.size();
}

std::size_t ParquetWriter::total_ticks_written() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    return total_ticks_written_;
}

std::size_t ParquetWriter::total_bars_written() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    return total_bars_written_;
}

void ParquetWriter::flush_ticks_unlocked() {
    if (tick_buffer_.empty()) return;

    // Partition ticks by (instrument_id, date_str)
    std::map<std::pair<nexus::core::InstrumentId, std::string>, std::vector<nexus::core::TickData>> grouped;
    for (const auto& tick : tick_buffer_) {
        const auto date_str = format_date(tick.exchange_ts != 0 ? tick.exchange_ts : tick.recv_ts);
        grouped[{tick.instrument_id, date_str}].push_back(tick);
    }

    for (const auto& [key, ticks] : grouped) {
        const auto& [inst_id, date_str] = key;
        const auto filename = "ticks_" + std::to_string(inst_id) + "_" + date_str + ".parquet";
        const auto filepath = (std::filesystem::path(config_.data_directory) / filename).string();

#if defined(NEXUS_HAS_PARQUET)
        arrow::UInt64Builder ts_builder;
        arrow::UInt64Builder exch_ts_builder;
        arrow::UInt64Builder recv_ts_builder;
        arrow::UInt32Builder inst_id_builder;
        arrow::DoubleBuilder ltp_builder;
        arrow::UInt32Builder vol_builder;
        arrow::DoubleBuilder bid_builder;
        arrow::DoubleBuilder ask_builder;
        arrow::UInt32Builder bid_qty_builder;
        arrow::UInt32Builder ask_qty_builder;

        for (const auto& t : ticks) {
            const auto ts = t.exchange_ts != 0 ? t.exchange_ts : t.recv_ts;
            (void)ts_builder.Append(ts);
            (void)exch_ts_builder.Append(t.exchange_ts);
            (void)recv_ts_builder.Append(t.recv_ts);
            (void)inst_id_builder.Append(t.instrument_id);
            (void)ltp_builder.Append(t.ltp.to_double());
            (void)vol_builder.Append(t.volume);
            (void)bid_builder.Append(t.bid.to_double());
            (void)ask_builder.Append(t.ask.to_double());
            (void)bid_qty_builder.Append(t.bid_qty);
            (void)ask_qty_builder.Append(t.ask_qty);
        }

        auto schema = arrow::schema({
            arrow::field("timestamp_ns", arrow::uint64()),
            arrow::field("exchange_ts", arrow::uint64()),
            arrow::field("recv_ts", arrow::uint64()),
            arrow::field("instrument_id", arrow::uint32()),
            arrow::field("ltp", arrow::float64()),
            arrow::field("volume", arrow::uint32()),
            arrow::field("bid", arrow::float64()),
            arrow::field("ask", arrow::float64()),
            arrow::field("bid_qty", arrow::uint32()),
            arrow::field("ask_qty", arrow::uint32()),
        });

        std::vector<std::shared_ptr<arrow::Array>> arrays;
        std::shared_ptr<arrow::Array> arr;
        (void)ts_builder.Finish(&arr); arrays.push_back(arr);
        (void)exch_ts_builder.Finish(&arr); arrays.push_back(arr);
        (void)recv_ts_builder.Finish(&arr); arrays.push_back(arr);
        (void)inst_id_builder.Finish(&arr); arrays.push_back(arr);
        (void)ltp_builder.Finish(&arr); arrays.push_back(arr);
        (void)vol_builder.Finish(&arr); arrays.push_back(arr);
        (void)bid_builder.Finish(&arr); arrays.push_back(arr);
        (void)ask_builder.Finish(&arr); arrays.push_back(arr);
        (void)bid_qty_builder.Finish(&arr); arrays.push_back(arr);
        (void)ask_qty_builder.Finish(&arr); arrays.push_back(arr);

        auto table = arrow::Table::Make(schema, arrays);
        const bool ok = write_parquet_table(filepath, table);
#else
        // Fallback file writer
        bool ok = false;
        std::ofstream out(filepath, std::ios::binary | std::ios::app);
        if (out.is_open()) {
            for (const auto& t : ticks) {
                out.write(reinterpret_cast<const char*>(&t), sizeof(t));
            }
            ok = static_cast<bool>(out);
        }
#endif
        if (ok) {
            total_ticks_written_ += ticks.size();
        }
    }

    tick_buffer_.clear();
}

void ParquetWriter::flush_bars_unlocked() {
    if (bar_buffer_.empty()) return;

    // Partition bars by (instrument_id, interval_seconds, date_str)
    struct BarKey {
        nexus::core::InstrumentId inst_id;
        std::uint32_t interval;
        std::string date_str;

        bool operator<(const BarKey& o) const {
            if (inst_id != o.inst_id) return inst_id < o.inst_id;
            if (interval != o.interval) return interval < o.interval;
            return date_str < o.date_str;
        }
    };

    std::map<BarKey, std::vector<nexus::core::BarData>> grouped;
    for (const auto& bar : bar_buffer_) {
        const auto date_str = format_date(bar.bar_open_ts);
        grouped[{bar.instrument_id, bar.interval_seconds, date_str}].push_back(bar);
    }

    for (const auto& [key, bars] : grouped) {
        const auto filename = "bars_" + std::to_string(key.inst_id) + "_" +
                              std::to_string(key.interval) + "s_" + key.date_str + ".parquet";
        const auto filepath = (std::filesystem::path(config_.data_directory) / filename).string();

#if defined(NEXUS_HAS_PARQUET)
        arrow::UInt64Builder ts_builder;
        arrow::UInt32Builder inst_id_builder;
        arrow::UInt32Builder interval_builder;
        arrow::DoubleBuilder open_builder;
        arrow::DoubleBuilder high_builder;
        arrow::DoubleBuilder low_builder;
        arrow::DoubleBuilder close_builder;
        arrow::UInt32Builder vol_builder;

        for (const auto& b : bars) {
            (void)ts_builder.Append(b.bar_open_ts);
            (void)inst_id_builder.Append(b.instrument_id);
            (void)interval_builder.Append(b.interval_seconds);
            (void)open_builder.Append(b.open.to_double());
            (void)high_builder.Append(b.high.to_double());
            (void)low_builder.Append(b.low.to_double());
            (void)close_builder.Append(b.close.to_double());
            (void)vol_builder.Append(b.volume);
        }

        auto schema = arrow::schema({
            arrow::field("timestamp_ns", arrow::uint64()),
            arrow::field("instrument_id", arrow::uint32()),
            arrow::field("interval_seconds", arrow::uint32()),
            arrow::field("open", arrow::float64()),
            arrow::field("high", arrow::float64()),
            arrow::field("low", arrow::float64()),
            arrow::field("close", arrow::float64()),
            arrow::field("volume", arrow::uint32()),
        });

        std::vector<std::shared_ptr<arrow::Array>> arrays;
        std::shared_ptr<arrow::Array> arr;
        (void)ts_builder.Finish(&arr); arrays.push_back(arr);
        (void)inst_id_builder.Finish(&arr); arrays.push_back(arr);
        (void)interval_builder.Finish(&arr); arrays.push_back(arr);
        (void)open_builder.Finish(&arr); arrays.push_back(arr);
        (void)high_builder.Finish(&arr); arrays.push_back(arr);
        (void)low_builder.Finish(&arr); arrays.push_back(arr);
        (void)close_builder.Finish(&arr); arrays.push_back(arr);
        (void)vol_builder.Finish(&arr); arrays.push_back(arr);

        auto table = arrow::Table::Make(schema, arrays);
        const bool ok = write_parquet_table(filepath, table);
#else
        bool ok = false;
        std::ofstream out(filepath, std::ios::binary | std::ios::app);
        if (out.is_open()) {
            for (const auto& b : bars) {
                out.write(reinterpret_cast<const char*>(&b), sizeof(b));
            }
            ok = static_cast<bool>(out);
        }
#endif
        if (ok) {
            total_bars_written_ += bars.size();
        }
    }

    bar_buffer_.clear();
}

} // namespace nexus::storage
