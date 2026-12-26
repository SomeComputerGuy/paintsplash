#include <tuple>
#include <utility>

#include "game_functions.h"
#include "release.h"
#include "runtime.h"

namespace {
const release::Code kByEntry{0x02363F9C}, kByPass{0x023747E8}, kByDepth{0x023BD1E4};
const release::Data kList{0x1012B304};
constexpr uint32_t kEntries = 0x1018, kEntrySize = 120, kCompareSize = 16, kPass = 1, kKind = 4, kPriority = 8, kDepth = 24;
constexpr uint32_t kMost = 10240;

struct Draw {
    uint32_t order, depth, flip, no_depth, index;
};

bool after(const Draw& a, const Draw& b) {
    const uint32_t use = ~(a.no_depth | b.no_depth);
    const uint64_t x = (uint64_t)a.order << 32 | ((a.depth ^ a.flip) & use), y = (uint64_t)b.order << 32 | ((b.depth ^ a.flip) & use);
    return x > y || (x == y && a.index >= b.index);
}

bool read(Draw& d, uint32_t index, uint32_t entries, uint32_t compares, uint32_t by_pass, uint32_t by_depth) {
    const uint32_t entry = entries + index * kEntrySize, group = ld8(entry), compare = ld32(compares + group * kCompareSize);
    d = {group << 16, 0, 0, ~0u, index};
    if (!compare) return true;
    if (compare != by_pass && compare != by_depth) return false;
    const uint32_t bits = ld32(entry + kDepth);
    d.depth = (bits >> 31 ? 0u - bits : bits ^ 0x80000000u);
    d.no_depth = (bits & 0x7FFFFFFF) > 0x7F800000 ? ~0u : 0;
    if (compare == by_depth) return true;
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
    const uint32_t list = ld32(kList), entries = ld32(list + kEntries), compares = ld32(list), by_pass = kByPass, by_depth = kByDepth;
    Draw draws[kMost];
    for (uint32_t i = 0; i < count; i++)
        if (!read(draws[i], ld16(indices + 2 * i), entries, compares, by_pass, by_depth)) return 0;
    sort(draws, draws + count);
    st32(c->r[1] + 4, c->lr);
    for (uint32_t i = 0; i < count; i++) st16(indices + 2 * i, (uint16_t)draws[i].index);
    return 1;
}
