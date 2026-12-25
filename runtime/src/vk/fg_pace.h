#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdlib>

namespace gfx {

struct FgPacer {
    static constexpr int kMaxSlots = 8, kWatched = 60, kSpared = 2;
    static constexpr int64_t kDrop = -1;

    static int64_t grid_up(int64_t t, int64_t at, int64_t period) {
        const int64_t d = t - at;
        return at + (d >= 0 ? (d + period - 1) / period : -(-d / period)) * period;
    }

    void finished(int64_t early, int64_t movedThen) {
        early += moved - movedThen;
        for (int64_t& l : least)
            if (early < l) std::swap(early, l);
        watched++;
        if (watched < kWatched && least[kSpared] >= 0) return;
        shift(-std::min(least[kSpared], refresh));
        if (watched < kWatched) return;
        std::fill(least, least + kSpared + 1, INT64_MAX);
        watched = 0;
    }

    void plan(int64_t earliest, int64_t ahead, int64_t at, int64_t period, int slots, int real, int64_t* out, float* time) {
        due += step;
        refresh = period;
        if (!shown || std::abs(due - earliest) > step + 2 * period) shift(earliest - due);
        const int64_t hold = near ? 0 : period / 5, before = shown;
        shown = std::max(grid_up(std::max(due, earliest) + hold, at, period), before ? grid_up(before + period / 2, at, period) : 0);
        near = shown - due < period / 2;
        step = ahead;
        const int64_t next = std::max(grid_up(due + step + (near ? 0 : period / 5), at, period), shown + period);
        const int past = before ? (int)((shown - before + period / 2) / period) : 0, coming = (int)((next - shown + period / 2) / period);
        for (int k = 0; k < slots; k++) {
            const int room = k < real ? past : coming, away = (2 * room * std::abs(k - real) + slots - 1) / (2 * slots);
            out[k] = shown + (k < real ? -away : away) * period;
            time[k] = room ? (float)(k < real ? -away : away) / (float)room : 0;
            if (k == real) continue;
            if (!away || away >= room || out[k] < last + period / 2) out[k] = kDrop;
            else last = out[k];
        }
        last = std::max(last, shown);
    }

    int64_t due = 0, step = 0, shown = 0, last = 0, moved = 0, refresh = 0, least[kSpared + 1] = {INT64_MAX, INT64_MAX, INT64_MAX};
    int watched = 0;
    bool near = false;

private:
    void shift(int64_t by) {
        due += by, moved += by;
        for (int64_t& l : least)
            if (l != INT64_MAX) l += by;
    }
};

struct FgLatency {
    static constexpr int kKeep = 9;
    void add(int64_t ns) { v[n++ % kKeep] = std::max<int64_t>(ns, 0); }
    int64_t typical() const {
        const int m = std::min(n, kKeep);
        if (!m) return 16'000'000;
        int64_t s[kKeep];
        std::copy(v, v + m, s);
        std::nth_element(s, s + m / 2, s + m);
        return s[m / 2];
    }
    int64_t v[kKeep] = {};
    int n = 0;
};

}  // namespace gfx
