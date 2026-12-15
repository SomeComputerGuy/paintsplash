#include "../runtime.h"

#include <zlib.h>

HLE(zlib125, crc32) {
    uint32_t crc = arg(c, 0);
    uint32_t buf = arg(c, 1);
    uint32_t len = arg(c, 2);
    uLong r = ::crc32(crc, buf ? mem::ptr(buf) : nullptr, len);
    ret(c, (uint32_t)r);
}
