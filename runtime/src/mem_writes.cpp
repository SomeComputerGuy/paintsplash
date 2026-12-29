#include "mem_writes.h"

#include <atomic>

namespace memw {
namespace {
constexpr uint32_t kPageBits = 12;
constexpr uint32_t kCoarseBits = 18;
constexpr uint32_t kPagesPerCoarse = 1u << (kCoarseBits - kPageBits);
std::atomic<uint64_t> g_coarse[1u << (32 - kCoarseBits)];
std::atomic<uint64_t> g_pages[1u << (32 - kPageBits)];
alignas(64) std::atomic<uint64_t> g_counter{1};
alignas(64) std::atomic<uint64_t> g_completed_gen{1};
alignas(64) std::atomic<uint64_t> g_safe_gen{1};
alignas(64) std::atomic<uint32_t> g_in_flight{0};
alignas(64) std::atomic<uint64_t> g_all{0};

void raise64(std::atomic<uint64_t>& to, uint64_t value) {
    uint64_t was = to.load(std::memory_order_relaxed);
    while (was < value && !to.compare_exchange_weak(was, value, std::memory_order_release, std::memory_order_relaxed)) {}
}
}  // namespace

void mark(uint32_t addr, uint32_t size) {
    if (!size) return;
    if (size >= (16u << 20)) {
        mark_all();
        return;
    }
    if ((uint64_t)addr + size > 0x100000000ull) { mark_all(); return; }
    g_in_flight.fetch_add(1, std::memory_order_acq_rel);
    uint64_t c = g_counter.fetch_add(1, std::memory_order_acq_rel) + 1;
    uint64_t end = (uint64_t)addr + size - 1;
    uint32_t last = (uint32_t)(end >> kPageBits);
    for (uint32_t p = addr >> kPageBits; p <= last; p++) raise64(g_pages[p], c);
    uint32_t lastCoarse = (uint32_t)(end >> kCoarseBits);
    for (uint32_t b = addr >> kCoarseBits; b <= lastCoarse; b++) raise64(g_coarse[b], c);
    raise64(g_completed_gen, c);
    if (g_in_flight.fetch_sub(1, std::memory_order_acq_rel) == 1)
        raise64(g_safe_gen, g_completed_gen.load(std::memory_order_acquire));
}

void mark_all() {
    g_in_flight.fetch_add(1, std::memory_order_acq_rel);
    uint64_t c = g_counter.fetch_add(1, std::memory_order_acq_rel) + 1;
    raise64(g_all, c);
    raise64(g_completed_gen, c);
    if (g_in_flight.fetch_sub(1, std::memory_order_acq_rel) == 1)
        raise64(g_safe_gen, g_completed_gen.load(std::memory_order_acquire));
}

uint64_t now() { return g_safe_gen.load(std::memory_order_acquire); }

bool unchanged_since(uint32_t addr, uint32_t size, uint64_t gen) {
    if ((uint64_t)addr + size > 0x100000000ull) return false;
    if (g_in_flight.load(std::memory_order_acquire) == 0 && g_counter.load(std::memory_order_acquire) == gen) return true;
    if (g_in_flight.load(std::memory_order_acquire) != 0) return false;
    if (g_all.load(std::memory_order_acquire) > gen) return false;
    uint64_t end = (uint64_t)addr + (size ? size : 1) - 1;
    uint32_t firstPage = addr >> kPageBits;
    uint32_t lastPage = (uint32_t)(end >> kPageBits);
    uint32_t firstCoarse = addr >> kCoarseBits;
    uint32_t lastCoarse = (uint32_t)(end >> kCoarseBits);
    for (uint32_t b = firstCoarse; b <= lastCoarse; b++) {
        if (g_coarse[b].load(std::memory_order_acquire) <= gen) continue;
        uint32_t p0 = b == firstCoarse ? firstPage : (b << (kCoarseBits - kPageBits));
        uint32_t p1 = b == lastCoarse ? lastPage : ((b << (kCoarseBits - kPageBits)) + kPagesPerCoarse - 1);
        for (uint32_t p = p0; p <= p1; p++) {
            if (g_pages[p].load(std::memory_order_acquire) > gen) return false;
        }
    }
    return true;
}
}  // namespace memw
