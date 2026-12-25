#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <utility>

namespace gfx {

struct FgPacer {
    static constexpr int kMaxSlots = 8, kWatched = 60, kSpared = 2, kRoomy = 12, kLonger = 2, kLongest = 150, kMisses = 1, kApart = 4, kFar = 4;
    static constexpr int64_t kDrop = -1;

    static int64_t grid_up(int64_t t, int64_t at, int64_t period) {
        const int64_t d = t - at;
        return at + (d >= 0 ? (d + period - 1) / period : -(-d / period)) * period;
    }
    static int refreshes(int64_t span, int64_t period) { return (int)((span + period / 2) / period); }
    static int away(int room, int k, int slots) { return (2 * room * std::abs(k) + slots - 1) / (2 * slots); }

    int64_t made(int64_t ahead, int64_t period, int slots, int real) const {
        const int room = (int)(((real ? step : ahead) + period / 4) / period), first = away(room, real ? real : 1, slots);
        return first >= room ? ahead : (real ? -first : first) * period;
    }

    void finished(int64_t early, int64_t spare, int64_t movedThen) {
        early += moved - movedThen;
        roomy = early + spare >= refresh ? roomy + 1 : 0;
        if (const int enough = owed > refresh / 2 ? kRoomy : patience; roomy >= enough) {
            shift(-refresh);
            roomy = enough - kApart;
            tried = true;
            return watch();
        }
        if (early + spare < 0) {
            nearest = std::max(nearest, early);
            if (++missed > kMisses) {
                shift(-nearest);
                if (std::exchange(tried, false)) patience = std::min(kLonger * patience, kLongest), owed = 0;
                return watch();
            }
        }
        for (int64_t& l : least)
            if (early < l) std::swap(early, l);
        if (++watched < kWatched) return;
        if (least[kSpared] > 0) shift(-std::min(least[kSpared], refresh));
        watch();
    }

    bool crowded(int64_t earliest, int64_t at, int64_t period) const {
        const int64_t late = shown - wanted(due + step, earliest, at, period);
        return shown && late < kFar * period && (late > (usual < period * 49 / 50 ? -period : period) / 2 || behind >= patience);
    }
    void skip(int64_t ahead) { step += ahead, behind = 0; }

    void plan(int64_t earliest, int64_t ahead, int64_t at, int64_t period, int slots, int real, int64_t* out, float* time) {
        due += step;
        refresh = period;
        if (!shown) due = earliest;
        else if (std::abs(due - earliest) > step + 2 * period) shift(earliest - due), watch();
        const int64_t first = wanted(due, earliest, at, period);
        slack = wanted(due, due, at, period) - due;
        if (shown > first + kFar * period) shown = last = 0;
        const int64_t before = shown;
        shown = std::max(first, before ? grid_up(before + period / 2, at, period) : 0);
        near = shown - due < period / 2;
        behind = shown - first > period / 2 ? behind + 1 : 0;
        step = ahead;
        usual += ((usual ? step : 64 * step) - usual) / 64;
        const int64_t next = std::max(grid_up(due + step + hold(period), at, period), shown + period);
        const int past = before ? refreshes(shown - before, period) : 0, coming = refreshes(next - shown, period);
        for (int k = 0; k < slots; k++) {
            const int room = k < real ? past : coming, by = away(room, k - real, slots);
            out[k] = shown + (k < real ? -by : by) * period;
            time[k] = room ? (float)(k < real ? -by : by) / (float)room : 0;
            if (k == real) continue;
            if (!by || by >= room || out[k] < last + period / 2) out[k] = kDrop;
            else last = out[k];
        }
        last = std::max(last, shown);
    }

    int64_t due = 0, step = 0, usual = 0, shown = 0, last = 0, moved = 0, refresh = 0, slack = 0, least[kSpared + 1] = {INT64_MAX, INT64_MAX, INT64_MAX};
    int64_t nearest = INT64_MIN, owed = 0;
    int watched = 0, roomy = 0, behind = 0, missed = 0, patience = kRoomy;
    bool near = false, tried = false;

private:
    int64_t hold(int64_t period) const { return near ? 0 : period / 5; }
    int64_t wanted(int64_t moment, int64_t earliest, int64_t at, int64_t period) const {
        return std::max(grid_up(moment + hold(period), at, period), grid_up(earliest, at, period));
    }
    void watch() {
        std::fill(least, least + kSpared + 1, INT64_MAX);
        nearest = INT64_MIN;
        watched = missed = 0;
    }
    void shift(int64_t by) { due += by, moved += by, owed = std::max<int64_t>(owed + by, 0); }
};

template <int kLast>
struct FgTypical {
    static constexpr int kKeep = kLast;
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
using FgLatency = FgTypical<9>;

}  // namespace gfx
