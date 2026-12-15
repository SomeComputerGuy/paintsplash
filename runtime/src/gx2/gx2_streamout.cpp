#include "gx2_cmd.h"
#include "gx2_regs.h"
#include "runtime.h"

using gx2::set_reg;

HLE(gx2, GX2SetStreamOutBuffer) {
    uint32 index = arg(c, 0), buf = arg(c, 1);
    if (index >= 4) return;
    uint32 addr, size;
    if (ld32(buf + 4)) {
        addr = ld32(buf + 4);
        size = ld32(buf);
    } else {
        addr = ld32(buf + 0x18);
        size = ld32(buf + 0x10) * ld32(buf + 0x14);
    }
    set_reg(mmVGT_STRMOUT_BUFFER_SIZE_0 + index * 4, size >> 2);
    set_reg(mmVGT_STRMOUT_BUFFER_BASE_0 + index * 4, addr >> 8);
}

HLE(gx2, GX2SetStreamOutEnable) { set_reg(mmVGT_STRMOUT_EN, arg(c, 0) & 1); }

HLE(gx2, GX2SetStreamOutContext) {
    uint32 index = arg(c, 0), buf = arg(c, 1), mode = arg(c, 2);
    if (index >= 4) return;
    if (mode == 0) gx2::emit(gx2::OP_STREAMOUT_CTX, {index, ld32(buf + 0x1C), mode});
    else set_reg(mmVGT_STRMOUT_BUFFER_OFFSET_0 + index * 4, mode == 1 ? 0 : buf);
}

HLE(gx2, GX2SaveStreamOutContext) {
    uint32 index = arg(c, 0), buf = arg(c, 1);
    if (index >= 4) return;
    uint32 ctx = ld32(buf + 0x1C);
    gx2::emit(gx2::OP_STREAMOUT_CTX, {index, ctx});
}
