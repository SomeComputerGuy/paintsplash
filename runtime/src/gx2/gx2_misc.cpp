/* This Source Code Form is subject to the terms of the Mozilla Public
   License, v. 2.0. If a copy of the MPL was not distributed with this
   file, You can obtain one at https://mozilla.org/MPL/2.0/. */
#include "runtime.h"
#include "gx2.h"
#include "gx2_cmd.h"
#include "gx2_surface_calc.h"
#include "gx2_texture_regs.h"

static uint32_t g_init_count = 0;
static uint32_t g_last_frame_addr = 0;

namespace gx2 {
bool note_gx2_init() { if (g_init_count) return false; g_init_count++; return true; }
}

HLE(gx2, GX2GetSurfaceFormatBits) {
    auto fmt = (Latte::E_GX2SURFFMT)arg(c, 0);
    uint32_t bpp = Latte::GetFormatBits(fmt);
    if (Latte::IsCompressedFormat(fmt)) bpp /= 16;
    ret(c, bpp);
}

HLE(gx2, GX2GetSurfaceSwizzle) {
    auto* s = (GX2Surface*)mem::ptr(arg(c, 0));
    ret(c, ((uint32_t)s->swizzle >> 8) & 0xFF);
}

HLE(gx2, GX2SurfaceIsCompressed) {
    ret(c, Latte::IsCompressedFormat((Latte::E_GX2SURFFMT)arg(c, 0)) ? 1 : 0);
}

HLE(gx2, GX2CalcColorBufferAuxInfo) { st32(arg(c, 1), 0x1000); st32(arg(c, 2), 0x100); }

HLE(gx2, GX2CalcDepthBufferHiZInfo) { st32(arg(c, 1), 0x1000); st32(arg(c, 2), 0x100); }

HLE(gx2, GX2InitDepthBufferHiZEnable) {
    uint32_t addr = arg(c, 0) + 0x98;
    uint32_t v = ld32(addr);
    st32(addr, arg(c, 1) ? v | (1u << 25) : v & ~(1u << 25));
}

HLE(gx2, GX2InitHiStencilInfoRegs) {}

HLE(gx2, GX2GetSystemTVScanMode) { ret(c, 4); }

HLE(gx2, GX2GetSystemTVAspectRatio) { ret(c, 1); }

HLE(gx2, GX2SetTVEnable) {}

HLE(gx2, GX2SetDRCEnable) {}

HLE(gx2, GX2SetTVScale) {}

HLE(gx2, GX2SetDRCScale) { ret(c, 0); }

HLE(gx2, GX2SetDRCGamma) {}

HLE(gx2, GX2TempGetGPUVersion) { ret(c, 2); }

HLE(gx2, GX2GetLastFrame) {
    if (!g_last_frame_addr) g_last_frame_addr = mem::runtime_alloc(640 * 480 * 4, 0x1000);
    auto* tex = (GX2::GX2Texture*)mem::ptr(arg(c, 1));
    tex->viewFirstMip = 0;
    tex->viewFirstSlice = 0;
    tex->viewNumMips = 1;
    tex->viewNumSlices = 1;
    tex->compSel = 0x00010203;
    tex->surface.width = 640;
    tex->surface.height = 480;
    tex->surface.depth = 1;
    tex->surface.dim = Latte::E_DIM::DIM_2D;
    tex->surface.format = Latte::E_GX2SURFFMT::R8_G8_B8_A8_UNORM;
    tex->surface.tileMode = Latte::E_GX2TILEMODE::TM_LINEAR_ALIGNED;
    tex->surface.pitch = 0;
    tex->surface.resFlag = 0;
    tex->surface.aa = 0;
    gx2calc::CalcSurfaceSizeAndAlignment(&tex->surface);
    tex->surface.imagePtr = g_last_frame_addr;
    GX2::GX2InitTextureRegs(tex);
    ret(c, 1);
}

HLE(gx2, GX2Shutdown) {
    if (!g_init_count) {
        LOG("[gx2] GX2Shutdown() called while not initialized");
        return;
    }
    g_init_count--;
    gx2::drain_render();
    LOG("[gx2] GX2 shutdown");
}

HLE(gx2, GX2DebugTagUserString) {}

HLE(gx2, GX2DebugTagUserStringVA) {}

HLE(gx2, GX2SetDefaultAllocator) { ret(c, 0); }
