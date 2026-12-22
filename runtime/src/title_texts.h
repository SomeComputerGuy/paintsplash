#pragma once
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace title_texts {
constexpr const char* kNames[3] = {"logo", "press", "copyright"};
constexpr uint32_t kAlpha[3] = {0x50, 0x50, 0x10};

struct Alpha {
    float now = 0, low = 0, high = 0;
    uint32_t numbers = 0, nan = 0;
    void add(float v) {
        now = v;
        if (v != v) {
            nan++;
            return;
        }
        low = numbers ? std::min(low, v) : v;
        high = numbers ? std::max(high, v) : v;
        numbers++;
    }
    std::string text() const {
        if (!numbers && !nan) return "not found";
        char b[160];
        if (numbers) snprintf(b, sizeof b, "%.3f (%.3f to %.3f)", now, low, high);
        else snprintf(b, sizeof b, "never a number");
        return nan ? std::string(b) + " NaN " + std::to_string(nan) + " times" : b;
    }
    std::string kind(bool steady) const {
        char b[48];
        snprintf(b, sizeof b, "%d%d%.1f%d ", numbers > 0, nan > 0, high, steady && now > 0.05f);
        return b;
    }
};

struct Drawn {
    uint32_t block[2] = {}, draws = 0, address = 0, width = 0, height = 0, wantedWidth = 0, wantedHeight = 0, format = 0;
    bool gpu = false;
    Alpha alpha;
};

inline std::atomic<bool> g_watch{false};
inline Drawn g_drawn[3];
inline int g_which = -1;
inline float g_alpha = 0;
inline bool g_alpha_read = false;

inline bool watching() { return g_watch.load(std::memory_order_relaxed); }

inline void note_block(uint32_t address, uint32_t size, const uint8_t* copy) {
    for (int n = 0; n < 6; n++) {
        const int k = n / 2;
        const uint32_t block = g_drawn[k].block[n % 2], at = block + kAlpha[k] - address;
        if (!block || address > block || block - address >= size) continue;
        g_which = k;
        if (at + 4 <= size) memcpy(&g_alpha, copy + at, 4), g_alpha_read = true;
    }
}

inline void note_entry(uint32_t address, uint32_t offset, const uint8_t* copy) {
    for (int n = 0; n < 6; n++) {
        const int k = n / 2;
        const uint32_t block = g_drawn[k].block[n % 2], at = block + kAlpha[k] - address - offset;
        if (!block || block != address) continue;
        g_which = k;
        if (at < 16) memcpy(&g_alpha, copy + at, 4), g_alpha_read = true;
    }
}
}
