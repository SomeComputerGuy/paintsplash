#include <tuple>
#include <utility>

#include "game_functions.h"
#include "release.h"
#include "runtime.h"

namespace {
const release::Code kByEntry{0x02363F9C}, kByPass{0x023747E8}, kByDepth{0x023BD1E4}, kFarFirst{0x022FF7C8}, kByNumber{0x02374874};
const release::Data kList{0x1012B304};
constexpr uint32_t kEntries = 0x1018, kEntrySize = 120, kCompareSize = 16, kPass = 1, kKind = 4, kPriority = 8, kDepth = 24, kNumber = 28;
constexpr uint32_t kMost = 10240;

struct Draw {
    uint32_t order, depth, flip, no_depth, index;  // index: above its 16 bits what counts after the depth
};
struct Compares {
    uint32_t list = ld32(ld32(kList)), by_pass = kByPass, by_depth = kByDepth, far_first = kFarFirst, by_number = kByNumber;
};

bool after(const Draw& a, const Draw& b) {
    const uint32_t use = ~(a.no_depth | b.no_depth);
    const uint64_t x = (uint64_t)a.order << 32 | ((a.depth ^ a.flip) & use), y = (uint64_t)b.order << 32 | ((b.depth ^ a.flip) & use);
    return x > y || (x == y && a.index >= b.index);
}

bool read(Draw& d, uint32_t index, uint32_t entries, const Compares& c) {
    const uint32_t entry = entries + index * kEntrySize, group = ld8(entry), compare = ld32(c.list + group * kCompareSize);
    d = {group << 16, 0, 0, ~0u, index};
    if (!compare) return true;
    if (compare == c.by_number) {
        d.depth = ld32(entry + kNumber);
        d.no_depth = 0;
        d.index |= (ld8(entry + kPriority) ^ 0x80u) << 16;
        return true;
    }
    if (compare != c.by_pass && compare != c.by_depth && compare != c.far_first) return false;
    const uint32_t bits = ld32(entry + kDepth);
    d.depth = (bits >> 31 ? 0u - bits : bits ^ 0x80000000u);
    d.no_depth = (bits & 0x7FFFFFFF) > 0x7F800000 ? ~0u : 0;
    d.flip = compare == c.far_first ? ~0u : 0;
    if (compare != c.by_pass) return true;
    const uint32_t kind = ld32(entry + kKind);
    d.order |= (uint32_t)ld8(entry + kPass) << 8 | (ld8(entry + kPriority) ^ 0x80u);
    d.flip = kind == 0 || kind == 3 ? ~0u : 0;
    return true;
}

Draw* middle(Draw* a, Draw* b, Draw* c) {
    if (after(*a, *b)) return after(*b, *c) ? b : after(*a, *c) ? c : a;
    return !after(*b, *c) ? b : after(*a, *c) ? a : c;
}

void sort(Draw* first, Draw* end) {
    std::pair<Draw*, Draw*> later[32];
    int waiting = 0;
    for (;;) {
        const int count = (int)(end - first);
        Draw* const last = end - 1;
        Draw *low = first, *high = last, *pivot = last;
        if (count < 6) {
            for (; low < last; low++)
                for (Draw* d = low + 1; d < end; d++)
                    if (after(*low, *d)) std::swap(*low, *d);
        } else {
            Draw *a = first, *b = first + (count + 1) / 2;
            if (count >= 36) {
                const int step = count / 8;
                a = middle(first, first + step, first + 2 * step);
                b = middle(b - step, b, b + step);
                pivot = middle(last - 2 * step, last - step, last);
            }
            pivot = middle(a, b, pivot);
            while (low < high) {
                while (low < pivot && !after(*low, *pivot)) low++;
                while (pivot < high && !after(*pivot, *high)) high--;
                if (low == high) break;
                std::swap(*low, *high);
                if (low == pivot) {
                    pivot = high;
                } else if (high-- == pivot) {
                    pivot = low;
                    continue;
                }
                low++;
            }
            const bool left = pivot > first + 1, right = pivot < last;
            if (left && right) {
                if (last - (pivot + 1) < pivot - first) {
                    later[waiting++] = {first, pivot};
                    first = pivot + 1;
                } else {
                    later[waiting++] = {pivot + 1, end};
                    end = pivot;
                }
                continue;
            }
            if (left) end = pivot;
            if (right) first = pivot + 1;
            if (left || right) continue;
        }
        if (!waiting) return;
        std::tie(first, end) = later[--waiting];
    }
}
}

extern "C" uint32_t hook_0274A510(Cpu* c) {
    const uint32_t indices = c->r[3], count = c->r[4];
    if (c->preempt || c->r[5] != 2 || c->r[6] != kByEntry || count < 2 || count > kMost) return 0;
    const uint32_t entries = ld32(ld32(kList) + kEntries);
    const Compares compares;
    Draw draws[kMost];
    for (uint32_t i = 0; i < count; i++)
        if (!read(draws[i], ld16(indices + 2 * i), entries, compares)) return 0;
    sort(draws, draws + count);
    st32(c->r[1] + 4, c->lr);
    for (uint32_t i = 0; i < count; i++) st16(indices + 2 * i, (uint16_t)draws[i].index);
    return 1;
}
