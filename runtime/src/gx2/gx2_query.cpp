#include <atomic>
#include <cstring>

#include "gx2.h"
#include "gx2_cmd.h"
#include "runtime.h"

namespace {
constexpr uint32_t kOcpuMagic = 0x4F435055;
void st64le(uint32_t ea, uint64_t v) { st32(ea, __builtin_bswap32((uint32_t)v)); st32(ea + 4, __builtin_bswap32((uint32_t)(v >> 32))); }
uint64_t ld64le(uint32_t ea) { return __builtin_bswap32(ld32(ea)) | ((uint64_t)__builtin_bswap32(ld32(ea + 4)) << 32); }
bool waiting(uint32_t q) { return ld32(q + 36) == kOcpuMagic && ld32(q + 32) == 0; }
void finish(uint32_t q, uint32_t type, uint64_t pixels) {
    if (type == 0 && !waiting(q)) return;
    for (uint32_t i = 0; i < 4; i++) st64le(q + 8 * i, i == 1 ? pixels : 0);
    std::atomic_thread_fence(std::memory_order_release);
    st64le(q + 32, 0);
}
}

HLE(gx2, GX2QueryBegin) {
    uint32_t type = arg(c, 0), q = arg(c, 1);
    if (type != 0 && type != 2) return;
    if (type == 0) {
        memset(mem::ptr(q), 0, 0x10);
        st32(q + 32, 0);
        st32(q + 36, kOcpuMagic);
    }
    gx2::emit(gx2::OP_QUERY, {q, type, 1});
}

HLE(gx2, GX2QueryEnd) {
    uint32_t type = arg(c, 0), q = arg(c, 1);
    if (type != 0 && type != 2) return;
    gx2::emit(gx2::OP_QUERY, {q, type, 0});
}

namespace gx2 {
void query_exec(uint32_t q, uint32_t type, uint32_t begin) {
    gfx::g_occlusion_asked = begin;
    if (begin) {
        if (type == 0) {
            memset(mem::ptr(q), 0, 0x10);
            st32(q + 32, 0);
            st32(q + 36, kOcpuMagic);
        }
        if (type == 2) for (uint32_t i = 0; i < 8; i++) st64(q + 8 * i, i >= 4 ? 0x80 : 0);
        gfx::occlusion_begin(q);
        return;
    }
    if (!gfx::occlusion_end(q, [q, type](uint64_t pixels) { finish(q, type, pixels); })) finish(q, type, 0);
}
}

HLE(gx2, GX2QueryGetOcclusionResult) {
    uint32_t q = arg(c, 0), out = arg(c, 1);
    if (waiting(q)) {
        ret(c, 0);
        return;
    }
    std::atomic_thread_fence(std::memory_order_acquire);
    uint64_t start = ld64le(q), end = ld64le(q + 8);
    if ((start | end) & 0x8000000000000000ull) {
        ret(c, 0);
        return;
    }
    st64(out, end - start);
    ret(c, 1);
}
