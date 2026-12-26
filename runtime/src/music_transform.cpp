#include <cstring>

#include "game_functions.h"
#include "release.h"
#include "runtime.h"

#if defined(__aarch64__)
#include <arm_neon.h>
#define VECTOR
#else
#include <smmintrin.h>
#define VECTOR __attribute__((target("sse4.1")))
#endif

namespace {
typedef int32_t Four __attribute__((vector_size(16)));
struct Points {
    Four re, im;
};

const release::Data kFactors{0x10098F00}, kOrderShort{0x10098EC0}, kOrderLong{0x10099C00};

VECTOR inline Four swapped(Four v) {
    typedef uint8_t Bytes __attribute__((vector_size(16)));
    const Bytes b = (Bytes)v;
    return (Four)__builtin_shufflevector(b, b, 3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
}

VECTOR inline Four load(uint32_t at) {
    Four v;
    memcpy(&v, ppc_ptr(at), sizeof v);
    return swapped(v);
}

VECTOR inline void store(uint32_t at, Four v) {
    v = swapped(v);
    memcpy(ppc_ptr(at), &v, sizeof v);
}

VECTOR inline Points load_points(uint32_t at) {
    const Four a = load(at), b = load(at + 16);
    return {__builtin_shufflevector(a, b, 0, 2, 4, 6), __builtin_shufflevector(a, b, 1, 3, 5, 7)};
}

VECTOR inline void store_points(uint32_t at, Four re, Four im) {
    store(at, __builtin_shufflevector(re, im, 0, 4, 1, 5));
    store(at + 16, __builtin_shufflevector(re, im, 2, 6, 3, 7));
}

VECTOR inline Four high(Four factor) { return factor & (int32_t)0xFFFF0000; }
VECTOR inline Four low(Four factor) { return factor << 16; }

VECTOR inline Four times(Four a, Four factor) {
#if defined(__aarch64__)
    return (Four)vqdmulhq_s32((int32x4_t)a, (int32x4_t)(factor >> 1));
#else
    const __m128i x = (__m128i)a, y = (__m128i)factor;
    const __m128i odd = _mm_mul_epi32(_mm_srli_epi64(x, 32), _mm_srli_epi64(y, 32));
    return (Four)_mm_blend_epi16(_mm_srli_epi64(_mm_mul_epi32(x, y), 32), odd, 0xCC);
#endif
}

VECTOR inline Points turned(Points p, Four hi, Four lo) {
    return {times(p.re, hi) + times(-p.im, lo), times(p.im, hi) + times(p.re, lo)};
}

VECTOR inline void put_pairs(uint32_t at, const uint32_t (&where)[4], Four re, Four im) {
    const Four a = swapped(__builtin_shufflevector(re, im, 0, 4, 1, 5)), b = swapped(__builtin_shufflevector(re, im, 2, 6, 3, 7));
    memcpy(ppc_ptr(at + where[0]), &a, 8);
    memcpy(ppc_ptr(at + where[1]), (const uint8_t*)&a + 8, 8);
    memcpy(ppc_ptr(at + where[2]), &b, 8);
    memcpy(ppc_ptr(at + where[3]), (const uint8_t*)&b + 8, 8);
}

bool apart(uint32_t a, uint32_t b, uint32_t size) { return a - b >= size && b - a >= size; }

VECTOR void transform(uint32_t data, uint32_t out, uint32_t order, int bits) {
    const uint32_t bytes = 8u << bits, factors = kFactors;
    for (uint32_t at = data, quarter = bytes / 4; at < data + quarter; at += 32) {
        const Points a = load_points(at), b = load_points(at + quarter), c = load_points(at + 2 * quarter), d = load_points(at + 3 * quarter);
        const Four ac_re = a.re + c.re, ac_im = a.im + c.im, bd_re = b.re + d.re, bd_im = b.im + d.im;
        const Four re = a.re - c.re, im = a.im - c.im, side_re = b.im - d.im, side_im = b.re - d.re;
        store_points(at, ac_re + bd_re, ac_im + bd_im);
        store_points(at + quarter, ac_re - bd_re, ac_im - bd_im);
        store_points(at + 2 * quarter, re - side_re, im + side_im);
        store_points(at + 3 * quarter, re + side_re, im - side_im);
    }
    for (int stage = 2; stage < bits - 2; stage++) {
        const uint32_t half = bytes >> (stage + 1);
        for (uint32_t group = 0; group < 1u << stage; group++) {
            const int32_t factor = (int32_t)ld32(factors + 4 * group);
            const Four all = {factor, factor, factor, factor}, hi = high(all), lo = low(all);
            for (uint32_t at = data + 2 * half * group, end = at + half; at < end; at += 32) {
                const Points a = load_points(at), b = turned(load_points(at + half), hi, lo);
                store_points(at + half, a.re + 2 * b.re, a.im + 2 * b.im);
                store_points(at, a.re - 2 * b.re, a.im - 2 * b.im);
            }
        }
    }
    for (uint32_t at = data, factor = factors; at < data + bytes; at += 64, factor += 8) {
        const Four two = {(int32_t)ld32(factor), (int32_t)ld32(factor), (int32_t)ld32(factor + 4), (int32_t)ld32(factor + 4)};
        const Four v0 = load(at), v1 = load(at + 16), v2 = load(at + 32), v3 = load(at + 48);
        const Points a = {__builtin_shufflevector(v0, v2, 0, 2, 4, 6), __builtin_shufflevector(v0, v2, 1, 3, 5, 7)};
        const Points b = turned({__builtin_shufflevector(v1, v3, 0, 2, 4, 6), __builtin_shufflevector(v1, v3, 1, 3, 5, 7)}, high(two), low(two));
        const Four sum_re = a.re + 2 * b.re, sum_im = a.im + 2 * b.im, rest_re = a.re - 2 * b.re, rest_im = a.im - 2 * b.im;
        store(at, __builtin_shufflevector(rest_re, rest_im, 0, 4, 1, 5));
        store(at + 16, __builtin_shufflevector(sum_re, sum_im, 0, 4, 1, 5));
        store(at + 32, __builtin_shufflevector(rest_re, rest_im, 2, 6, 3, 7));
        store(at + 48, __builtin_shufflevector(sum_re, sum_im, 2, 6, 3, 7));
    }
    for (uint32_t at = data, factor = factors; at < data + bytes; at += 64, factor += 16, order += 8) {
        const Points x = load_points(at), y = load_points(at + 32);
        const Four turn = load(factor), hi = high(turn), lo = low(turn);
        const Four a_re = __builtin_shufflevector(x.re, y.re, 0, 2, 4, 6), a_im = __builtin_shufflevector(x.im, y.im, 0, 2, 4, 6);
        const Points b = turned({__builtin_shufflevector(x.re, y.re, 1, 3, 5, 7), __builtin_shufflevector(x.im, y.im, 1, 3, 5, 7)}, hi, lo);
        const uint32_t where[4] = {ld16(order) * 4u, ld16(order + 2) * 4u, ld16(order + 4) * 4u, ld16(order + 6) * 4u};
        put_pairs(out, where, a_re - 2 * b.re, a_im - 2 * b.im);
        put_pairs(out + bytes / 2, where, a_re + 2 * b.re, a_im + 2 * b.im);
    }
}
}

extern "C" uint32_t hook_0267FD70(Cpu* c) {
    const uint32_t data = c->r[3], out = c->r[4], order = c->r[5], bits = c->r[6];
    if (c->preempt || !((bits == 6 && order == kOrderShort) || (bits == 9 && order == kOrderLong)) || !apart(data, out, 8u << bits)) return 0;
    transform(data, out, order, (int)bits);
    c->r[3] = out + ld16(order + (2u << (bits - 1)) - 2) * 4u;
    return 1;
}

extern "C" VECTOR uint32_t hook_0267FA34(Cpu* c) {
    const uint32_t count = c->r[7], bytes = 8 * count;
    uint32_t out = c->r[3], up = c->r[4], down = c->r[5] - 28, factor = c->r[6];
    if (c->preempt || (count != 64 && count != 512) || down != up + bytes - 32 || !apart(out, up, bytes)) return 0;
    for (const uint32_t end = out + bytes; out < end; out += 32, up += 32, down -= 32, factor += 16) {
        const Four x = load_points(up).re, y = __builtin_shufflevector(load_points(down).im, x, 3, 2, 1, 0);
        const Four turn = load(factor), hi = high(turn), lo = low(turn);
        store_points(out, times(-x, hi) + times(y, lo), times(y, hi) + times(x, lo));
    }
    c->r[3] = out;
    c->r[4] = up;
    return 1;
}

extern "C" VECTOR uint32_t hook_026806C0(Cpu* c) {
    const uint32_t count = c->r[7], bytes = 8 * count, amount = c->r[8] & 63;
    uint32_t up = c->r[3], down = c->r[4], in = c->r[5], factor = c->r[6];
    if (c->preempt || (count != 64 && count != 512) || down != up + bytes - 4 || !apart(up, in, bytes)) return 0;
    const int shift = amount > 31 ? 31 : (int)amount;
    for (const uint32_t end = up + bytes; up < end; up += 32, down -= 32, in += 32, factor += 16) {
        const Points p = load_points(in);
        const Four turn = load(factor), hi = high(turn), lo = low(turn);
        const Four a = (times(p.re, hi) + times(p.im, lo)) >> shift, b = (times(-p.re, lo) + times(p.im, hi)) >> shift;
        for (int i = 0; i < 4; i++) {
            st32(down - 8 * i, (uint32_t)a[i]);
            st32(up + 8 * i, (uint32_t)b[i]);
        }
    }
    c->r[3] = up;
    c->r[4] = down;
    return 1;
}
