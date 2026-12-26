#include <cstring>

#include "game_functions.h"
#include "runtime.h"

namespace {
constexpr uint32_t kSize = 1024, kOne = 0x3F800000, kInfinity = 0x7F800000;

uint32_t word(const uint8_t* at) {
    uint32_t v;
    memcpy(&v, at, sizeof v);
    return __builtin_bswap32(v);
}

template <typename Bad>
bool none(uint32_t at, uint32_t count, Bad bad) {
    const uint8_t* const p = ppc_ptr(at);
    uint32_t found = 0;
    for (uint32_t i = 0; i < count; i++) found |= bad(word(p + 4 * i));
    return !found;
}

bool silent(uint32_t at, uint32_t count) {
    return none(at, count, [](uint32_t v) { return v; });
}

bool outside(uint32_t at, uint32_t bytes, uint32_t object) { return at + bytes <= object || object + 20 <= at; }
}

extern "C" uint32_t hook_0259D500(Cpu* c) {
    const uint32_t object = c->r[3], re = c->r[4], im = c->r[5];
    if (c->preempt || ld32(object) != kSize || !silent(re, kSize) || !outside(im, 4 * kSize, object)) return 0;
    const uint32_t divisor = ld32(object + 8);
    if (divisor < kOne || divisor >= kInfinity) return 0;
    if (!none(ld32(object + 4), kSize, [](uint32_t v) { return (uint32_t)(v >= kInfinity); }) ||
        !none(ld32(object + 12), kSize / 4 * 3, [](uint32_t v) { return (uint32_t)((v & kInfinity) == kInfinity); }) ||
        !none(ld32(object + 16), kSize, [](uint32_t v) { return (uint32_t)(v >= kSize); }))
        return 0;
    memset(ppc_ptr(im), 0, 4 * kSize);
    return 1;
}

extern "C" uint32_t hook_0259D674(Cpu* c) {
    const uint32_t object = c->r[3], out = c->r[4];
    if (c->preempt || ld32(object) != kSize || !silent(c->r[5], kSize / 2) || !silent(c->r[6], kSize / 2) || !outside(out, 2 * kSize, object)) return 0;
    memset(ppc_ptr(out), 0, 2 * kSize);
    st32(c->r[1] + 4, c->lr);
    c->f[1].ps0 = c->f[1].ps1 = 0;
    return 1;
}
