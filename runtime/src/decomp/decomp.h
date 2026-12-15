#pragma once
#include <cstdint>

#include "ppc.h"
#include "call_lr.h"

namespace decomp {
struct Slot {
    uint32_t addr;
    uint16_t unit;
    const char* name;
    PpcFunc orig;
    PpcFunc cand = nullptr;
    uint8_t on = 0;
    uint8_t frame_exact = 0;
};
struct UnitAlias {
    const char* name;
    int unit;
};
extern const char* const* kUnits;
extern unsigned kNumUnits;
extern const UnitAlias* kAliases;
extern unsigned kNumAliases;
extern Slot* g_slots;
extern unsigned kNumSlots;
extern const uint32_t* kFrameExact;
extern unsigned kNumFrameExact;
void init();
inline void call(Cpu* c, int i) {
    Slot& s = g_slots[i];
    if (s.on) {
        const uint16_t outer = c->decomp_running;
        c->decomp_running = uint16_t(&s - g_slots + 1);
        s.cand(c);
        c->decomp_running = outer;
    } else {
        s.orig(c);
    }
}
struct LrSites {
    const uint32_t* keys = nullptr;
    const uint32_t* rets = nullptr;
    uint32_t n = 0;
};
extern LrSites* g_lr_sites;
inline uint32_t call_lr(uint32_t caller, uint32_t target, int kind, uint32_t lr) {
    if (!g_lr_sites || caller >= kNumSlots) return lr;
    const LrSites& l = g_lr_sites[caller];
    return call_lr_find(l.keys, l.rets, l.n, target, kind, lr);
}
}

struct GabiNativeEntry {
    void* fn;
    uint32_t sig;
    uint32_t reserved;
};
extern "C" __attribute__((visibility("default"))) uint8_t* g_decomp_native_ok;
extern "C" __attribute__((visibility("default"))) GabiNativeEntry* g_decomp_native_entry;
extern "C" __attribute__((visibility("default"))) uint8_t g_decomp_exact;
extern "C" void decomp_register(const char* unit, uint32_t addr, const char* name, void (*fn)(Cpu*));
extern "C" uint32_t decomp_native_lr(Cpu* c, uint32_t target, uint64_t* lr_cache);
extern "C" void decomp_lcall(Cpu* c, uint32_t slot, uint32_t addr, uint64_t* lr_cache);
