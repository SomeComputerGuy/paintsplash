// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#if defined(__x86_64__) || defined(_M_X64)
#include <immintrin.h>
#endif

namespace threads {
class ShortWaits {
    std::array<uint8_t, 16> score;
    uint8_t& at(uint32_t place) { return score[place >> 2 & 15]; }
public:
    static constexpr std::chrono::microseconds kLimit{100};
    ShortWaits() { score.fill(2); }
    bool likely(uint32_t place) { return at(place) >= 2; }
    void note(uint32_t place, bool quick) {
        uint8_t& s = at(place);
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
