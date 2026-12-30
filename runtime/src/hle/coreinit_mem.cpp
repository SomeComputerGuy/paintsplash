#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <iterator>
#include <mutex>
#include <unordered_map>

#include "../mem_writes.h"
#include "../platform.h"
#include "../runtime.h"

namespace {

constexpr uint32_t kExpMagic = 0x45585048, kFrmMagic = 0x46524D48, kUnitMagic = 0x554E5448, kBlockMagic = 0x424C4B48;
constexpr uint16_t kUsed = 0x5544, kFree = 0x4652;

struct ExpHint {
    static constexpr uint32_t kUnknown = 0, kNone = 1;
    uint32_t top[32]{};
    uint32_t bot[32]{};
    void reset() {
        for (int i = 0; i < 32; i++) top[i] = bot[i] = kUnknown;
    }
    void on_insert(uint32_t fb, uint32_t ds) {
        if (!ds) return;
        int hi = 31 - __builtin_clz(ds);
        for (int b = 0; b <= hi; b++) {
            if (top[b] == kNone || (top[b] != kUnknown && fb < top[b])) top[b] = fb;
            if (bot[b] == kNone || (bot[b] != kUnknown && fb > bot[b])) bot[b] = fb;
        }
    }
    void on_remove(uint32_t fb, uint32_t prev, uint32_t next) {
        uint32_t tn = next ? next : kNone;
        uint32_t bn = prev ? prev : kNone;
        for (int b = 0; b < 32; b++) {
            if (top[b] == fb) top[b] = tn;
            if (bot[b] == fb) bot[b] = bn;
        }
    }
};

constexpr uint32_t kHeapStripes = 64;
struct alignas(64) HeapStripe {
    std::recursive_mutex m;
    struct InlineHint {
        uint32_t heap = 0;
        ExpHint hint;
    };
    InlineHint inline_hints[4]{};
    std::unordered_map<uint32_t, ExpHint> overflow;

    ExpHint* find_or_create(uint32_t heap) {
        int empty = -1;
        for (int i = 0; i < 4; i++) {
            if (inline_hints[i].heap == heap) return &inline_hints[i].hint;
            if (empty < 0 && inline_hints[i].heap == 0) empty = i;
        }
        if (!overflow.empty()) {
            auto it = overflow.find(heap);
            if (it != overflow.end()) return &it->second;
        }
        if (empty >= 0) {
            inline_hints[empty].heap = heap;
            inline_hints[empty].hint.reset();
            return &inline_hints[empty].hint;
        }
        return &overflow[heap];
    }

    void erase(uint32_t heap) {
        for (int i = 0; i < 4; i++) {
            if (inline_hints[i].heap == heap) {
                inline_hints[i].heap = 0;
                inline_hints[i].hint.reset();
                return;
            }
        }
        overflow.erase(heap);
    }

    void clear_all() {
        for (int i = 0; i < 4; i++) {
            inline_hints[i].heap = 0;
            inline_hints[i].hint.reset();
        }
        overflow.clear();
    }
};
HeapStripe g_stripes[kHeapStripes];
thread_local int t_mem_lock_depth = 0;

inline uint32_t heap_stripe(uint32_t heap) { return (heap * 0x9E3779B1u) >> 26; }

struct MemLock {
    MemLock() {
        if (t_mem_lock_depth++ > 0) return;
        for (uint32_t i = 0; i < kHeapStripes; i++) {
            if (!g_stripes[i].m.try_lock()) {
                threads::block_begin();
                g_stripes[i].m.lock();
                threads::block_end();
            }
        }
    }
    ~MemLock() {
        if (--t_mem_lock_depth == 0) {
            for (int i = (int)kHeapStripes - 1; i >= 0; i--) g_stripes[i].m.unlock();
        }
    }
};

struct HeapLock {
    HeapStripe* stripe = nullptr;
    explicit HeapLock(uint32_t heap) {
        if (t_mem_lock_depth > 0) return;
        stripe = &g_stripes[heap_stripe(heap)];
        if (!stripe->m.try_lock()) {
            threads::block_begin();
            stripe->m.lock();
            threads::block_end();
        }
    }
    ~HeapLock() {
        if (stripe) stripe->m.unlock();
    }
};

ExpHint* exp_hint(uint32_t heap) {
    return g_stripes[heap_stripe(heap)].find_or_create(heap);
}
void exp_hint_reset(uint32_t heap) {
    g_stripes[heap_stripe(heap)].erase(heap);
}
uint32_t g_default_heap = 0, g_mem1_heap = 0, g_fg_heap = 0, g_alloc_func = 0, g_lists = 0;

bool clears(uint32_t heap) { return ld8(heap + 0x33) & 1; }

void list_init(uint32_t list) {
    st32(list, 0);
    st32(list + 4, 0);
    st16(list + 8, 0);
    st16(list + 0xA, 4);
}

void list_append(uint32_t list, uint32_t obj) {
    uint32_t tail = ld32(list + 4);
    st32(obj + 4, tail);
    st32(obj + 8, 0);
    st32(tail ? tail + 8 : list, obj);
    st32(list + 4, obj);
    st16(list + 8, ld16(list + 8) + 1);
}

void list_remove(uint32_t list, uint32_t obj) {
    uint32_t prev = ld32(obj + 4), next = ld32(obj + 8);
    st32(prev ? prev + 8 : list, next);
    st32(next ? next + 4 : list + 4, prev);
    st32(obj + 4, 0);
    st32(obj + 8, 0);
    st16(list + 8, ld16(list + 8) - 1);
}

uint32_t find_contain(uint32_t list, uint32_t addr) {
    for (uint32_t h = ld32(list); h; h = ld32(h + 8)) {
        if (ld32(h + 0x18) <= addr && addr < ld32(h + 0x1C)) {
            uint32_t child = find_contain(h + 0xC, addr);
            return child ? child : h;
        }
    }
    return 0;
}

uint32_t list_for(uint32_t heap) {
    uint32_t list = g_lists + (heap - mem::kMem1 < mem::kMem1Size ? 0 : heap - mem::kFgBucket < mem::kFgBucketSize ? 0xC : 0x18);
    uint32_t parent = find_contain(list, heap);
    return parent ? parent + 0xC : list;
}

void heap_init(uint32_t heap, uint32_t magic, uint32_t start, uint32_t end, uint32_t flags) {
    st32(heap, magic);
    st32(heap + 0x30, 0);
    st8(heap + 0x33, (uint8_t)flags);
    st32(heap + 0x18, start);
    st32(heap + 0x1C, end);
    list_init(heap + 0xC);
    st32(heap + 0x20, 0);
    st32(heap + 0x24, heap + 0x20);
    st32(heap + 0x28, 0);
    st32(heap + 0x2C, 1);
    list_append(list_for(heap), heap);
}

void heap_destroy(uint32_t heap) {
    list_remove(list_for(heap), heap);
    exp_hint_reset(heap);
    st32(heap, 0);
}

uint32_t mb_end(uint32_t b) { return b + 0x14 + ld32(b + 4); }

uint32_t mb_init(uint32_t start, uint32_t end, uint16_t type) {
    st32(start, 0);
    st32(start + 4, end - start - 0x14);
    st32(start + 8, 0);
    st32(start + 0xC, 0);
    st16(start + 0x10, type);
    return start;
}

uint32_t chain_remove(uint32_t chain, uint32_t b) {
    uint32_t prev = ld32(b + 8), next = ld32(b + 0xC);
    st32(prev ? prev + 0xC : chain, next);
    st32(next ? next + 8 : chain + 4, prev);
    return prev;
}

uint32_t chain_insert(uint32_t chain, uint32_t b, uint32_t prev) {
    uint32_t next = prev ? ld32(prev + 0xC) : ld32(chain);
    st32(b + 8, prev);
    st32(prev ? prev + 0xC : chain, b);
    st32(b + 0xC, next);
    st32(next ? next + 8 : chain + 4, b);
    return b;
}

uint32_t region_start(uint32_t b) { return b - ((ld32(b) >> 8) & 0x7FFFFF); }

constexpr uint32_t kUnit = 0x10000, kFreedSwaps = 120, kGiveBackSwaps = 8, kGiveBackUnits = 128;
std::atomic<uint32_t> g_swaps{1}, g_freed_at[(mem::kMem2End - mem::kMem2Start) / kUnit];
std::atomic<bool> g_heap_lost{false};

#if defined(_WIN32) || defined(__APPLE__)
constexpr bool kGivesBack = false;
#else
constexpr bool kGivesBack = true;
#endif

static bool low_memory_enabled() {
    if constexpr (!kGivesBack) return false;
    static const bool on = [] {
        const char* e = getenv("PAINTSPLASH_LOW_MEMORY");
        return e && atoi(e) != 0;
    }();
    return on;
}

static bool periodic_give_back() {
    static const bool on = [] {
        const char* s = getenv("PAINTSPLASH_SAFE_MODE");
        return low_memory_enabled() && (!s || atoi(s) == 0);
    }();
    return on;
}

void note_freed(uint32_t heap, uint32_t start, uint32_t end) {
    if (!low_memory_enabled() || start < mem::kMem2Start || end > mem::kMem2End || start >= end) return;
    const uint32_t sw = g_swaps.load(std::memory_order_relaxed);
    for (uint32_t u = (start - mem::kMem2Start) / kUnit; u <= (end - 1 - mem::kMem2Start) / kUnit; u++)
        g_freed_at[u].store(sw, std::memory_order_relaxed);
    if (end - start < 0x54) return;
    for (uint32_t h = ld32(heap + 0xC); h && !g_heap_lost.load(std::memory_order_relaxed); h = ld32(h + 8))
        if (h >= start && h < end) {
            g_heap_lost.store(true, std::memory_order_relaxed);
            LOG("[mem] heap %08X was freed without being destroyed: freed memory is kept", h);
        }
}

void give_back_free(uint32_t heap, uint32_t& left, uint32_t age) {
    for (uint32_t h = ld32(heap + 0xC); h && left; h = ld32(h + 8)) give_back_free(h, left, age);
    if (ld32(heap) != kExpMagic) return;
    const uint32_t sw = g_swaps.load(std::memory_order_relaxed);
    for (uint32_t f = ld32(heap + 0x40); f && left; f = ld32(f + 0xC)) {
        const uint32_t start = f + 0x14, end = mb_end(f);
        if (start < mem::kMem2Start || end > mem::kMem2End || end - start < kUnit) continue;
        uint32_t u = (start - mem::kMem2Start + kUnit - 1) / kUnit;
        const uint32_t last = (end - mem::kMem2Start) / kUnit;
        while (u < last && left) {
            uint32_t n = 0;
            for (; u + n < last && n < left; n++) {
                uint32_t at = g_freed_at[u + n].load(std::memory_order_relaxed);
                if (!at || sw - at < age) break;
                g_freed_at[u + n].store(0, std::memory_order_relaxed);
            }
            if (n) platform::give_back(mem::ptr(mem::kMem2Start + u * kUnit), (size_t)n * kUnit);
            left -= n;
            u += n + 1;
        }
    }
}

uint32_t free_remove(uint32_t heap, ExpHint* hint, uint32_t b) {
    uint32_t prev = ld32(b + 8), next = ld32(b + 0xC);
    if (hint) hint->on_remove(b, prev, next);
    return chain_remove(heap + 0x40, b);
}

uint32_t free_insert(uint32_t heap, ExpHint* hint, uint32_t b, uint32_t prev) {
    chain_insert(heap + 0x40, b, prev);
    if (hint) hint->on_insert(b, ld32(b + 4));
    return b;
}

bool recycle(uint32_t heap, uint32_t start, uint32_t end) {
    uint32_t chain = heap + 0x40, prev = 0, f = ld32(chain);
    ExpHint* hint = exp_hint(heap);
    while (f && f < start) {
        prev = f;
        f = ld32(f + 0xC);
    }
    if (f == end && f) {
        end = mb_end(f);
        free_remove(heap, hint, f);
    }
    if (prev && mb_end(prev) == start) {
        start = prev;
        prev = free_remove(heap, hint, prev);
    }
    if (end - start < 0x14) return false;
    free_insert(heap, hint, mb_init(start, end, kFree), prev);
    return true;
}

uint32_t exp_take(uint32_t heap, uint32_t fb, uint32_t mem, uint32_t size, bool tail) {
    uint32_t fs = region_start(fb), fe = mem - 0x14, ns = mem + size, ne = mb_end(fb);
    bool margin = ld16(heap + 0x52) & 2;
    ExpHint* hint = exp_hint(heap);
    uint32_t prev = free_remove(heap, hint, fb);
    if (fe - fs >= 0x18 && (tail || margin)) prev = free_insert(heap, hint, mb_init(fs, fe, kFree), prev);
    else fe = fs;
    if (ne - ns >= 0x18 && (!tail || margin)) free_insert(heap, hint, mb_init(ns, ne, kFree), prev);
    else ns = ne;
    if (clears(heap)) memset(mem::ptr(fe), 0, ns - fe);
    uint32_t b = mb_init(mem - 0x14, ns, kUsed);
    st32(b, (tail ? 0x80000000u : 0) | ((b - fe) & 0x7FFFFF) << 8 | (ld16(heap + 0x50) & 0xFF));
    chain_insert(heap + 0x48, b, ld32(heap + 0x4C));
    return mem;
}

uint32_t exp_alloc_locked(uint32_t heap, uint32_t size, int32_t align) {
    if (!align || size > 0xFFFFFFECu) return 0;
    size = ((size ? size : 1) + 3) & ~3u;
    bool first = !(ld16(heap + 0x52) & 1);
    uint32_t found = 0, mem = 0, best = 0xFFFFFFFF, a = (uint32_t)(align < 0 ? -align : align);
    ExpHint* hint = exp_hint(heap);
    const int bucket = 31 - __builtin_clz(size);
    const uint32_t thresh = 1u << bucket;
    if (align < 0) {
        if (hint->bot[bucket] == ExpHint::kNone) return 0;
        uint32_t f = hint->bot[bucket] == ExpHint::kUnknown ? ld32(heap + 0x44) : hint->bot[bucket];
        if (f && ld16(f + 0x10) != kFree) { hint->reset(); f = ld32(heap + 0x44); }
        uint32_t first_ge = 0;
        for (; f; f = ld32(f + 8)) {
            uint32_t ds = ld32(f + 4);
            if (!first_ge && ds >= thresh) first_ge = f;
            uint32_t m = f + 0x14, p = (m + ds - size) & ~(a - 1);
            if (p < m || best <= ds) continue;
            found = f, mem = p, best = ds;
            if (first || ds == size) break;
        }
        hint->bot[bucket] = first_ge ? first_ge : ExpHint::kNone;
    } else {
        if (hint->top[bucket] == ExpHint::kNone) return 0;
        uint32_t f = hint->top[bucket] == ExpHint::kUnknown ? ld32(heap + 0x40) : hint->top[bucket];
        if (f && ld16(f + 0x10) != kFree) { hint->reset(); f = ld32(heap + 0x40); }
        uint32_t first_ge = 0;
        for (; f; f = ld32(f + 0xC)) {
            uint32_t ds = ld32(f + 4);
            if (!first_ge && ds >= thresh) first_ge = f;
            uint32_t m = f + 0x14, p = (m + a - 1) & ~(a - 1);
            if (ds < p - m + size || best <= ds) continue;
            found = f, mem = p, best = ds;
            if (first || ds == size) break;
        }
        hint->top[bucket] = first_ge ? first_ge : ExpHint::kNone;
    }
    return found ? exp_take(heap, found, mem, size, align < 0) : 0;
}

void exp_free_locked(uint32_t heap, uint32_t p) {
    uint32_t b = p - 0x14, start = region_start(b), end = mb_end(b);
    chain_remove(heap + 0x48, b);
    note_freed(heap, start, end);
    recycle(heap, start, end);
}

uint32_t exp_resize(uint32_t heap, uint32_t p, uint32_t size) {
    uint32_t b = p - 0x14, ds = ld32(b + 4);
    size = (size + 3) & ~3u;
    if (size == ds) return ds;
    if (size < ds) {
        st32(b + 4, size);
        note_freed(heap, p + size, p + ds);
        if (!recycle(heap, p + size, p + ds)) st32(b + 4, ds);
        return ld32(b + 4);
    }
    ExpHint* hint = exp_hint(heap);
    for (uint32_t f = ld32(heap + 0x40); f; f = ld32(f + 0xC)) {
        if (f != p + ds) continue;
        if (size > ds + ld32(f + 4) + 0x14) return 0;
        uint32_t rs = region_start(f), re = mb_end(f), ns = p + size;
        uint32_t prev = free_remove(heap, hint, f);
        if (re - ns < 0x14) ns = re;
        st32(b + 4, ns - p);
        if (re - ns >= 0x14) free_insert(heap, hint, mb_init(ns, re, kFree), prev);
        if (clears(heap)) memset(mem::ptr(rs), 0, ns - rs);
        return ns - p;
    }
    return 0;
}

uint32_t exp_create(uint32_t start, uint32_t size, uint32_t flags) {
    uint32_t s = (start + 3) & ~3u, e = (start + size) & ~3u;
    if (!start || s > e || e - s < 0x6C) return 0;
    exp_hint_reset(s);
    heap_init(s, kExpMagic, s + 0x54, e, flags);
    uint32_t b = mb_init(s + 0x54, e, kFree);
    st32(s + 0x40, b);
    st32(s + 0x44, b);
    st32(s + 0x48, 0);
    st32(s + 0x4C, 0);
    st32(s + 0x50, 0);
    return s;
}

uint32_t frm_create(uint32_t start, uint32_t size, uint32_t flags) {
    uint32_t s = (start + 3) & ~3u, e = (start + size) & ~3u;
    if (s > e || e - s < 0x4C) return 0;
    heap_init(s, kFrmMagic, s + 0x4C, e, flags);
    st32(s + 0x40, s + 0x4C);
    st32(s + 0x44, e);
    st32(s + 0x48, 0);
    return s;
}

uint32_t exp_alloc(uint32_t heap, uint32_t size, int32_t align) {
    HeapLock lk(heap);
    return exp_alloc_locked(heap, size, align);
}

void exp_free(uint32_t heap, uint32_t p) {
    if (!p) return;
    HeapLock lk(heap);
    exp_free_locked(heap, p);
}

void allocator_exp_alloc(Cpu* c) { ret(c, exp_alloc(ld32(arg(c, 0) + 4), arg(c, 1), (int32_t)ld32(arg(c, 0) + 8))); }
void allocator_exp_free(Cpu* c) { exp_free(ld32(arg(c, 0) + 4), arg(c, 1)); }

uint32_t blk_take_track(uint32_t heap) {
    uint32_t t = ld32(heap + 0x6C);
    st32(heap + 0x70, ld32(heap + 0x70) - 1);
    st32(heap + 0x6C, ld32(t + 0x10));
    return t;
}

void blk_release_track(uint32_t heap, uint32_t t) {
    st32(t + 0xC, 0);
    st32(t + 0x10, ld32(heap + 0x6C));
    st32(heap + 0x6C, t);
    st32(heap + 0x70, ld32(heap + 0x70) + 1);
}

int32_t blk_add_tracking(uint32_t heap, uint32_t mem, uint32_t size) {
    if (!heap || !mem || size < 0x24) return -4;
    if (ld32(heap) != kBlockMagic) return 0;
    uint32_t n = (size - 0x10) / 0x14, arr = mem + 0x10;
    st32(mem, 0);
    st32(mem + 4, 0);
    st32(mem + 8, arr);
    st32(mem + 0xC, n);
    for (uint32_t i = 0; i < n; i++) {
        st32(arr + i * 0x14 + 0xC, 0);
        if (i + 1 < n) st32(arr + i * 0x14 + 0x10, arr + (i + 1) * 0x14);
    }
    st32(arr + (n - 1) * 0x14 + 0x10, ld32(heap + 0x6C));
    st32(heap + 0x6C, arr);
    st32(heap + 0x70, ld32(heap + 0x70) + n);
    return 0;
}

bool blk_alloc_at(uint32_t heap, uint32_t t, uint32_t a, uint32_t size) {
    uint32_t last = a + size - 1, end = ld32(t + 4), pre = 0, suf = 0;
    if (last < a || last > end) return false;
    if (ld32(t) != a) {
        if (!ld32(heap + 0x6C)) return false;
        pre = blk_take_track(heap);
    }
    if (end != last) {
        if (!ld32(heap + 0x6C)) {
            if (pre) {
                st32(pre + 0x10, 0);
                st32(heap + 0x6C, pre);
                st32(heap + 0x70, ld32(heap + 0x70) + 1);
            }
            return false;
        }
        suf = blk_take_track(heap);
    }
    if (pre) {
        uint32_t prev = ld32(t + 0xC);
        st32(pre, ld32(t));
        st32(pre + 4, a - 1);
        st32(pre + 8, 1);
        st32(pre + 0xC, prev);
        st32(pre + 0x10, t);
        st32(prev ? prev + 0x10 : heap + 0x64, pre);
        st32(t, a);
        st32(t + 0xC, pre);
    }
    if (suf) {
        uint32_t next = ld32(t + 0x10);
        st32(suf, a + size);
        st32(suf + 4, end);
        st32(suf + 8, 1);
        st32(suf + 0xC, t);
        st32(suf + 0x10, next);
        st32(next ? next + 0xC : heap + 0x68, suf);
        st32(t + 0x10, suf);
        st32(t + 4, last);
    }
    if (clears(heap)) memset(mem::ptr(ld32(t)), 0, ld32(t + 4) - ld32(t) + 1);
    st32(t + 8, 0);
    return true;
}

uint32_t blk_alloc(uint32_t heap, uint32_t size, int32_t align) {
    if (!heap || !size) return 0;
    if (!align) align = 4;
    if (ld32(heap) != kBlockMagic || !ld32(heap + 0x6C)) return 0;
    bool tail = align < 0;
    uint32_t a = (uint32_t)(tail ? -align : align);
    for (uint32_t t = ld32(heap + (tail ? 0x68 : 0x64)); t; t = ld32(t + (tail ? 0xC : 0x10))) {
        if (!ld32(t + 8)) continue;
        uint32_t start = ld32(t), end = ld32(t + 4), p;
        if (tail) {
            p = end + 1 - size;
            p = p <= end ? p / a * a : (start - 1) / a * a;
        } else {
            p = (start + a - 1) / a * a;
        }
        if (p < start || p > end || p + size - 1 < p || p + size - 1 > end) continue;
        return blk_alloc_at(heap, t, p, size) ? p : 0;
    }
    return 0;
}

uint32_t blk_find(uint32_t heap, uint32_t p) {
    uint32_t s = ld32(heap + 0x18), e = ld32(heap + 0x1C);
    if (p < s || p > e) return 0;
    if (e - p < p - s) {
        for (uint32_t t = ld32(heap + 0x68); t; t = ld32(t + 0xC))
            if (p >= ld32(t)) return t;
        return 0;
    }
    for (uint32_t t = ld32(heap + 0x64); t; t = ld32(t + 0x10))
        if (p <= ld32(t + 4)) return t;
    return 0;
}

void blk_free(uint32_t heap, uint32_t p) {
    if (!heap || !p || ld32(heap) != kBlockMagic) return;
    uint32_t t = blk_find(heap, p);
    if (!t || ld32(t + 8) || ld32(t) != p) return;
    uint32_t prev = ld32(t + 0xC);
    if (prev && ld32(prev + 8)) {
        uint32_t next = ld32(t + 0x10);
        st32(prev + 4, ld32(t + 4));
        st32(prev + 0x10, next);
        st32(next ? next + 0xC : heap + 0x68, prev);
        blk_release_track(heap, t);
        t = prev;
    }
    st32(t + 8, 1);
    uint32_t next = ld32(t + 0x10);
    if (next && ld32(next + 8)) {
        uint32_t after = ld32(next + 0x10);
        st32(t + 4, ld32(next + 4));
        st32(t + 0x10, after);
        st32(after ? after + 0xC : heap + 0x68, t);
        blk_release_track(heap, next);
    }
}

uint32_t blk_allocatable(uint32_t heap, int32_t align) {
    if (!heap || ld32(heap) != kBlockMagic) return 0;
    uint32_t a = align < 0 ? (uint32_t)-align : align ? (uint32_t)align : 4, best = 0;
    for (uint32_t t = ld32(heap + 0x64); t; t = ld32(t + 0x10)) {
        if (!ld32(t + 8)) continue;
        uint32_t p = (ld32(t) + a - 1) / a * a, end = ld32(t + 4);
        if (p <= end && end - p + 1 > best) best = end - p + 1;
    }
    return best;
}

uint32_t blk_init(uint32_t heap, uint32_t start, uint32_t end, uint32_t track, uint32_t tsize, uint32_t flags) {
    if (!heap || !start || !end || start >= end) return 0;
    if (!tsize) track = 0;
    else if (!track) tsize = 0;
    heap_init(heap, kBlockMagic, start, end, flags);
    st32(heap + 0x40, 0);
    st32(heap + 0x44, 0);
    st32(heap + 0x48, heap + 0x50);
    st32(heap + 0x4C, 1);
    st32(heap + 0x50, start);
    st32(heap + 0x54, end - 1);
    st32(heap + 0x58, 1);
    st32(heap + 0x5C, 0);
    st32(heap + 0x60, 0);
    st32(heap + 0x64, heap + 0x50);
    st32(heap + 0x68, heap + 0x50);
    st32(heap + 0x6C, 0);
    st32(heap + 0x70, 0);
    if (tsize && blk_add_tracking(heap, track, tsize)) {
        heap_destroy(heap);
        return 0;
    }
    return heap;
}

uint32_t unit_create(uint32_t mem, uint32_t size, uint32_t bsize, uint32_t align, uint32_t flags) {
    uint32_t s = (mem + 3) & ~3u, e = (mem + size) & ~3u, am = align - 1;
    if (s > e) return 0;
    uint32_t first = (s + 0x48 + am) & ~am;
    if (first > e) return 0;
    bsize = (bsize + am) & ~am;
    uint32_t n = (e - first) / bsize;
    if (!n) return 0;
    heap_init(s, kUnitMagic, first, first + n * bsize, flags);
    st32(s + 0x40, first);
    st32(s + 0x44, bsize);
    for (uint32_t i = 0; i < n; i++) st32(first + i * bsize, i + 1 < n ? first + (i + 1) * bsize : 0);
    return s;
}

}

void mem_setup_heaps(uint32_t data_end, uint32_t mem2_end) {
    MemLock lk;
    uint32_t start = (data_end + 0xFFF) & ~0xFFFu;
    g_lists = mem::runtime_alloc(0x24);
    for (uint32_t i = 0; i < 3; i++) list_init(g_lists + i * 0xC);
    g_mem1_heap = frm_create(mem::kMem1, mem::kMem1Size, 0);
    g_fg_heap = frm_create(mem::kFgBucket, mem::kFgBucketSize, 0);
    g_default_heap = exp_create(start, mem2_end - start, 4);
    g_alloc_func = mem::runtime_alloc(8);
    st32(g_alloc_func, dispatch::register_host(allocator_exp_alloc, "MEMAllocatorExpHeapAlloc"));
    st32(g_alloc_func + 4, dispatch::register_host(allocator_exp_free, "MEMAllocatorExpHeapFree"));
    LOG("[mem] default heap %08X-%08X", start, mem2_end);
}

void mem_on_swap() {
    if (!periodic_give_back() || !g_lists) return;
    uint32_t sw = g_swaps.fetch_add(1, std::memory_order_relaxed) + 1;
    if (sw % kGiveBackSwaps || g_heap_lost.load(std::memory_order_relaxed)) return;
    MemLock lk;
    uint32_t left = kGiveBackUnits;
    for (uint32_t h = ld32(g_lists + 0x18); h && left; h = ld32(h + 8)) give_back_free(h, left, kFreedSwaps);
}

void mem_on_leave() {
    if (!low_memory_enabled() || !g_lists || g_heap_lost.load(std::memory_order_relaxed)) return;
    uint32_t locked = 0;
    if (t_mem_lock_depth == 0) {
        for (; locked < kHeapStripes; locked++) {
            if (!g_stripes[locked].m.try_lock()) {
                while (locked--) g_stripes[locked].m.unlock();
                return;
            }
        }
    }
    uint32_t left = UINT32_MAX;
    for (uint32_t h = ld32(g_lists + 0x18); h; h = ld32(h + 8)) give_back_free(h, left, 0);
    while (locked--) g_stripes[locked].m.unlock();
}

void mem_restored() {
    if (low_memory_enabled()) {
        const uint32_t sw = g_swaps.load(std::memory_order_relaxed);
        for (auto& a : g_freed_at) a.store(sw, std::memory_order_relaxed);
    }
    for (auto& st : g_stripes) st.clear_all();
}

uint32_t mem2_heap_start() { return g_default_heap; }

uint32_t mem_default_alloc(uint32_t size, int32_t align) { return exp_alloc(g_default_heap, size, align); }
void mem_default_free(uint32_t p) { exp_free(g_default_heap, p); }

static void default_alloc(Cpu* c) { ret(c, mem_default_alloc(arg(c, 0), 0x40)); }
static void default_alloc_ex(Cpu* c) { ret(c, mem_default_alloc(arg(c, 0), (int32_t)arg(c, 1))); }
static void default_free(Cpu* c) { mem_default_free(arg(c, 0)); }

void mem_init_data_imports(uint32_t alloc_slot, uint32_t alloc_ex_slot, uint32_t free_slot) {
    if (alloc_slot) st32(alloc_slot, dispatch::register_host(default_alloc, "MEMAllocFromDefaultHeap"));
    if (alloc_ex_slot) st32(alloc_ex_slot, dispatch::register_host(default_alloc_ex, "MEMAllocFromDefaultHeapEx"));
    if (free_slot) st32(free_slot, dispatch::register_host(default_free, "MEMFreeToDefaultHeap"));
}

HLE(coreinit, MEMCreateExpHeapEx) {
    MemLock lk;
    ret(c, exp_create(arg(c, 0), arg(c, 1), arg(c, 2)));
}
HLE(coreinit, MEMDestroyExpHeap) {
    MemLock lk;
    heap_destroy(arg(c, 0));
    ret(c, arg(c, 0));
}
HLE(coreinit, MEMAllocFromExpHeapEx) { ret(c, exp_alloc(arg(c, 0), arg(c, 1), (int32_t)arg(c, 2))); }
HLE(coreinit, MEMFreeToExpHeap) { exp_free(arg(c, 0), arg(c, 1)); }
HLE(coreinit, MEMGetAllocatableSizeForExpHeapEx) {
    HeapLock lk(arg(c, 0));
    int32_t al = (int32_t)arg(c, 1);
    uint32_t am = (uint32_t)(al < 0 ? -al : al) - 1, best = 0, space = 0xFFFFFFFF;
    for (uint32_t f = ld32(arg(c, 0) + 0x40); f; f = ld32(f + 0xC)) {
        uint32_t m = f + 0x14, e = mb_end(f), p = (m + am) & ~am;
        if (p >= e) continue;
        if (e - p < best || (e - p == best && space <= p - m)) continue;
        space = p - m;
        best = e - p;
    }
    ret(c, best);
}
HLE(coreinit, MEMGetTotalFreeSizeForExpHeap) {
    HeapLock lk(arg(c, 0));
    uint32_t t = 0;
    for (uint32_t f = ld32(arg(c, 0) + 0x40); f; f = ld32(f + 0xC)) t += ld32(f + 4);
    ret(c, t);
}
HLE(coreinit, MEMResizeForMBlockExpHeap) {
    HeapLock lk(arg(c, 0));
    ret(c, exp_resize(arg(c, 0), arg(c, 1), arg(c, 2)));
}
HLE(coreinit, MEMVisitAllocatedForExpHeap) {
    uint32_t heap = arg(c, 0), vis = arg(c, 1), par = arg(c, 2);
    if (ld8(heap + 0x33) & 4) {
        int irq = threads::disable_interrupts();
        {
            MemLock lk;
            for (uint32_t b = ld32(heap + 0x48), next; b; b = next) {
                next = ld32(b + 0xC);
                guest_call(c, vis, {b + 0x14, heap, par});
            }
        }
        threads::restore_interrupts(c, irq);
        return;
    }
    uint32_t b, next;
    { MemLock lk; b = ld32(heap + 0x48); }
    for (; b; b = next) {
        { MemLock lk; next = ld32(b + 0xC); }
        guest_call(c, vis, {b + 0x14, heap, par});
    }
}
HLE(coreinit, MEMInitAllocatorForExpHeap) {
    uint32_t a = arg(c, 0);
    st32(a, g_alloc_func); st32(a + 4, arg(c, 1)); st32(a + 8, arg(c, 2)); st32(a + 0xC, 0);
}
HLE(coreinit, MEMAllocFromAllocator) { ret(c, guest_call(c, ld32(ld32(arg(c, 0))), {arg(c, 0), arg(c, 1)})); }
HLE(coreinit, MEMFreeToAllocator) { guest_call(c, ld32(ld32(arg(c, 0)) + 4), {arg(c, 0), arg(c, 1)}); }

HLE(coreinit, MEMCreateFrmHeapEx) {
    MemLock lk;
    ret(c, frm_create(arg(c, 0), arg(c, 1), arg(c, 2)));
}
HLE(coreinit, MEMDestroyFrmHeap) {
    MemLock lk;
    heap_destroy(arg(c, 0));
    ret(c, arg(c, 0));
}
HLE(coreinit, MEMAllocFromFrmHeapEx) {
    HeapLock lk(arg(c, 0));
    uint32_t heap = arg(c, 0), size = ((arg(c, 1) ? arg(c, 1) : 4) + 3) & ~3u, head = ld32(heap + 0x40), tail = ld32(heap + 0x44), p;
    int32_t al = (int32_t)arg(c, 2);
    if (al >= 0) {
        p = (head + al - 1) & ~(al - 1);
        if (p + size > tail) { ret(c, 0); return; }
        st32(heap + 0x40, p + size);
        if (clears(heap)) memset(mem::ptr(head), 0, p + size - head);
    } else {
        p = (tail - size) & ~(-al - 1);
        if (p < head) { ret(c, 0); return; }
        st32(heap + 0x44, p);
        if (clears(heap)) memset(mem::ptr(p), 0, tail - p);
    }
    ret(c, p);
}
HLE(coreinit, MEMGetAllocatableSizeForFrmHeapEx) {
    HeapLock lk(arg(c, 0));
    uint32_t heap = arg(c, 0), al = (uint32_t)std::abs((int32_t)arg(c, 1)), p = (ld32(heap + 0x40) + al - 1) & ~(al - 1);
    ret(c, p <= ld32(heap + 0x44) ? ld32(heap + 0x44) - p : 0);
}
HLE(coreinit, MEMFreeToFrmHeap) {
    HeapLock lk(arg(c, 0));
    uint32_t heap = arg(c, 0);
    if (arg(c, 1) & 1) { st32(heap + 0x48, 0); st32(heap + 0x40, ld32(heap + 0x18)); }
    if (arg(c, 1) & 2) { st32(heap + 0x48, 0); st32(heap + 0x44, ld32(heap + 0x1C)); }
}

HLE(coreinit, MEMInitBlockHeap) {
    MemLock lk;
    ret(c, blk_init(arg(c, 0), arg(c, 1), arg(c, 2), arg(c, 3), arg(c, 4), arg(c, 5)));
}
HLE(coreinit, MEMAddBlockHeapTracking) {
    HeapLock lk(arg(c, 0));
    ret(c, (uint32_t)blk_add_tracking(arg(c, 0), arg(c, 1), arg(c, 2)));
}
HLE(coreinit, MEMAllocFromBlockHeapEx) {
    HeapLock lk(arg(c, 0));
    ret(c, blk_alloc(arg(c, 0), arg(c, 1), (int32_t)arg(c, 2)));
}
HLE(coreinit, MEMFreeToBlockHeap) {
    HeapLock lk(arg(c, 0));
    blk_free(arg(c, 0), arg(c, 1));
}
HLE(coreinit, MEMGetAllocatableSizeForBlockHeapEx) {
    HeapLock lk(arg(c, 0));
    ret(c, blk_allocatable(arg(c, 0), (int32_t)arg(c, 1)));
}

HLE(coreinit, MEMCreateUnitHeapEx) {
    MemLock lk;
    ret(c, unit_create(arg(c, 0), arg(c, 1), arg(c, 2), arg(c, 3), arg(c, 4)));
}
HLE(coreinit, MEMAllocFromUnitHeap) {
    HeapLock lk(arg(c, 0));
    uint32_t heap = arg(c, 0), p = ld32(heap + 0x40);
    if (p) {
        st32(heap + 0x40, ld32(p));
        if (clears(heap)) memset(mem::ptr(p), 0, ld32(heap + 0x44));
    }
    ret(c, p);
}
HLE(coreinit, MEMFreeToUnitHeap) {
    HeapLock lk(arg(c, 0));
    uint32_t heap = arg(c, 0), p = arg(c, 1);
    if (!p) return;
    st32(p, ld32(heap + 0x40));
    st32(heap + 0x40, p);
}
HLE(coreinit, MEMCountFreeBlockForUnitHeap) {
    HeapLock lk(arg(c, 0));
    uint32_t n = 0;
    for (uint32_t p = ld32(arg(c, 0) + 0x40); p; p = ld32(p)) n++;
    ret(c, n);
}

HLE(coreinit, MEMGetBaseHeapHandle) {
    // base heap slots: 0 = MEM1, 1 = MEM2 (default heap), 8 = foreground bucket
    uint32_t arena = arg(c, 0);
    ret(c, arena == 0 ? g_mem1_heap : arena == 1 ? g_default_heap : arena == 8 ? g_fg_heap : 0);
}

HLE(coreinit, OSBlockMove) { memmove(mem::ptr(arg(c, 0)), mem::ptr(arg(c, 1)), arg(c, 2)); ret(c, arg(c, 0)); }
HLE(coreinit, OSBlockSet) { memset(mem::ptr(arg(c, 0)), (int)arg(c, 1), arg(c, 2)); ret(c, arg(c, 0)); }
HLE(coreinit, memcpy) { memcpy(mem::ptr(arg(c, 0)), mem::ptr(arg(c, 1)), arg(c, 2)); ret(c, arg(c, 0)); }
HLE(coreinit, memmove) { memmove(mem::ptr(arg(c, 0)), mem::ptr(arg(c, 1)), arg(c, 2)); ret(c, arg(c, 0)); }
HLE(coreinit, memset) { memset(mem::ptr(arg(c, 0)), (int)arg(c, 1), arg(c, 2)); ret(c, arg(c, 0)); }

// caches are coherent on the host; flushes still tell the renderer what the CPU wrote (mem_writes.h)
static void dc_mark(Cpu* c) {
    uint32_t beg = arg(c, 0) & ~31u;
    uint32_t end = (arg(c, 0) + arg(c, 1) + 31u) & ~31u;
    memw::mark(beg, end - beg);
}
HLE(coreinit, DCFlushRange) { dc_mark(c); __atomic_thread_fence(__ATOMIC_SEQ_CST); }
HLE(coreinit, DCFlushRangeNoSync) { dc_mark(c); }
HLE(coreinit, DCInvalidateRange) {}
HLE(coreinit, DCStoreRange) { dc_mark(c); __atomic_thread_fence(__ATOMIC_SEQ_CST); }
HLE(coreinit, DCStoreRangeNoSync) { dc_mark(c); }
HLE(coreinit, DCZeroRange) {
    memset(mem::ptr(arg(c, 0) & ~31u), 0, ((arg(c, 0) & 31) + arg(c, 1) + 31) & ~31u);
    memw::mark(arg(c, 0) & ~31u, ((arg(c, 0) & 31) + arg(c, 1) + 31) & ~31u);
}
HLE(coreinit, OSIsAddressRangeDCValid) {
    uint32_t beg = arg(c, 0);
    uint32_t end = beg + arg(c, 1) - 1;
    ret(c, ((beg >= 0xE8000000u && beg < 0xEC000000u) || (end >= 0xE8000000u && end < 0xEC000000u)) ? 0 : 1);
}

#include "../savestate.h"
#include "../state_metadata_validation.h"
void mem_ss_save(ss::Writer& w) {
    w.u32(g_default_heap);
    w.u32(g_mem1_heap);
    w.u32(g_fg_heap);
}

bool mem_ss_validate(ss::Reader r, std::string& why) {
    if (!ss::metadata::heaps(r)) { why = "corrupt heap section"; return false; }
    return true;
}

bool mem_ss_check(ss::Reader r, std::string& why) {
    if (!mem_ss_validate(r, why)) return false;
    uint32_t d = r.u32(), m1 = r.u32(), fg = r.u32();
    if (d != g_default_heap || m1 != g_mem1_heap || fg != g_fg_heap) { why = "the base heaps differ (different game build?)"; return false; }
    return r.ok;
}
