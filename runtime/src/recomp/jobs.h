#pragma once
#include <algorithm>
#include <vector>

namespace recomp {

struct PartMemory {
    long long needs, holds;
};

struct JobRules {
    bool tv = false, quarter = false;
    long long total = 0;

    long long needs(long long work) const { return (tv ? 96 * 1024 + work * 4 : 160 * 1024 + work * 8) << 10; }
#ifdef __ANDROID__
    static constexpr long long kMost = 1ll << 30;  // much of what Android counts as used can go at once
#else
    static constexpr long long kMost = 3ll << 30;
#endif
    long long reserve() const { return tv ? std::min(512ll << 20, total / 10) : std::min(kMost, total / 5); }
    long long stop_below() const { return tv ? reserve() * 2 / 3 : reserve(); }

    bool fits(long long available, const std::vector<PartMemory>& running, long long more) const {
        long long growth = 0, use = 0;
        for (const PartMemory& p : running) {
            growth += std::max(0ll, p.needs - p.holds);
            use += std::max(p.needs, p.holds);
        }
        if (quarter && use + more > total / 4) return false;
        return available - growth - reserve() >= more;
    }
};

inline unsigned choose_jobs(unsigned cores, bool tv = false) { return cores > 1 ? cores - !tv : 1; }

}
