#include <algorithm>
#include <atomic>
#include <iterator>
#include <mutex>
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
    uint64_t place;
};

// The game's threads take things from the drawing list side by side and number their draws in the order they arrive, and
// with equal depth the lower number is drawn first. With threads that differs from picture to picture. So each draw
// also gets its place in the list, which is the number it has when one thread goes through the list alone.
const release::Code kNewDraw{0x02363824}, kDrawThing{0x0237B6B8};
const release::Data kThingCall{0x1003B814};
constexpr uint32_t kPoolUsed = 4, kPoolEntries = 12, kThings = 0x34, kNextThing = 4, kNumberBits = 20;
constexpr uint64_t kAfterThings = (1u << kNumberBits) - 1;

struct Pool {
    std::atomic<uint32_t> entries{0};
    uint32_t size = 0;
    uint64_t places[kMost];
};
Pool g_pools[8];
std::atomic<uint64_t> g_layer{0};
thread_local uint64_t t_thing = kAfterThings, t_draw = 0;

Pool* pool_with(uint32_t entry) {
    for (Pool& p : g_pools)
        if (const uint32_t first = p.entries.load(std::memory_order_acquire); first && entry - first < p.size * kEntrySize) return &p;
    return nullptr;
}

// the lists of a picture share one pool, each from where the one before ended
const uint64_t* places_of(uint32_t entries) {
    const Pool* const p = pool_with(entries);
    return p ? p->places + (entries - p->entries.load(std::memory_order_relaxed)) / kEntrySize : nullptr;
}

// The game makes its two pools again when it comes back to the foreground. One that overlaps a new one no longer exists.
uint64_t* places_for(uint32_t entries, uint32_t size) {
    static std::mutex mutex;
    const auto known = [&]() -> uint64_t* {
        Pool* const p = pool_with(entries);
        return p && p->entries.load(std::memory_order_relaxed) == entries && p->size == size ? p->places : nullptr;
    };
    if (uint64_t* const places = known()) return places;
    if (size > kMost) return nullptr;
    std::lock_guard<std::mutex> lock(mutex);
    if (uint64_t* const places = known()) return places;
    Pool* free = nullptr;
    for (Pool& p : g_pools) {
        const uint32_t first = p.entries.load(std::memory_order_relaxed);
        if (first && first < entries + size * kEntrySize && entries < first + p.size * kEntrySize) p.entries = 0;
        if (!p.entries && !free) free = &p;
    }
    static uint32_t next = 0;
    if (!free) free = &g_pools[next++ % std::size(g_pools)];
    free->entries = 0;
    free->size = size;
    free->entries.store(entries, std::memory_order_release);
    return free->places;
}

uint32_t count(uint32_t counter, int by) {
    uint32_t* const word = (uint32_t*)mem::ptr(counter);
    uint32_t old = __atomic_load_n(word, __ATOMIC_SEQ_CST);
    while (!__atomic_compare_exchange_n(word, &old, __builtin_bswap32(__builtin_bswap32(old) + by), false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {}
    return __builtin_bswap32(old);
}
struct Compares {
    uint32_t list = ld32(ld32(kList)), by_pass = kByPass, by_depth = kByDepth, far_first = kFarFirst, by_number = kByNumber;
};

bool after(const Draw& a, const Draw& b) {
    const uint32_t use = ~(a.no_depth | b.no_depth);
    const uint64_t x = (uint64_t)a.order << 32 | ((a.depth ^ a.flip) & use), y = (uint64_t)b.order << 32 | ((b.depth ^ a.flip) & use);
    if (x != y) return x > y;
    if (a.index >> 16 != b.index >> 16) return a.index > b.index;
    return a.place != b.place ? (int64_t)(a.place - b.place) > 0 : a.index >= b.index;  // right also when the number of layers starts again at 0
}

bool read(Draw& d, uint32_t index, uint32_t entries, const uint64_t* places, const Compares& c) {
    const uint32_t entry = entries + index * kEntrySize, group = ld8(entry), compare = ld32(c.list + group * kCompareSize);
    d = {group << 16, 0, 0, ~0u, index, places ? places[index] : 0};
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
    if (c->r[5] != 2 || c->r[6] != kByEntry || count < 2 || count > kMost) return 0;
    const uint32_t entries = ld32(ld32(kList) + kEntries);
    const Compares compares;
    const uint64_t* const places = places_of(entries);
    Draw draws[kMost];
    for (uint32_t i = 0; i < count; i++)
        if (!read(draws[i], ld16(indices + 2 * i), entries, places, compares)) return 0;
    sort(draws, draws + count);
    st32(c->r[1] + 4, c->lr);
    for (uint32_t i = 0; i < count; i++) st16(indices + 2 * i, (uint16_t)draws[i].index);
    return 1;
}

// a layer of the drawing list begins
extern "C" uint32_t hook_02379C08(Cpu*) {
    g_layer++;
    t_draw = 0;
    return 0;
}

// The part of a layer one thread does: as the game's, but each draw remembers which thing it belongs to.
extern "C" uint32_t hook_0237B3D8(Cpu* c) {
    const uint32_t things = c->r[3], counter = c->r[4], list = c->r[5];
    static thread_local const uint32_t call = mem::host_alloc(36, 32);
    const auto before = std::pair(t_thing, t_draw);
    uint32_t mine = count(counter, 1), n = 0;
    for (uint32_t thing = ld32(ld32(things + kThings)); thing; thing = ld32(thing + kNextThing), n++) {
        if (n != mine) continue;
        t_thing = std::min<uint64_t>(n, kAfterThings - 1);
        t_draw = 0;
        if (!guest_call(c, ld32(ld32(thing + 0x24) + 0x34), {thing, list})) {
            const uint32_t words[9] = {kThingCall, kDrawThing, thing, 0, 0, 0, 0, 0, call};
            for (int i = 0; i < 9; i++) st32(call + 4 * i, words[i]);
            guest_call(c, kNewDraw, {list, ld8(thing + 0x13), call, 0, 0, 0, ld32(thing + 0x20), ld32(thing + 0xC)});
        }
        mine = count(counter, 1);
    }
    std::tie(t_thing, t_draw) = before;
    return 1;
}

// a draw gets the next free entry
extern "C" uint32_t hook_0236420C(Cpu* c) {
    const uint32_t pool = c->r[3], index = count(pool + kPoolUsed, 1);
    if (index >= ld32(pool)) {
        count(pool + kPoolUsed, -1);
        c->r[3] = 0;
        return 1;
    }
    const uint32_t entries = ld32(pool + kPoolEntries);
    if (uint64_t* const places = places_for(entries, ld32(pool))) places[index] = (g_layer.load(std::memory_order_relaxed) << 2 * kNumberBits | t_thing << kNumberBits) + t_draw++;  // outside of things a worker counts on and on
    c->r[3] = entries + index * kEntrySize;
    st32(c->r[3] + kKind, 1);  // the game sets it only for things with a material: else it is what the entry's last user left
    return 1;
}
