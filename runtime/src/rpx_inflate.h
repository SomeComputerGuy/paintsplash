// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
// If a copy of the MPL was not distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
#pragma once
#include <zlib.h>

#include <cstddef>
#include <cstdint>

inline bool inflate_exact(const uint8_t* src, size_t srcLen, uint8_t* dst, size_t dstLen) {
    uint8_t dummy = 0;
    z_stream zs{};
    zs.next_in = const_cast<Bytef*>(src);
    zs.avail_in = (uInt)srcLen;
    zs.next_out = dstLen ? dst : &dummy;
    zs.avail_out = (uInt)dstLen;
    if (inflateInit2(&zs, MAX_WBITS) != Z_OK) return false;
    int ret;
    do {
        ret = inflate(&zs, Z_NO_FLUSH);
        if (ret == Z_STREAM_END) break;
        if (ret != Z_OK) {
            inflateEnd(&zs);
            return false;
        }
    } while (true);
    bool ok = zs.avail_in == 0 && zs.avail_out == 0;
    inflateEnd(&zs);
    return ok;
}
