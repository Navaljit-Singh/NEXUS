#pragma once

#include <thread>

#if defined(__linux__)
#include <pthread.h>
#include <sched.h>
#endif

namespace nexus::core {

class ThreadUtil {
public:
    /**
     * @brief Pin the calling thread to a specific CPU core when supported.
     * @return true if pinning succeeded, false if skipped or unsupported.
     */
    static bool pin_current_thread(int cpu_core) noexcept {
        if (cpu_core < 0) {
            return false;
        }
        const unsigned int hw_threads = std::thread::hardware_concurrency();
        if (hw_threads > 0 && static_cast<unsigned int>(cpu_core) >= hw_threads) {
            return false;
        }
#if defined(__linux__)
        cpu_set_t cpuset;
        CPU_ZERO(&cpuset);
        CPU_SET(cpu_core, &cpuset);
        return ::pthread_setaffinity_np(::pthread_self(), sizeof(cpu_set_t), &cpuset) == 0;
#else
        return false;
#endif
    }
};

} // namespace nexus::core
