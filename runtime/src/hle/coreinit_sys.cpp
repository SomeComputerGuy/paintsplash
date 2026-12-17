#include <atomic>
#include <cstdint>
#include <cstring>

#include "../runtime.h"

uint32_t mem2_heap_start();

namespace {

std::atomic<uint32_t> si_poll{0};
std::atomic<uint32_t> si_norep{0};
std::atomic<uint32_t> acr_viaddr{0};
std::atomic<uint32_t> acr_victrl{0};
constexpr uint32_t kSiNorepBit[4] = {1u << 27, 1u << 19, 1u << 11, 1u << 3};

uint32_t si_read(uint32_t reg) {
    if (reg == 12) return si_poll.load(std::memory_order_relaxed);
    if (reg == 14) {
        uint32_t poll = si_poll.load(std::memory_order_relaxed);
        uint32_t mask = 0;
        for (int ch = 0; ch < 4; ch++)
            if ((poll >> (7 - ch)) & 1) mask |= 1u << ch;
        uint32_t latched = si_norep.fetch_or(mask, std::memory_order_relaxed) | mask;
        uint32_t sisr = 0;
        for (int ch = 0; ch < 4; ch++)
            if (latched & (1u << ch)) sisr |= kSiNorepBit[ch];
        return sisr;
    }
    return 0;
}

void si_write(uint32_t reg, uint32_t value) {
    if (reg == 12) {
        si_poll.store(value, std::memory_order_relaxed);
    } else if (reg == 14) {
        uint32_t mask = 0;
        for (int ch = 0; ch < 4; ch++)
            if (value & kSiNorepBit[ch]) mask |= 1u << ch;
        si_norep.fetch_and(~mask, std::memory_order_relaxed);
    }
}

}

HLE(coreinit, OSCoherencyBarrier) {}
HLE(coreinit, OSEnforceInorderIO) {}

HLE(coreinit, OSReadRegister16) { ret(c, 0); }
HLE(coreinit, OSWriteRegister16) {}

HLE(coreinit, __OSReadRegister32Ex) {
    if (arg(c, 0) == 6) { ret(c, si_read(arg(c, 1))); return; }
    if (arg(c, 0) == 3 && arg(c, 1) == 2) { ret(c, acr_viaddr.load(std::memory_order_relaxed)); return; }
    if (arg(c, 0) == 3 && arg(c, 1) == 3) { ret(c, acr_victrl.load(std::memory_order_relaxed)); return; }
    ret(c, 0);
}
HLE(coreinit, __OSWriteRegister32Ex) {
    if (arg(c, 0) == 6) si_write(arg(c, 1), arg(c, 2));
    else if (arg(c, 0) == 3 && arg(c, 1) == 2) acr_viaddr.store(arg(c, 2), std::memory_order_relaxed);
    else if (arg(c, 0) == 3 && arg(c, 1) == 3) acr_victrl.store(arg(c, 2), std::memory_order_relaxed);
}

HLE(coreinit, OSGetMemBound) {
    uint32_t base = 0, size = 0;
    bool known = true;
    if (arg(c, 0) == 1) {
        base = mem::kMem1;
        size = mem::kMem1Size;
    } else if (arg(c, 0) == 2) {
        base = mem2_heap_start();
        size = mem::kMem2End - base;
    } else {
        known = false;
    }
    if (arg(c, 1)) st32(arg(c, 1), base);
    if (arg(c, 2)) st32(arg(c, 2), size);
    ret(c, known ? 0 : (uint32_t)-1);
}

HLE(coreinit, bspGetHardwareVersion) {
    if (arg(c, 0)) st32(arg(c, 0), 0x25100028);
    ret(c, 0);
}

HLE(coreinit, IMIsAPDEnabledBySysSettings) { if (arg(c, 0)) st32(arg(c, 0), 0); ret(c, 0); }
HLE(coreinit, IMGetTimeBeforeAPD) { if (arg(c, 0)) st32(arg(c, 0), 1800); ret(c, 0); }
HLE(coreinit, IMGetAPDPeriod) { if (arg(c, 0)) st32(arg(c, 0), 600); ret(c, 0); }

HLE(coreinit, OSDynLoad_GetLoaderHeapStatistics) {
    if (!arg(c, 0)) { ret(c, 0xBAD1002D); return; }
    memset(mem::ptr(arg(c, 0)), 0, 0x18);
    ret(c, 0);
}

HLE(coreinit, OSDriver_Register) { ret(c, 0); }
