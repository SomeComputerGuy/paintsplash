#include "lz11.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "mem_writes.h"
#include "release.h"
#include "runtime.h"

namespace lz11 {

std::string patch() {
    const uint32_t entry = release::code(0x0233C690);
    const uint32_t resume = release::code(0x0233C694);
    const uint32_t exit = release::code(0x0233CA68);
    char text[512];
    snprintf(text, sizeof text, R"ASM([FastLz11Code]
moduleMatches = 0x7467d6cf, 0xca6b9a52
.origin = codecave
_FastLz11:
bl import.paintsplash.FastLz11
cmpwi r3, 0
beq _FastLz11Slow
b 0x%08X
_FastLz11Slow:
lis r10, 0x100B
b 0x%08X
0x%08X = b _FastLz11
)ASM", exit, resume, entry);
    return text;
}

namespace {

constexpr size_t kMaxRetainedScratch = 4u * 1024u * 1024u;

bool in_mem2(uint32_t a, uint32_t n) {
    return a >= mem::kMem2Start && (uint64_t)a + n <= mem::kMem2End;
}

bool decode_lz11(const uint8_t* in, uint32_t packed, uint8_t* out, uint32_t size) {
    uint32_t ip = 8, op = 0;
    while (op < size) {
        if (ip >= packed) return false;
        uint8_t flags = in[ip++];
        for (int bit = 0; bit < 8 && op < size; bit++, flags <<= 1) {
            if (!(flags & 0x80)) {
                if (ip >= packed) return false;
                out[op++] = in[ip++];
            } else {
                if (ip + 2 > packed) return false;
                uint8_t b0 = in[ip++];
                uint32_t top = b0 >> 4, len, disp;
                if (top == 0) {
                    if (ip + 2 > packed) return false;
                    uint8_t b1 = in[ip++], b2 = in[ip++];
                    len = (((uint32_t)(b0 & 0x0F) << 4) | (b1 >> 4)) + 0x11u;
                    disp = (((uint32_t)(b1 & 0x0F) << 8) | b2) + 1u;
                } else if (top == 1) {
                    if (ip + 3 > packed) return false;
                    uint8_t b1 = in[ip++], b2 = in[ip++], b3 = in[ip++];
                    len = (((uint32_t)(b0 & 0x0F) << 12) | ((uint32_t)b1 << 4) | (b2 >> 4)) + 0x111u;
                    disp = (((uint32_t)(b2 & 0x0F) << 8) | b3) + 1u;
                } else {
                    uint8_t b1 = in[ip++];
                    len = top + 1u;
                    disp = (((uint32_t)(b0 & 0x0F) << 8) | b1) + 1u;
                }
                if (len > size - op) len = size - op;
                if (disp > op) return false;
                uint8_t* dst = out + op;
                if (disp == 1) {
                    memset(dst, dst[-1], len);
                } else if (disp >= len) {
                    memcpy(dst, dst - disp, len);
                } else {
                    memcpy(dst, dst - disp, disp);
                    uint32_t copied = disp;
                    while (copied < len) {
                        const uint32_t step = std::min(copied, len - copied);
                        memcpy(dst + copied, dst, step);
                        copied += step;
                    }
                }
                op += len;
            }
        }
    }
    return true;
}

}  // namespace

bool decode(const uint8_t* in, size_t in_size, size_t out_size, std::vector<uint8_t>& out) {
    out.clear();
    if (in_size < 8 || in_size > UINT32_MAX || in[0] != 0x13 || in[4] != 0x11) return false;
    if (out_size > (256u << 20) || out_size > (in_size - 8) * 0x4000) return false;
    out.resize(out_size);
    if (out_size && !decode_lz11(in, (uint32_t)in_size, out.data(), (uint32_t)out_size)) {
        out.clear();
        return false;
    }
    return true;
}

HLE(paintsplash, FastLz11) {
    const uint32_t src = c->r[4], packed = c->r[7], dst = c->r[29], size = c->r[31];
    if (packed < 8 || !in_mem2(src, packed) || !in_mem2(dst, size)) return ret(c, 0);
    const uint8_t* sp = ppc_ptr(src);
    if (sp[0] != 0x13 || sp[4] != 0x11) return ret(c, 0);
    if (size == 0) return ret(c, 1);
    const bool overlap = (uint64_t)src < (uint64_t)dst + size && (uint64_t)dst < (uint64_t)src + packed;
    if (overlap) {
        thread_local std::vector<uint8_t> scratch;
        scratch.resize(packed);
        memcpy(scratch.data(), sp, packed);
        const bool ok = decode_lz11(scratch.data(), packed, ppc_ptr(dst), size);
        if (!ok) memcpy(ppc_ptr(src), scratch.data(), packed);
        if (scratch.capacity() > kMaxRetainedScratch) {
            std::vector<uint8_t>().swap(scratch);
        }
        if (!ok) return ret(c, 0);
    } else {
        if (!decode_lz11(sp, packed, ppc_ptr(dst), size)) return ret(c, 0);
    }
    memw::mark(dst, size);
    ret(c, 1);
}

}  // namespace lz11
