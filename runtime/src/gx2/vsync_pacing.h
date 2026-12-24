#pragma once
#include <cstdint>

namespace vsync_pacing {

struct Clock {
    int64_t period;
    uint64_t perVsync;
    uint64_t index(int64_t t, int64_t shift) const { return t + shift <= 0 ? 0 : uint64_t(t + shift) * perVsync / uint64_t(period); }
    int64_t time(uint64_t tick, int64_t shift) const { return int64_t((tick * uint64_t(period) + perVsync - 1) / perVsync) - shift; }
};

inline uint64_t flip_executed(const Clock& c, int64_t& shift, uint64_t due, int64_t t, uint64_t granule) {
    const int64_t late = t - c.time(due, shift);
    if (late < c.period) return due;
    const uint64_t at = (c.index(t, shift) / granule + 1) * granule;
    shift += c.time(at, shift) - t;
    return at;
}

class CatchUp {
    bool active = false;
    int early = 0;
public:
    bool after_swap(bool overdue, int64_t waited, int64_t period) {
        if (!waited) {
            early = 0;
            return active |= overdue;
        }
        if (waited >= period || ++early >= 60) active = false;
        return active;
    }
};

}
