#pragma once
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstring>

#include "../runtime.h"
#include "game_effects.h"
#include "shadow_blocks.h"

namespace gfx {

class LightLog {
    using Maps = game_effects::ShadowMaps;
    using Clock = std::chrono::steady_clock;
    static constexpr uint32_t kCameraBytes = 112, kSunAt = 176, kSunBytes = 128;
    static constexpr uint64_t kEvery = 300;

    struct Matrix {
        float m[16];
    };
    struct Side {
        Matrix light[2];
        uint32_t addr[2] = {};
        bool known[2] = {};
    };
    struct Picture {
        uint64_t number = ~0ull;
        Side casters, receivers;
        Clock::time_point at{};
        bool open = false;
    };

    Picture now, before;
    Maps maps;
    uint64_t since = 0, checked = 0, moving = 0, wrong = 0, lines = 0;
    uint32_t early = 0, earlyPictures = 0;

    static bool same(const Matrix& a, const Matrix& b) {
        for (int i = 0; i < 16; i++)
            if (!(std::abs(a.m[i] - b.m[i]) <= 2e-4f + 2e-6f * std::abs(a.m[i]))) return false;
        return true;
    }
    static bool same(const Side& a, const Side& b) {
        bool any = false;
        for (int k = 0; k < 2; k++) {
            if (!a.known[k] || !b.known[k]) continue;
            if (!same(a.light[k], b.light[k])) return false;
            any = true;
        }
        return any;
    }
    static Side receivers_at(uint32_t addr) {
        Side s;
        std::memcpy(s.light, (const uint8_t*)mem::ptr(addr) + kSunAt, kSunBytes);
        s.addr[0] = s.addr[1] = addr, s.known[0] = s.known[1] = true;
        return s;
    }
    int map_of(uint32_t target) const { return !target ? -1 : target == maps.nearMap ? 0 : target == maps.farMap ? 1 : -1; }
    static Matrix camera(const float* v) {
        Matrix r;
        for (int i = 0; i < 4; i++)
            for (int c = 0; c < 4; c++) {
                r.m[4 * i + c] = c == 3 ? v[4 * i + 3] : 0;
                for (int k = 0; k < 3; k++) r.m[4 * i + c] += v[4 * i + k] * v[16 + 4 * k + c];
            }
        return r;
    }

    void begin(uint64_t frame) {
        if (early && lines++ < 1000) LOG("[sun] picture %llu: GX2DrawDone had returned before %u draws were read", (unsigned long long)now.number, early);
        earlyPictures += early != 0, early = 0;
        before = now;
        now = Picture{};
        now.number = frame;
        if (frame < since || frame - since >= 2 * kEvery) since = frame, checked = moving = wrong = 0, earlyPictures = 0;
        if (frame - since < kEvery) return;
        LOG("[sun] %llu pictures: %llu with sun shadows, %llu of them with a moving light, %llu wrong; %u with an early GX2DrawDone", (unsigned long long)(frame - since), (unsigned long long)checked, (unsigned long long)moving, (unsigned long long)wrong, earlyPictures);
        since = frame, checked = moving = wrong = 0, earlyPictures = 0;
    }

    void check(uint32_t addr) {
        now.at = Clock::now();
        const bool next = before.number + 1 == now.number && (before.casters.known[0] || before.casters.known[1]);
        checked++;
        moving += next && !same(now.casters, before.casters);
        if (next && before.open && same(now.receivers, before.casters)) LOG("[sun] picture %llu: its casters had the light of picture %llu", (unsigned long long)before.number, (unsigned long long)now.number);
        if (same(now.casters, now.receivers)) return;
        wrong++;
        const bool old = next && same(now.receivers, before.casters), late = next && same(now.casters, before.receivers);
        now.open = !old && !late;
        if (lines++ >= 1000) return;
        const float ms = next ? std::chrono::duration<float, std::milli>(now.at - before.at).count() : 0;
        LOG("[sun] picture %llu wrong, %.1f ms after the one before: %s; receivers %08X (before %08X), casters %08X (before %08X)", (unsigned long long)now.number, ms,
            old ? "receivers have the old light" : late ? "casters have the old light" : "neither has the old light", addr, before.receivers.addr[0], now.casters.addr[0], before.casters.addr[0]);
    }

public:
    bool wants(uint64_t frame, uint32_t target) {
        if (now.number != frame) begin(frame);
        const int k = map_of(target);
        return k < 0 ? !now.receivers.known[0] : !now.casters.known[k];
    }
    void drawn_early() { early++; }
    void cast(uint32_t target, uint32_t addr) {
        const int k = map_of(target);
        if (k < 0 || !addr || addr > 0xFFFFFFFFu - kCameraBytes) return;
        float v[kCameraBytes / 4];
        std::memcpy(v, shadow_blocks::read(addr, sizeof v), sizeof v);
        now.casters.light[k] = camera(v);
        now.casters.addr[k] = addr, now.casters.known[k] = true;
    }
    void receive(uint32_t addr, const uint32_t* textures) {
        maps.learn(&textures[Maps::kNearUnit * 7], &textures[Maps::kFarUnit * 7]);
        if (!addr || addr > 0xFFFFFFFFu - kSunAt - kSunBytes) return;
        now.receivers = receivers_at(addr);
        if (now.casters.known[0] || now.casters.known[1]) check(addr);
    }
};

}
