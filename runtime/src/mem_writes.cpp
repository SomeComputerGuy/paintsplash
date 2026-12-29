#include "mem_writes.h"

#include <atomic>

namespace memw {
namespace {
constexpr uint32_t kPageBits = 12;
constexpr uint32_t kCoarseBits = 18;  // 256 KiB per block -> 64 KiB table, L2-resident on A57
constexpr uint32_t kPagesPerCoarse = 1u << (kCoarseBits - kPageBits);
std::atomic<uint32_t> g_coarse[1u << (32 - kCoarseBits)];  // 64 KiB
std::atomic<uint32_t> g_pages[1u << (32 - kPageBits)];     // 4 MiB
alignas(64) std::atomic<uint64_t> g_counter{1};
alignas(64) std::atomic<uint64_t> g_all{0};

void raise32(std::atomic<uint32_t>& to, uint32_t value) {
    uint32_t was = to.load(std::memory_order_relaxed);
    while (was < value && !to.compare_exchange_weak(was, value, std::memory_order_release, std::memory_order_relaxed)) {}
}
void raise64(std::atomic<uint64_t>& to, uint64_t value) {
    uint64_t was = to.load(std::memory_order_relaxed);
    while (was < value && !to.compare_exchange_weak(was, value, std::memory_order_release, std::memory_order_relaxed)) {}
}
}  // namespace

void mark(uint32_t addr, uint32_t size) {
    if (!size) return;
    if (size >= (16u << 20)) {  // a flush of a whole heap: cheaper as one global mark
        mark_all();
        return;
    }
    if ((uint64_t)addr + size > 0x100000000ull) { mark_all(); return; }
    uint64_t c = g_counter.fetch_add(1, std::memory_order_release) + 1;
    if (c >= 0xFFFFFFFFull) { raise64(g_all, c); return; }
    uint32_t c32 = (uint32_t)c;
    uint64_t end = (uint64_t)addr + size - 1;
    uint32_t lastCoarse = (uint32_t)(end >> kCoarseBits);
    for (uint32_t b = addr >> kCoarseBits; b <= lastCoarse; b++) raise32(g_coarse[b], c32);
    uint32_t last = (uint32_t)(end >> kPageBits);
    for (uint32_t p = addr >> kPageBits; p <= last; p++) raise32(g_pages[p], c32);
}

void mark_all() { raise64(g_all, g_counter.fetch_add(1, std::memory_order_release) + 1); }

uint64_t now() { return g_counter.load(std::memory_order_acquire); }

bool unchanged_since(uint32_t addr, uint32_t size, uint64_t gen) {
    if ((uint64_t)addr + size > 0x100000000ull) return false;
    if (g_counter.load(std::memory_order_relaxed) == gen) return true;
    if (g_all.load(std::memory_order_relaxed) > gen) {
        std::atomic_thread_fence(std::memory_order_acquire);
        return false;
    }
    uint64_t end = (uint64_t)addr + (size ? size : 1) - 1;
    uint32_t firstPage = addr >> kPageBits;
    uint32_t lastPage = (uint32_t)(end >> kPageBits);
    uint32_t firstCoarse = addr >> kCoarseBits;
    uint32_t lastCoarse = (uint32_t)(end >> kCoarseBits);
    for (uint32_t b = firstCoarse; b <= lastCoarse; b++) {
        if ((uint64_t)g_coarse[b].load(std::memory_order_relaxed) <= gen) continue;
        uint32_t p0 = b == firstCoarse ? firstPage : (b << (kCoarseBits - kPageBits));
        uint32_t p1 = b == lastCoarse ? lastPage : ((b << (kCoarseBits - kPageBits)) + kPagesPerCoarse - 1);
        for (uint32_t p = p0; p <= p1; p++) {
            if ((uint64_t)g_pages[p].load(std::memory_order_relaxed) > gen) {
                std::atomic_thread_fence(std::memory_order_acquire);
                return false;
            }
        }
    }
    return true;
}
}  // namespace memw
