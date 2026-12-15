// coreinit MEM heaps (expanded heap, frame heap) and memory utilities.
// Heap bookkeeping is kept host-side; the guest heap handle is the heap's start address.
#include <map>
#include <mutex>
#include <unordered_map>
#include <vector>

#include "../mem_writes.h"
#include "../runtime.h"

namespace {

struct ExpHeap {
    uint32_t start, end;                 // managed range
    std::map<uint32_t, uint32_t> free;   // addr -> size
    std::map<uint32_t, uint32_t> used;   // user addr -> (block start) ; size in used_size
    std::unordered_map<uint32_t, std::pair<uint32_t, uint32_t>> blocks;  // user addr -> {block start, block size}
    std::map<uint64_t, uint32_t> order;
    std::unordered_map<uint32_t, uint64_t> rank;
    uint64_t next = 0;
    bool block_heap = false; uint32_t tracks_left = 0;

    void init(uint32_t s, uint32_t e) {
        start = s;
        end = e;
        free.clear();
        blocks.clear(); order.clear(); rank.clear();
        free[s] = e - s;
    }

    uint32_t alloc(uint32_t size, int32_t align) {
        size = block_heap ? size : (size + 3) & ~3u;
        if (size == 0) size = block_heap ? 1 : 4;
        bool from_top = align < 0;
        uint32_t a = (uint32_t)(align < 0 ? -align : align);
        if (a < 4) a = block_heap && a ? a : 4;
        if (!from_top) {
            for (auto it = free.begin(); it != free.end(); ++it) {
                uint32_t bs = it->first, bsz = it->second;
                uint32_t user = (bs + a - 1) & ~(a - 1);
                if (user + size > bs + bsz) continue;
                uint32_t charge = block_heap ? (user > bs) + (user + size < bs + bsz) : 0;
                if (charge > tracks_left) return 0; take(it, user, size); tracks_left -= charge; return user;
            }
        } else {
            for (auto it = free.rbegin(); it != free.rend(); ++it) {
                uint32_t bs = it->first, bsz = it->second;
                if (bsz < size) continue;
                uint32_t user = (bs + bsz - size) & ~(a - 1);
                if (user < bs) continue;
                uint32_t charge = block_heap ? (user > bs) + (user + size < bs + bsz) : 0;
                if (charge > tracks_left) return 0; take(std::prev(it.base()), user, size); tracks_left -= charge; return user;
            }
        }
        return 0;
    }

    void take(std::map<uint32_t, uint32_t>::iterator it, uint32_t user, uint32_t size) {
        uint32_t bs = it->first, bsz = it->second;
        free.erase(it);
        if (user > bs) free[bs] = user - bs;
        uint32_t tail = bs + bsz - (user + size);
        if (tail) free[user + size] = tail;
        add_block(user, user, size);
    }

    void add_block(uint32_t u, uint32_t s, uint32_t z) {
        blocks[u] = {s, z}; rank[u] = next; order[next++] = u;
    }

    bool release(uint32_t user) {
        auto it = blocks.find(user);
        if (it == blocks.end()) return false;
        uint32_t s = it->second.first, sz = it->second.second;
        blocks.erase(it);
        order.erase(rank[user]); rank.erase(user);
        add_free(s, sz ? sz : 4);
        return true;
    }

    void add_free(uint32_t s, uint32_t sz) {
        auto n = free.emplace(s, sz).first;
        if (n != free.begin()) { auto p = std::prev(n); if (p->first + p->second == n->first) { p->second += n->second; free.erase(n); n = p; } }
        auto nx = std::next(n);
        if (nx != free.end() && n->first + n->second == nx->first) { n->second += nx->second; free.erase(nx); }
    }

    uint32_t resize_mem(uint32_t user, uint32_t size) {
        auto it = blocks.find(user);
        if (it == blocks.end()) return 0;
        size = (size + 3) & ~3u;
        uint32_t old = it->second.second, used = old ? old : 4, keep = size ? size : 4;
        if (size == old) return old;
        if (size < old) {
            auto nf = free.find(user + used);
            if (used - keep + (nf == free.end() ? 0 : nf->second) < 0x14) return old;
            it->second.second = size;
            if (used > keep) add_free(user + keep, used - keep);
            return size;
        }
        auto f = free.find(user + used);
        if (f == free.end() || size > used + f->second) return 0;
        uint32_t avail = used + f->second;
        if (avail - size < 0x14) size = avail;
        free.erase(f); it->second.second = size;
        if (avail > size) add_free(user + size, avail - size);
        return size;
    }

    uint32_t total_free() const {
        uint32_t t = 0;
        for (auto& f : free) t += f.second;
        return t;
    }
    uint32_t largest(uint32_t a) const {
        uint32_t best = 0; for (auto& f : free) {
            uint32_t user = (f.first + a - 1) & ~(a - 1);
            if (user < f.first + f.second) best = std::max(best, f.first + f.second - user);
        }
        return block_heap ? best : best & ~3u;
    }
};

struct FrmHeap {
    uint32_t start, end, head, tail;
};

struct UnitHeap {
    uint32_t start, blockSize, numBlocks, flags = 0; std::vector<uint32_t> free_list;
};

std::mutex g_mem_mutex;
std::unordered_map<uint32_t, ExpHeap*> g_exp;
std::unordered_map<uint32_t, FrmHeap*> g_frm; std::unordered_map<uint32_t, ExpHeap*> g_block; std::unordered_map<uint32_t, UnitHeap*> g_unit;
uint32_t g_default_heap = 0, g_mem1_heap = 0, g_fg_heap = 0, g_alloc_func = 0;

constexpr uint32_t kHeapHeader = 0x40;

uint32_t create_exp(uint32_t start, uint32_t size) { if (!start || ((start + size) & ~3u) < ((start + 3) & ~3u) || ((start + size) & ~3u) - ((start + 3) & ~3u) < 0x6C) return 0;
    auto* h = new ExpHeap();
    h->init(start + kHeapHeader, start + size);
    st32(start, 0x45585048);  // "EXPH"
    st32(start + 0x1C, start + size);
    g_exp[start] = h;
    return start;
}

uint32_t create_frm(uint32_t start, uint32_t size) { if (!start || ((start + size) & ~3u) < ((start + 3) & ~3u) || ((start + size) & ~3u) - ((start + 3) & ~3u) < 0x4C) return 0;
    auto* h = new FrmHeap{start + kHeapHeader, start + size, start + kHeapHeader, start + size};
    st32(start, 0x46524D48);  // "FRMH"
    st32(start + 0x1C, start + size);
    g_frm[start] = h;
    return start;
}

uint32_t exp_alloc(uint32_t heap, uint32_t size, int32_t align) {
    std::lock_guard<std::mutex> lk(g_mem_mutex);
    auto it = g_exp.find(heap);
    if (it == g_exp.end()) {
        LOG("[mem] alloc from unknown exp heap %08X", heap);
        return 0;
    }
    uint32_t p = it->second->alloc(size, align);
    TRACE("[mem] exp alloc heap=%08X size=%X align=%d -> %08X", heap, size, align, p);
    if (!p) LOG("[mem] exp heap %08X out of memory (size %X align %d, free %X)", heap, size, align, it->second->total_free());
    return p;
}

uint32_t frm_alloc(uint32_t heap, uint32_t size, int32_t align) {
    std::lock_guard<std::mutex> lk(g_mem_mutex);
    auto it = g_frm.find(heap);
    if (it == g_frm.end()) return 0;
    FrmHeap* h = it->second;
    uint32_t a = (uint32_t)(align < 0 ? -align : align);
    if (a < 4) a = 4;
    if (size == 0) size = 4;
    size = (size + 3) & ~3u;
    if (align >= 0) {
        uint32_t p = (h->head + a - 1) & ~(a - 1);
        if (p + size > h->tail) return 0;
        h->head = p + size;
        return p;
    }
    uint32_t p = (h->tail - size) & ~(a - 1);
    if (p < h->head) return 0;
    h->tail = p;
    return p;
}

void exp_free(uint32_t heap, uint32_t p) {
    std::lock_guard<std::mutex> lk(g_mem_mutex);
    if (auto it = g_exp.find(heap); it != g_exp.end() && p) it->second->release(p);
}
void allocator_exp_alloc(Cpu* c) { ret(c, exp_alloc(ld32(arg(c, 0) + 4), arg(c, 1), (int32_t)ld32(arg(c, 0) + 8))); }
void allocator_exp_free(Cpu* c) { exp_free(ld32(arg(c, 0) + 4), arg(c, 1)); }

}  // namespace

// called at boot by main
void mem_setup_heaps(uint32_t data_end, uint32_t mem2_end) {
    uint32_t start = (data_end + 0xFFF) & ~0xFFFu;
    g_default_heap = create_exp(start, mem2_end - start);
    g_mem1_heap = create_frm(mem::kMem1, mem::kMem1Size);
    g_fg_heap = create_frm(mem::kFgBucket, mem::kFgBucketSize);
    g_alloc_func = mem::runtime_alloc(8);
    st32(g_alloc_func, dispatch::register_host(allocator_exp_alloc, "MEMAllocatorExpHeapAlloc"));
    st32(g_alloc_func + 4, dispatch::register_host(allocator_exp_free, "MEMAllocatorExpHeapFree"));
    LOG("[mem] default heap %08X-%08X", start, mem2_end);
}

uint32_t mem2_heap_start() { return g_default_heap; }

uint32_t mem_default_alloc(uint32_t size, int32_t align) { return exp_alloc(g_default_heap, size, align); }
void mem_default_free(uint32_t p) {
    std::lock_guard<std::mutex> lk(g_mem_mutex);
    g_exp[g_default_heap]->release(p);
}

// default heap function pointers (data imports)
static void default_alloc(Cpu* c) { ret(c, mem_default_alloc(arg(c, 0), 0x40)); }
static void default_alloc_ex(Cpu* c) { ret(c, mem_default_alloc(arg(c, 0), (int32_t)arg(c, 1))); }
static void default_free(Cpu* c) { if (arg(c, 0)) mem_default_free(arg(c, 0)); }

void mem_init_data_imports(uint32_t alloc_slot, uint32_t alloc_ex_slot, uint32_t free_slot) {
    if (alloc_slot) st32(alloc_slot, dispatch::register_host(default_alloc, "MEMAllocFromDefaultHeap"));
    if (alloc_ex_slot) st32(alloc_ex_slot, dispatch::register_host(default_alloc_ex, "MEMAllocFromDefaultHeapEx"));
    if (free_slot) st32(free_slot, dispatch::register_host(default_free, "MEMFreeToDefaultHeap"));
}

HLE(coreinit, MEMCreateExpHeapEx) {
    std::lock_guard<std::mutex> lk(g_mem_mutex);
    TRACE("[mem] MEMCreateExpHeapEx(%08X, %X)", arg(c, 0), arg(c, 1));
    ret(c, create_exp(arg(c, 0), arg(c, 1)));
}
HLE(coreinit, MEMDestroyExpHeap) {
    std::lock_guard<std::mutex> lk(g_mem_mutex);
    auto it = g_exp.find(arg(c, 0));
    if (it != g_exp.end()) { delete it->second; g_exp.erase(it); }
    ret(c, arg(c, 0));
}
HLE(coreinit, MEMAllocFromExpHeapEx) { ret(c, exp_alloc(arg(c, 0), arg(c, 1), (int32_t)arg(c, 2))); }
HLE(coreinit, MEMFreeToExpHeap) { exp_free(arg(c, 0), arg(c, 1)); }
HLE(coreinit, MEMGetAllocatableSizeForExpHeapEx) {
    std::lock_guard<std::mutex> lk(g_mem_mutex);
    auto it = g_exp.find(arg(c, 0));
    int32_t a = (int32_t)arg(c, 1);
    uint32_t r = it == g_exp.end() ? 0 : it->second->largest((uint32_t)(a < 0 ? -a : a));
    TRACE("[mem] allocatable(heap=%08X align=%d) -> %X", arg(c, 0), a, r);
    ret(c, r);
}
HLE(coreinit, MEMGetTotalFreeSizeForExpHeap) {
    std::lock_guard<std::mutex> lk(g_mem_mutex);
    auto it = g_exp.find(arg(c, 0));
    ret(c, it == g_exp.end() ? 0 : it->second->total_free());
}

HLE(coreinit, MEMCreateFrmHeapEx) {
    std::lock_guard<std::mutex> lk(g_mem_mutex);
    TRACE("[mem] MEMCreateFrmHeapEx(%08X, %X)", arg(c, 0), arg(c, 1));
    ret(c, create_frm(arg(c, 0), arg(c, 1)));
}
HLE(coreinit, MEMDestroyFrmHeap) {
    std::lock_guard<std::mutex> lk(g_mem_mutex);
    g_frm.erase(arg(c, 0));
    ret(c, arg(c, 0));
}
HLE(coreinit, MEMAllocFromFrmHeapEx) {
    uint32_t p = frm_alloc(arg(c, 0), arg(c, 1), (int32_t)arg(c, 2));
    TRACE("[mem] frm alloc heap=%08X size=%X align=%d -> %08X", arg(c, 0), arg(c, 1), (int32_t)arg(c, 2), p);
    ret(c, p);
}
HLE(coreinit, MEMGetAllocatableSizeForFrmHeapEx) {
    std::lock_guard<std::mutex> lk(g_mem_mutex);
    auto it = g_frm.find(arg(c, 0));
    if (it == g_frm.end()) { ret(c, 0); return; }
    uint32_t a = (uint32_t)std::abs((int32_t)arg(c, 1));
    if (a < 4) a = 4;
    uint32_t p = (it->second->head + a - 1) & ~(a - 1);
    uint32_t r = p < it->second->tail ? it->second->tail - p : 0;
    TRACE("[mem] frm allocatable(heap=%08X) -> %X", arg(c, 0), r);
    ret(c, r);
}

HLE(coreinit, MEMFreeToFrmHeap) {
    std::lock_guard<std::mutex> lk(g_mem_mutex);
    auto it = g_frm.find(arg(c, 0));
    if (it == g_frm.end()) return;
    if (arg(c, 1) & 1) it->second->head = it->second->start; if (arg(c, 1) & 2) it->second->tail = it->second->end;
}
HLE(coreinit, MEMResizeForMBlockExpHeap) {
    std::lock_guard<std::mutex> lk(g_mem_mutex);
    auto it = g_exp.find(arg(c, 0)); ret(c, it == g_exp.end() ? 0 : it->second->resize_mem(arg(c, 1), arg(c, 2)));
}
HLE(coreinit, MEMVisitAllocatedForExpHeap) {
    std::vector<uint32_t> addrs;
    { std::lock_guard<std::mutex> lk(g_mem_mutex); auto it = g_exp.find(arg(c, 0)); if (it != g_exp.end()) for (auto& [i, u] : it->second->order) addrs.push_back(u); }
    uint32_t heap = arg(c, 0), vis = arg(c, 1), par = arg(c, 2);
    for (uint32_t u : addrs) guest_call(c, vis, {u, heap, par}); ret(c, 0);
}
HLE(coreinit, MEMInitAllocatorForExpHeap) {
    uint32_t a = arg(c, 0);
    st32(a, g_alloc_func); st32(a + 4, arg(c, 1)); st32(a + 8, arg(c, 2)); st32(a + 0xC, 0); ret(c, 0);
}
HLE(coreinit, MEMAllocFromAllocator) { ret(c, guest_call(c, ld32(ld32(arg(c, 0))), {arg(c, 0), arg(c, 1), arg(c, 2)})); }
HLE(coreinit, MEMFreeToAllocator) { guest_call(c, ld32(ld32(arg(c, 0)) + 4), {arg(c, 0), arg(c, 1)}); }
HLE(coreinit, MEMInitBlockHeap) {
    uint32_t mem_start = arg(c, 0), start = arg(c, 1), end = arg(c, 2), tracks = 0; if (!mem_start || !start || start >= end) { ret(c, 0); return; } if (arg(c, 4) && arg(c, 3)) { if (arg(c, 4) <= 36) { ret(c, 0); return; } tracks = (arg(c, 4) - 16) / 20; }
    std::lock_guard<std::mutex> lk(g_mem_mutex); if (auto old = g_block.find(mem_start); old != g_block.end()) { delete old->second; g_block.erase(old); }
    auto* h = new ExpHeap(); h->init(start, end); h->block_heap = true; h->tracks_left = tracks; st32(mem_start, 0x424C4B48); g_block[mem_start] = h; ret(c, mem_start);
}
HLE(coreinit, MEMAddBlockHeapTracking) {
    std::lock_guard<std::mutex> lk(g_mem_mutex);
    auto it = g_block.find(arg(c, 0));
    if (it == g_block.end()) { ret(c, 0); return; }
    if (!arg(c, 1) || arg(c, 2) <= 36) { ret(c, (uint32_t)-4); return; } it->second->tracks_left += (arg(c, 2) - 16) / 20; ret(c, 0);
}
HLE(coreinit, MEMAllocFromBlockHeapEx) {
    std::lock_guard<std::mutex> lk(g_mem_mutex);
    auto it = g_block.find(arg(c, 0));
    uint32_t p = it == g_block.end() ? 0 : it->second->alloc(arg(c, 1), (int32_t)arg(c, 2));
    if (p) memset(mem::ptr(p), 0, arg(c, 1)); ret(c, p);
}
HLE(coreinit, MEMFreeToBlockHeap) {
    std::lock_guard<std::mutex> lk(g_mem_mutex);
    auto it = g_block.find(arg(c, 0));
    if (it == g_block.end() || !arg(c, 1)) return; ExpHeap* h = it->second;
    auto b = h->blocks.find(arg(c, 1)); if (b == h->blocks.end()) return;
    uint32_t refund = h->free.count(b->second.first + b->second.second) != 0; auto nx = h->free.lower_bound(b->second.first);
    if (nx != h->free.begin() && std::prev(nx)->first + std::prev(nx)->second == b->second.first) refund++; if (h->release(arg(c, 1))) h->tracks_left += refund;
}
HLE(coreinit, MEMGetAllocatableSizeForBlockHeapEx) {
    std::lock_guard<std::mutex> lk(g_mem_mutex); auto it = g_block.find(arg(c, 0));
    int32_t a = (int32_t)arg(c, 1); ret(c, it == g_block.end() ? 0 : it->second->largest(a < 0 ? (uint32_t)-a : a == 0 ? 4 : (uint32_t)a));
}
HLE(coreinit, MEMCreateUnitHeapEx) {
    uint32_t mem_start = arg(c, 0), heap_size = arg(c, 1), block_size = arg(c, 2), alignment = arg(c, 3) ? arg(c, 3) : 4;
    if (alignment < 4 || alignment > 32 || alignment & (alignment - 1)) { ret(c, 0); return; } if (!mem_start || !block_size || uint64_t(mem_start) + heap_size >= 0x100000000ull) { ret(c, 0); return; } block_size = (block_size + alignment - 1) & ~(alignment - 1);
    uint32_t start = (mem_start + 0x48 + alignment - 1) & ~(alignment - 1), end = (mem_start + heap_size) & ~3u;
    if (start >= end || end - start < block_size) { ret(c, 0); return; }
    auto* h = new UnitHeap(); h->start = start; h->blockSize = block_size; h->numBlocks = (end - start) / block_size; h->flags = arg(c, 4);
    for (uint32_t i = h->numBlocks; i-- > 0;) h->free_list.push_back(start + i * block_size);
    std::lock_guard<std::mutex> lk(g_mem_mutex); if (auto old = g_unit.find(mem_start); old != g_unit.end()) { delete old->second; g_unit.erase(old); }
    st32(mem_start, 0x554E5448); g_unit[mem_start] = h; ret(c, mem_start);
}
HLE(coreinit, MEMAllocFromUnitHeap) {
    std::lock_guard<std::mutex> lk(g_mem_mutex); auto it = g_unit.find(arg(c, 0));
    if (it == g_unit.end() || it->second->free_list.empty()) { ret(c, 0); return; } UnitHeap* h = it->second;
    uint32_t p = h->free_list.back(); h->free_list.pop_back();
    if (h->flags & 1) memset(mem::ptr(p), 0, h->blockSize); else if (h->flags & 2) memset(mem::ptr(p), 0xF3, h->blockSize); ret(c, p);
}
HLE(coreinit, MEMFreeToUnitHeap) {
    std::lock_guard<std::mutex> lk(g_mem_mutex); auto it = g_unit.find(arg(c, 0)); uint32_t p = arg(c, 1);
    if (it == g_unit.end() || !p) return; UnitHeap* h = it->second;
    if (p < h->start || uint64_t(p) >= uint64_t(h->start) + uint64_t(h->numBlocks) * h->blockSize) return;
    h->free_list.push_back(p);
    if (h->flags & 2) memset(mem::ptr(p), 0xD3, h->blockSize);
}
HLE(coreinit, MEMCountFreeBlockForUnitHeap) {
    std::lock_guard<std::mutex> lk(g_mem_mutex); auto it = g_unit.find(arg(c, 0)); ret(c, it == g_unit.end() ? 0 : (uint32_t)it->second->free_list.size());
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
HLE(coreinit, DCFlushRange) { dc_mark(c); }
HLE(coreinit, DCFlushRangeNoSync) { dc_mark(c); }
HLE(coreinit, DCInvalidateRange) {}
HLE(coreinit, DCStoreRange) { dc_mark(c); }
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

// ---------------------------------------------------------------- save states: heap bookkeeping
#include <algorithm>
#include <vector>

#include "../savestate.h"
#include "../state_metadata_validation.h"
void mem_ss_save(ss::Writer& w) {
    auto body = [&](ExpHeap* h) {
        w.u32((uint32_t)h->free.size());
        for (auto& [a, n] : h->free) { w.u32(a); w.u32(n); }
        w.u32((uint32_t)h->order.size());
        for (auto& [i, u] : h->order) { w.u32(u); w.u32(h->blocks[u].first); w.u32(h->blocks[u].second); }
    };
    std::lock_guard<std::mutex> lk(g_mem_mutex);
    w.u32(g_default_heap);
    w.u32(g_mem1_heap);
    w.u32(g_fg_heap);
    std::vector<uint32_t> keys;
    for (auto& [k, h] : g_exp) keys.push_back(k);
    std::sort(keys.begin(), keys.end());
    w.u32((uint32_t)keys.size());
    for (uint32_t k : keys) {
        ExpHeap* h = g_exp[k];
        w.u32(k);
        w.u32(h->start);
        w.u32(h->end);
        body(h);
    }
    keys.clear();
    for (auto& [k, h] : g_frm) keys.push_back(k);
    std::sort(keys.begin(), keys.end());
    w.u32((uint32_t)keys.size());
    for (uint32_t k : keys) {
        w.u32(k);
        w.pod(*g_frm[k]);
    }
    keys.clear(); for (auto& [k, h] : g_block) keys.push_back(k); std::sort(keys.begin(), keys.end()); w.u32((uint32_t)keys.size());
    for (uint32_t k : keys) { ExpHeap* h = g_block[k]; w.u32(k); w.u32(h->start); w.u32(h->end); w.u32(h->tracks_left); body(h); }
    keys.clear(); for (auto& [k, h] : g_unit) keys.push_back(k); std::sort(keys.begin(), keys.end()); w.u32((uint32_t)keys.size());
    for (uint32_t k : keys) { UnitHeap* h = g_unit[k]; w.u32(k); w.u32(h->start); w.u32(h->blockSize); w.u32(h->numBlocks); w.u32(h->flags); w.u32((uint32_t)h->free_list.size()); for (uint32_t a : h->free_list) w.u32(a); }
}

bool mem_ss_validate(ss::Reader r, std::string& why) {
    static_assert(sizeof(FrmHeap) == 4 * sizeof(uint32_t), "update full-state heap preflight for a new frame-heap schema");
    if (!ss::metadata::heaps(r)) { why = "corrupt heap section"; return false; }
    return true;
}

bool mem_ss_check(ss::Reader r, std::string& why) {
    if (!mem_ss_validate(r, why)) return false;
    std::lock_guard<std::mutex> lk(g_mem_mutex);
    uint32_t d = r.u32(), m1 = r.u32(), fg = r.u32();
    if (d != g_default_heap || m1 != g_mem1_heap || fg != g_fg_heap) { why = "the base heaps differ (different game build?)"; return false; }
    return r.ok;
}

void mem_ss_load(ss::Reader& r) {
    auto body = [&](ExpHeap* h) {
        for (uint32_t j = 0, n = r.u32(); j < n && r.ok; j++) { uint32_t a = r.u32(); h->free[a] = r.u32(); }
        for (uint32_t j = 0, n = r.u32(); j < n && r.ok; j++) { uint32_t u = r.u32(), s = r.u32(); h->add_block(u, s, r.u32()); }
    };
    std::lock_guard<std::mutex> lk(g_mem_mutex);
    g_default_heap = r.u32();
    g_mem1_heap = r.u32();
    g_fg_heap = r.u32();
    for (auto& [k, h] : g_exp) delete h;
    g_exp.clear();
    uint32_t n = r.u32();
    for (uint32_t i = 0; i < n && r.ok; i++) {
        uint32_t k = r.u32();
        auto* h = new ExpHeap();
        h->start = r.u32();
        h->end = r.u32();
        body(h);
        g_exp[k] = h;
    }
    for (auto& [k, h] : g_frm) delete h;
    g_frm.clear();
    n = r.u32();
    for (uint32_t i = 0; i < n && r.ok; i++) {
        uint32_t k = r.u32();
        g_frm[k] = new FrmHeap(r.pod<FrmHeap>());
    }
    for (auto& [k, h] : g_block) delete h;
    g_block.clear();
    for (auto& [k, h] : g_unit) delete h;
    g_unit.clear();
    if (!r.ok || r.at_end()) return;
    n = r.u32();
    for (uint32_t i = 0; i < n && r.ok; i++) { uint32_t k = r.u32(); auto* h = new ExpHeap(); h->block_heap = true; h->start = r.u32(); h->end = r.u32(); h->tracks_left = r.u32(); body(h); g_block[k] = h; }
    n = r.u32();
    for (uint32_t i = 0; i < n && r.ok; i++) { uint32_t k = r.u32(); auto* h = new UnitHeap(); h->start = r.u32(); h->blockSize = r.u32(); h->numBlocks = r.u32(); h->flags = r.u32(); uint32_t nf = r.u32(); for (uint32_t j = 0; j < nf && r.ok; j++) h->free_list.push_back(r.u32()); g_unit[k] = h; }
}
