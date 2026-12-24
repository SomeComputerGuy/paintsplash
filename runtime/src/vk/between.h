#pragma once
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace gfx::between {

constexpr uint32_t kRow = 192, kFloats = kRow / 4, kMark = 12;

inline float number(const uint8_t* p) {
    uint32_t v;
    std::memcpy(&v, p, 4);
    return std::bit_cast<float>(__builtin_bswap32(v));
}

inline void put(uint8_t* p, float f) {
    const uint32_t v = __builtin_bswap32(std::bit_cast<uint32_t>(f));
    std::memcpy(p, &v, 4);
}

inline bool plain(float f) { return f == 0 || std::isnormal(f); }

struct Rows {
    uint32_t known = 0, moved = 0;
};

inline Rows mix_rows(const uint8_t* now, uint32_t size, const uint8_t* other, uint32_t otherSize, float time, uint8_t* out) {
    const uint32_t rows = size / kRow, others = otherSize / kRow;
    uint32_t at = 0;
    Rows found;
    std::memcpy(out, now, size);
    for (uint32_t r = 0; r < rows; r++) {
        const uint8_t *a = now + r * kRow, *b = nullptr;
        for (uint32_t k = 0; k < others && !b; k++) {
            const uint32_t n = (at + k) % others;
            if (!std::memcmp(a + kMark * 4, other + n * kRow + kMark * 4, 16)) b = other + n * kRow, at = n + 1;
        }
        if (!b) continue;
        found.known++;
        if (!std::memcmp(a, b, kRow)) continue;
        bool fine = true;
        for (uint32_t i = 0; i < kFloats && fine; i++) fine = plain(number(a + 4 * i)) && plain(number(b + 4 * i));
        if (!fine) continue;
        found.moved++;
        for (uint32_t i = 0; i < kFloats; i++) {
            const float from = number(a + 4 * i);
            float step = number(b + 4 * i) - from;
            if (i / 4 == 4) step -= std::round(step / 6.2831853f) * 6.2831853f;
            put(out + r * kRow + 4 * i, from + step * time);
        }
    }
    return found;
}

enum Change { SAME, EVEN, UNSURE };

inline bool steady(float a, float b) { return std::abs(a - b) <= 0.5f * std::max(std::abs(a), std::abs(b)) + 1e-4f; }

inline Change mix_block(const uint8_t* before, const uint8_t* now, const uint8_t* next, uint32_t size, float time, uint8_t* out) {
    Change c = SAME;
    std::memcpy(out, now, size);
    for (uint32_t at = 0; at + 4 <= size; at += 4) {
        float v[3];
        std::memcpy(&v[0], before + at, 4);
        std::memcpy(&v[1], now + at, 4);
        std::memcpy(&v[2], next + at, 4);
        const bool still = !std::memcmp(now + at, next + at, 4);
        if (still && !std::memcmp(now + at, before + at, 4)) continue;
        if (!plain(v[0]) || !plain(v[1]) || !plain(v[2])) return UNSURE;
        float was = v[1] - v[0], will = v[2] - v[1];
        if (!steady(was, will)) {
            was -= std::round(was);
            will -= std::round(will);
            if (!steady(was, will)) return UNSURE;
        }
        const float to = v[1] + (time < 0 ? was : will) * time;
        std::memcpy(out + at, &to, 4);
        c = EVEN;
    }
    return c;
}

inline bool mix_plain(const uint8_t* now, const uint8_t* other, uint32_t size, float time, uint8_t* out) {
    std::memcpy(out, now, size);
    bool any = false;
    for (uint32_t at = 0; at + 4 <= size; at += 4) {
        float a, b;
        std::memcpy(&a, now + at, 4);
        std::memcpy(&b, other + at, 4);
        if (!std::memcmp(now + at, other + at, 4) || !plain(a) || !plain(b)) continue;
        a += (b - a) * time;
        std::memcpy(out + at, &a, 4);
        any = true;
    }
    return any;
}

}
