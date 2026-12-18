#pragma once
#include <cstdint>
#include <cstring>
#include "Cafe/HW/Latte/ISA/LatteReg.h"

Latte::E_GX2SURFFMT LatteTexture_ReconstructGX2Format(const Latte::LATTE_SQ_TEX_RESOURCE_WORD1_N&, const Latte::LATTE_SQ_TEX_RESOURCE_WORD4_N&);

namespace texture_swizzle {

inline uint32_t component(Latte::E_GX2SURFFMT format, uint32_t sel) {
    switch (format) {
    case Latte::E_GX2SURFFMT::R8_UNORM:
    case Latte::E_GX2SURFFMT::R8_SNORM:
    case Latte::E_GX2SURFFMT::BC4_UNORM:
    case Latte::E_GX2SURFFMT::BC4_SNORM:
        return sel >= 1 && sel <= 3 ? 0 : sel;
    case Latte::E_GX2SURFFMT::BC5_UNORM:
    case Latte::E_GX2SURFFMT::BC5_SNORM:
        return sel == 3 ? 1 : sel;
    default:
        return sel;
    }
}

inline void components(Latte::E_GX2SURFFMT format, uint32_t word4, uint32_t sel[4]) {
    Latte::LATTE_SQ_TEX_RESOURCE_WORD4_N w4;
    memcpy(&w4, &word4, 4);
    sel[0] = component(format, (uint32_t)w4.get_DST_SEL_X());
    sel[1] = component(format, (uint32_t)w4.get_DST_SEL_Y());
    sel[2] = component(format, (uint32_t)w4.get_DST_SEL_Z());
    sel[3] = component(format, (uint32_t)w4.get_DST_SEL_W());
}

}
