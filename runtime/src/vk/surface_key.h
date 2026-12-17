#pragma once
#include <cstdint>

inline uint32_t surface_key(uint32_t addr, bool macroTiled, uint32_t* swizzle) {
    if (swizzle) *swizzle = macroTiled ? addr & 0x700u : 0;
    return macroTiled ? addr & ~0x700u : addr;
}
