// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <thread>
#if defined(__x86_64__) || defined(_M_X64)
#include <immintrin.h>
#endif

namespace threads {
class ShortWaits {
    std::array<uint8_t, 64> score;
    uint8_t& at(uint32_t key) { return score[(key * 0x9E3779B1u) >> 26]; }
public:
    static std::chrono::microseconds limit() {
        static const auto v = [] {
            const unsigned hc = std::thread::hardware_concurrency();
            return (hc > 0 && hc <= 4) ? std::chrono::microseconds(20) : std::chrono::microseconds(100);
        }();
        return v;
    }
    ShortWaits() { score.fill(2); }
    bool likely(uint32_t key) { return at(key) >= 2; }
    void note(uint32_t key, bool quick) {
        uint8_t& s = at(key);
        if (quick) s = s < 3 ? s + 1 : 3;
        else s = s ? s - 1 : 0;
    }
};

inline void relax() {
#if defined(__aarch64__) || defined(_M_ARM64)
    __asm__ volatile("isb");
#elif defined(__x86_64__) || defined(_M_X64)
    _mm_pause();
#endif
}

template <class Stop>
bool spin_until(const std::atomic<bool>& flag, std::chrono::steady_clock::time_point until, Stop stop) {
    for (;;) {
        for (int i = 0; i < 16; i++) {
            if (flag.load(std::memory_order_acquire)) return true;
            relax();
        }
        if (stop() || std::chrono::steady_clock::now() >= until) return flag.load(std::memory_order_acquire);
    }
}
}
