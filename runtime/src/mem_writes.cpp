#include "mem_writes.h"

#include <atomic>

namespace memw {
namespace {
constexpr uint32_t kPageBits = 12;
std::atomic<uint64_t> g_pages[1u << (32 - kPageBits)];  // 8 MiB
std::atomic<uint64_t> g_counter{1}, g_all{0};

void raise(std::atomic<uint64_t>& to, uint64_t value) {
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
    uint32_t last = (uint32_t)(((uint64_t)addr + size - 1) >> kPageBits);
    for (uint32_t p = addr >> kPageBits; p <= last; p++) raise(g_pages[p], c);
}

void mark_all() { raise(g_all, g_counter.fetch_add(1, std::memory_order_release) + 1); }

uint64_t now() { return g_counter.load(std::memory_order_acquire); }

bool unchanged_since(uint32_t addr, uint32_t size, uint64_t gen) {
    if (g_counter.load(std::memory_order_acquire) == gen) return true;
    if (g_all.load(std::memory_order_acquire) > gen) return false;
    if ((uint64_t)addr + size > 0x100000000ull) return false;
    uint32_t last = (uint32_t)(((uint64_t)addr + (size ? size : 1) - 1) >> kPageBits);
    bool same = true;
    for (uint32_t p = addr >> kPageBits; p <= last && same; p++) same = g_pages[p].load(std::memory_order_relaxed) <= gen;
    std::atomic_thread_fence(std::memory_order_acquire);
    return same;
}
}  // namespace memw
