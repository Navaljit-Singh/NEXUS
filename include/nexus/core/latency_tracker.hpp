#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <numeric>
#include <vector>

namespace nexus::core {

struct LatencyStats {
    std::size_t count{0};
    std::uint64_t min_ns{0};
    std::uint64_t p50_ns{0};
    std::uint64_t p95_ns{0};
    std::uint64_t p99_ns{0};
    std::uint64_t max_ns{0};
    double mean_ns{0.0};
};

/**
 * @brief Fixed-capacity ring-buffer latency recorder with zero heap allocations on record().
 */
template <std::size_t WindowSize = 65536>
class LatencyTracker {
public:
    void record(std::uint64_t latency_ns) noexcept {
        samples_[write_idx_ % WindowSize] = latency_ns;
        ++write_idx_;
        ++total_recorded_;
    }

    [[nodiscard]] std::size_t total_recorded() const noexcept {
        return total_recorded_;
    }

    [[nodiscard]] LatencyStats compute_stats() const {
        const std::size_t n = std::min(total_recorded_, WindowSize);
        if (n == 0) {
            return {};
        }

        std::vector<std::uint64_t> sorted;
        sorted.reserve(n);
        for (std::size_t i = 0; i < n; ++i) {
            sorted.push_back(samples_[i]);
        }
        std::sort(sorted.begin(), sorted.end());

        const auto pct = [&](double p) -> std::uint64_t {
            const std::size_t idx = static_cast<std::size_t>(
                p * static_cast<double>(n - 1));
            return sorted[idx];
        };

        const double sum = std::accumulate(sorted.begin(), sorted.end(), 0.0);

        LatencyStats stats{};
        stats.count   = n;
        stats.min_ns  = sorted.front();
        stats.p50_ns  = pct(0.50);
        stats.p95_ns  = pct(0.95);
        stats.p99_ns  = pct(0.99);
        stats.max_ns  = sorted.back();
        stats.mean_ns = sum / static_cast<double>(n);
        return stats;
    }

    void reset() noexcept {
        write_idx_      = 0;
        total_recorded_ = 0;
    }

private:
    std::array<std::uint64_t, WindowSize> samples_{};
    std::size_t write_idx_{0};
    std::size_t total_recorded_{0};
};

} // namespace nexus::core
