#pragma once
#include <algorithm>
#include <cstdint>

namespace gfx {

struct FgPacer {
    static constexpr int kMaxSlots = 8, kMaxAhead = 2, kTrimAfter = 120;
    static constexpr int64_t kDrop = -1;

    static int64_t grid_up(int64_t t, int64_t at, int64_t period) {
        const int64_t d = t - at;
        return at + (d >= 0 ? (d + period - 1) / period : -(-d / period)) * period;
    }
    static int64_t grid_near(int64_t t, int64_t at, int64_t period) { return grid_up(t - period / 2, at, period); }
    static int refreshes(int64_t interval, int64_t period) { return (int)std::max<int64_t>(1, (interval + period / 2) / period); }

    void reset() { next = last = 0; idle = 0; }

    void plan(int64_t earliest, int64_t interval, int64_t at, int64_t period, int slots, int real, const bool* have, int64_t* out) {
        const int span = refreshes(interval, period);
        const int64_t first = grid_up(earliest, at, period);
        int64_t base;
        const int64_t due = next ? grid_near(next, at, period) : 0;
        const int64_t ahead = next ? (due - first) / period : 0;
        if (!next || ahead > span + kMaxAhead) {
            base = first + period;
            idle = 0;
        } else if (ahead < 0) {
            base = first;
            idle = 0;
        } else {
            idle = ahead >= kMaxAhead ? idle + 1 : 0;
            const bool trim = ahead > kMaxAhead || idle >= kTrimAfter;
            base = trim ? due - period : due;
            if (trim) idle = 0;
        }
        const int64_t before = last ? grid_near(last, at, period) : 0;
        int64_t used = before;
        for (int k = 0; k < slots; k++) {
            out[k] = kDrop;
            if (!have[k]) continue;
            int64_t t = base + (int64_t)((2 * k * span + slots) / (2 * slots)) * period;
            if (used && t <= used) {
                if (k != real) continue;
                t = used + period;
            }
            out[k] = used = t;
        }
        last = used;
        next = base + (int64_t)span * period;
    }

    int64_t next = 0, last = 0;
    int idle = 0;
};

struct FgLatency {
    static constexpr int kKeep = 32;
    void add(int64_t ns) {
        v[n++ % kKeep] = std::clamp<int64_t>(ns, 0, 50'000'000);
    }
    int64_t worst() const {
        int64_t w = 0;
        for (int i = 0; i < std::min(n, kKeep); i++) w = std::max(w, v[i]);
        return n ? w : 16'000'000;
    }
    int64_t v[kKeep] = {};
    int n = 0;
};

struct FgInterval {
    static constexpr int kKeep = 9;
    void add(int64_t arrival) {
        if (last && arrival > last) v[n++ % kKeep] = arrival - last;
        last = arrival;
    }
    int64_t typical() const {
        const int m = std::min(n, kKeep);
        if (m < 3) return 33'366'667;
        int64_t s[kKeep];
        std::copy(v, v + m, s);
        std::nth_element(s, s + m / 2, s + m);
        const int64_t latest = v[(n - 1) % kKeep];
        return std::clamp<int64_t>(latest * 5 <= s[m / 2] * 3 ? latest : s[m / 2], 4'000'000, 200'000'000);
    }
    int64_t v[kKeep] = {}, last = 0;
    int n = 0;
};

}  // namespace gfx
