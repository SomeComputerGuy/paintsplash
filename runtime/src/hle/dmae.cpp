#include "../runtime.h"
#include "../mem_writes.h"

#include <cstring>

namespace {

void swap32(uint8_t* d, const uint8_t* s, size_t words) {
    if (d != s && (d < s + words * 4 && s < d + words * 4)) {
        memmove(d, s, words * 4);
        s = d;
    }
    for (size_t i = 0; i < words; i++) {
        uint32_t v;
        memcpy(&v, s + i * 4, 4);
        v = __builtin_bswap32(v);
        memcpy(d + i * 4, &v, 4);
    }
}

void swap16(uint8_t* d, const uint8_t* s, size_t halfs) {
    if (d != s && (d < s + halfs * 2 && s < d + halfs * 2)) {
        memmove(d, s, halfs * 2);
        s = d;
    }
    for (size_t i = 0; i < halfs; i++) {
        uint16_t v;
        memcpy(&v, s + i * 2, 2);
        v = __builtin_bswap16(v);
        memcpy(d + i * 2, &v, 2);
    }
}

}

HLE(dmae, DMAECopyMem) {
    uint32_t dst = arg(c, 0), src = arg(c, 1);
    uint32_t words = arg(c, 2), endian = arg(c, 3);
    uint64_t bytes = (uint64_t)words * 4;
    if (bytes > 0x100000000ull || (uint64_t)dst > 0x100000000ull - bytes || (uint64_t)src > 0x100000000ull - bytes) {
        LOG("[dmae] DMAECopyMem out of guest range dst=%08X src=%08X words=%u", dst, src, words);
        ret64(c, timebase::guest_now());
        return;
    }
    uint8_t* d = mem::ptr(dst);
    const uint8_t* s = mem::ptr(src);
    if (endian == 0) memmove(d, s, (size_t)bytes);
    else if (endian == 2) swap32(d, s, words);
    else if (endian == 1) swap16(d, s, (size_t)words * 2);
    else LOG("[dmae] DMAECopyMem unsupported endian %u", endian);
    if (words) memw::mark(dst, (uint32_t)bytes);
    ret64(c, timebase::guest_now());
}

HLE(dmae, DMAEWaitDone) { ret(c, 1); }
