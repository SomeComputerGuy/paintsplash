#pragma once
#include <algorithm>
#include <cstdint>
#include <utility>
#include <vector>

namespace decomp {
constexpr uint32_t kBctrlKey = 1;
inline std::vector<std::pair<uint32_t, uint32_t>> call_lr_sites(const uint32_t* words, uint32_t lo, uint32_t n,
                                                                const uint32_t (*imports)[2] = nullptr, uint32_t nimports = 0) {
    uint32_t k = 0, hi = nimports;
    while (k < hi) {
        const uint32_t m = (k + hi) / 2;
        if (imports[m][0] < lo) k = m + 1;
        else hi = m;
    }
    std::vector<std::pair<uint32_t, uint32_t>> all;
    for (uint32_t i = 0; i < n; i++) {
        const uint32_t w = words[i], a = lo + 4 * i;
        if (w == 0x4E800421u) { all.push_back({kBctrlKey, a + 4}); continue; }
        while (k < nimports && imports[k][0] < a) k++;
        if ((w >> 26) != 18 || !(w & 1)) continue;
        uint32_t t;
        if (k < nimports && imports[k][0] == a) {
            t = imports[k][1];
        } else {
            int32_t li = int32_t(w & 0x03FFFFFCu);
            if (li & 0x02000000) li -= 0x04000000;
            t = (w & 2) ? uint32_t(li) : a + uint32_t(li);
        }
        all.push_back({t, a + 4});
    }
    std::stable_sort(all.begin(), all.end(), [](const auto& x, const auto& y) { return x.first < y.first; });
    std::vector<std::pair<uint32_t, uint32_t>> out;
    for (size_t i = 0; i < all.size();) {
        size_t j = i;
        while (j < all.size() && all[j].first == all[i].first) j++;
        if (j - i == 1) out.push_back(all[i]);
        i = j;
    }
    return out;
}

inline uint32_t call_lr_find(const uint32_t* keys, const uint32_t* rets, uint32_t n, uint32_t target, int kind, uint32_t lr) {
    if (kind != 1 && (target & 3)) return lr;
    const uint32_t key = kind == 1 ? kBctrlKey : target;
    uint32_t lo = 0, hi = n;
    while (lo < hi) {
        const uint32_t m = (lo + hi) / 2;
        if (keys[m] < key) lo = m + 1;
        else hi = m;
    }
    return lo < n && keys[lo] == key ? rets[lo] : lr;
}


}
