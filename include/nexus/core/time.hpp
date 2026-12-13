#pragma once

#include <chrono>
#include <cstdint>
#include <string>
#include <array>
#include <ctime>
#include <iomanip>
#include <sstream>

#if defined(__x86_64__) || defined(_M_X64)
#include <x86intrin.h>
#endif

namespace nexus::core {

// Howard Hinnant civil calendar, public domain. Days are Unix days (1970-01-01 = 0).
inline std::int64_t days_from_civil(int year, unsigned month, unsigned day) noexcept {
    year -= month <= 2;
    const int era = (year >= 0 ? year : year - 399) / 400;
    const unsigned yoe = static_cast<unsigned>(year - era * 400);
    const unsigned doy = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return static_cast<std::int64_t>(era) * 146097LL + static_cast<std::int64_t>(doe) - 719468;
}

inline void civil_from_days(std::int64_t days, int& year, unsigned& month, unsigned& day) noexcept {
    days += 719468;
    const int era = static_cast<int>((days >= 0 ? days : days - 146096) / 146097);
    const unsigned doe = static_cast<unsigned>(days - static_cast<std::int64_t>(era) * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    year = static_cast<int>(yoe) + era * 400;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    day = doy - (153 * mp + 2) / 5 + 1;
    month = mp + (mp < 10 ? 3 : -9);
    year += (month <= 2);
}

class TimeUtil {
public:
    // High-resolution monotonic clock in nanoseconds
    [[nodiscard]] static inline std::uint64_t monotonic_ns() noexcept {
        return static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now().time_since_epoch()
            ).count()
        );
    }

    // High-resolution real-world wall clock (epoch nanoseconds)
    [[nodiscard]] static inline std::uint64_t epoch_ns() noexcept {
        return static_cast<std::uint64_t>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::system_clock::now().time_since_epoch()
            ).count()
        );
    }

    // High-resolution real-world wall clock (epoch microseconds)
    [[nodiscard]] static inline std::uint64_t epoch_us() noexcept {
        return epoch_ns() / 1000ULL;
    }

    // Low-overhead CPU cycle counter (RDTSC)
    [[nodiscard]] static inline std::uint64_t rdtsc() noexcept {
#if defined(__x86_64__) || defined(_M_X64)
        return __rdtsc();
#else
        return monotonic_ns();
#endif
    }

    // NSE cash session clock. Indian Standard Time is a fixed UTC+05:30 offset.
    struct IstTime {
        int year{1970};
        int month{1};
        int day{1};
        int hour{0};
        int minute{0};
        int second{0};

        [[nodiscard]] int minutes_of_day() const noexcept { return hour * 60 + minute; }
        [[nodiscard]] int ymd() const noexcept { return year * 10000 + month * 100 + day; }
    };

    [[nodiscard]] static IstTime to_ist(std::uint64_t epoch_ns_val) noexcept {
        const std::int64_t utc_sec = static_cast<std::int64_t>(epoch_ns_val / 1000000000ULL);
        const std::int64_t ist_sec = utc_sec + 19800LL;
        const std::int64_t days = ist_sec >= 0 ? ist_sec / 86400LL : (ist_sec - 86399LL) / 86400LL;
        std::int64_t sod = ist_sec - days * 86400LL;
        if (sod < 0) {
            sod += 86400LL;
        }

        int year = 1970;
        unsigned month = 1;
        unsigned day = 1;
        civil_from_days(days, year, month, day);

        IstTime out{};
        out.year = year;
        out.month = static_cast<int>(month);
        out.day = static_cast<int>(day);
        out.hour = static_cast<int>(sod / 3600LL);
        out.minute = static_cast<int>((sod % 3600LL) / 60LL);
        out.second = static_cast<int>(sod % 60LL);
        return out;
    }

    [[nodiscard]] static std::uint64_t epoch_ns_from_ist(int year, int month, int day,
                                                         int hour, int minute, int second) noexcept {
        const std::int64_t days = days_from_civil(year, static_cast<unsigned>(month), static_cast<unsigned>(day));
        const std::int64_t utc_sec = days * 86400LL + hour * 3600LL + minute * 60LL + second - 19800LL;
        if (utc_sec <= 0) {
            return 0;
        }
        return static_cast<std::uint64_t>(utc_sec) * 1000000000ULL;
    }

    // Format epoch nanoseconds into UTC ISO8601 string: YYYY-MM-DDTHH:MM:SS.mmmmmmZ
    static void format_timestamp(std::uint64_t epoch_ns_val, char* out_buf, std::size_t buf_len) noexcept {
        if (buf_len < 36) return;
        const auto epoch_s = static_cast<std::time_t>(epoch_ns_val / 1000000000ULL);
        const auto us_remainder = static_cast<std::uint32_t>((epoch_ns_val / 1000ULL) % 1000000ULL);

        std::tm tm_buf{};
#if defined(_WIN32)
        gmtime_s(&tm_buf, &epoch_s);
#else
        gmtime_r(&epoch_s, &tm_buf);
#endif
        std::snprintf(out_buf, buf_len, "%04d-%02d-%02dT%02d:%02d:%02d.%06uZ",
                      (tm_buf.tm_year + 1900) % 10000,
                      (tm_buf.tm_mon + 1) % 100,
                      tm_buf.tm_mday % 100,
                      tm_buf.tm_hour % 100,
                      tm_buf.tm_min % 100,
                      tm_buf.tm_sec % 100,
                      us_remainder);
    }
};

// RAII Latency Timer for benchmarking hot paths
template <typename Callback>
class ScopedTimer {
public:
    explicit ScopedTimer(Callback cb) : callback_(std::move(cb)), start_ns_(TimeUtil::monotonic_ns()) {}

    ~ScopedTimer() {
        const auto elapsed = TimeUtil::monotonic_ns() - start_ns_;
        callback_(elapsed);
    }

private:
    Callback callback_;
    std::uint64_t start_ns_;
};

} // namespace nexus::core
