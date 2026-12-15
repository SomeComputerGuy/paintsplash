#include "../runtime.h"
#include "../mem_writes.h"

#include <cstring>

namespace {

void swap_bytes(uint8_t* d, const uint8_t* s, size_t n, uint32_t unit) {
    for (size_t i = 0; i + unit <= n; i += unit) {
        uint8_t tmp[4];
        for (uint32_t j = 0; j < unit; j++) tmp[j] = s[i + j];
        for (uint32_t j = 0; j < unit; j++) d[i + j] = tmp[unit - 1 - j];
    }
}

}

HLE(dmae, DMAECopyMem) {
    uint32_t dst = arg(c, 0), src = arg(c, 1);
    uint32_t words = arg(c, 2), endian = arg(c, 3);
    uint8_t* d = mem::ptr(dst);
    const uint8_t* s = mem::ptr(src);
    size_t bytes = (size_t)words * 4;
    if (endian == 0) memmove(d, s, bytes);
    else if (endian == 2) swap_bytes(d, s, bytes, 4);
    else if (endian == 1) swap_bytes(d, s, bytes, 2);
    else LOG("[dmae] DMAECopyMem unsupported endian %u", endian);
    if (words) memw::mark(dst, (uint32_t)bytes);
    ret64(c, timebase::guest_now());
}

HLE(dmae, DMAEWaitDone) { ret(c, 1); }
