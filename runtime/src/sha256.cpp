// SPDX-License-Identifier: MPL-2.0
#include "sha256.h"

#include <cmath>
#include <cstring>

#if defined(__aarch64__) && defined(__linux__)
#include <arm_neon.h>
#include <sys/auxv.h>
#define HAS_SHA2 (getauxval(AT_HWCAP) & HWCAP_SHA2)
#elif defined(__aarch64__) && defined(_WIN32)
#include <arm_neon.h>
#include <windows.h>
#define HAS_SHA2 IsProcessorFeaturePresent(PF_ARM_V8_CRYPTO_INSTRUCTIONS_AVAILABLE)
#elif defined(__aarch64__) && defined(__APPLE__)
#include <arm_neon.h>
#define HAS_SHA2 1
#elif defined(__x86_64__)
#include <immintrin.h>
#define HAS_X86_SHA 1
#endif

namespace shasum {
namespace {

struct Tables {
    uint32_t k[64];
    uint32_t h0[8];
    Tables() {
        int found = 0;
        for (int n = 2; found < 64; ++n) {
            bool prime = true;
            for (int d = 2; d * d <= n; ++d)
                if (n % d == 0) {
                    prime = false;
                    break;
                }
            if (!prime) continue;
            long double c = std::cbrt(static_cast<long double>(n));
            k[found] = static_cast<uint32_t>((c - std::floor(c)) * 4294967296.0L);
            if (found < 8) {
                long double s = std::sqrt(static_cast<long double>(n));
                h0[found] = static_cast<uint32_t>((s - std::floor(s)) * 4294967296.0L);
            }
            ++found;
        }
    }
};
const Tables& tables() {
    static const Tables t;
    return t;
}

inline uint32_t rotr(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

void block(uint32_t h[8], const uint8_t* p) {
    const uint32_t* k = tables().k;
    uint32_t w[64];
    for (int i = 0; i < 16; ++i)
        w[i] = (uint32_t(p[4 * i]) << 24) | (uint32_t(p[4 * i + 1]) << 16) | (uint32_t(p[4 * i + 2]) << 8) |
               uint32_t(p[4 * i + 3]);
    for (int i = 16; i < 64; ++i) {
        uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 64; ++i) {
        uint32_t S1 = rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25);
        uint32_t ch = (e & f) ^ (~e & g);
        uint32_t t1 = hh + S1 + ch + k[i] + w[i];
        uint32_t S0 = rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = S0 + maj;
        hh = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }
    h[0] += a;
    h[1] += b;
    h[2] += c;
    h[3] += d;
    h[4] += e;
    h[5] += f;
    h[6] += g;
    h[7] += hh;
}

void blocks_soft(uint32_t h[8], const uint8_t* p, size_t n) {
    for (; n; --n, p += 64) block(h, p);
}

#ifdef HAS_SHA2
__attribute__((target("sha2"))) void blocks_arm(uint32_t h[8], const uint8_t* p, size_t n) {
    const uint32_t* k = tables().k;
    uint32x4_t s0 = vld1q_u32(h), s1 = vld1q_u32(h + 4);
    for (; n; --n, p += 64) {
        uint32x4_t m[4];
        for (int i = 0; i < 4; ++i) m[i] = vreinterpretq_u32_u8(vrev32q_u8(vld1q_u8(p + 16 * i)));
        uint32x4_t a = s0, b = s1;
        for (int i = 0; i < 16; ++i) {
            uint32x4_t wk = vaddq_u32(m[i & 3], vld1q_u32(k + 4 * i));
            if (i < 12) m[i & 3] = vsha256su1q_u32(vsha256su0q_u32(m[i & 3], m[(i + 1) & 3]), m[(i + 2) & 3], m[(i + 3) & 3]);
            uint32x4_t t = a;
            a = vsha256hq_u32(a, b, wk);
            b = vsha256h2q_u32(b, t, wk);
        }
        s0 = vaddq_u32(s0, a);
        s1 = vaddq_u32(s1, b);
    }
    vst1q_u32(h, s0);
    vst1q_u32(h + 4, s1);
}
#endif

#ifdef HAS_X86_SHA
__attribute__((target("sha,sse4.1"))) void blocks_x86(uint32_t h[8], const uint8_t* p, size_t n) {
    const uint32_t* k = tables().k;
    const __m128i bswap = _mm_set_epi8(12, 13, 14, 15, 8, 9, 10, 11, 4, 5, 6, 7, 0, 1, 2, 3);
    __m128i t0 = _mm_shuffle_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(h)), 0xB1);
    __m128i t1 = _mm_shuffle_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(h + 4)), 0x1B);
    __m128i state0 = _mm_alignr_epi8(t0, t1, 8);
    __m128i state1 = _mm_blend_epi16(t1, t0, 0xF0);
    for (; n; --n, p += 64) {
        const __m128i abef = state0, cdgh = state1;
        __m128i m[4];
        for (int i = 0; i < 4; ++i)
            m[i] = _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(p + 16 * i)), bswap);
        for (int i = 0; i < 16; ++i) {
            __m128i wk = _mm_add_epi32(m[i & 3], _mm_loadu_si128(reinterpret_cast<const __m128i*>(k + 4 * i)));
            state1 = _mm_sha256rnds2_epu32(state1, state0, wk);
            wk = _mm_shuffle_epi32(wk, 0x0E);
            state0 = _mm_sha256rnds2_epu32(state0, state1, wk);
            if (i >= 3 && i < 15) {
                const int j = (i + 1) & 3;
                __m128i s = _mm_sha256msg1_epu32(m[j], m[(j + 1) & 3]);
                s = _mm_add_epi32(s, _mm_alignr_epi8(m[(j + 3) & 3], m[(j + 2) & 3], 4));
                m[j] = _mm_sha256msg2_epu32(s, m[(j + 3) & 3]);
            }
        }
        state0 = _mm_add_epi32(state0, abef);
        state1 = _mm_add_epi32(state1, cdgh);
    }
    t0 = _mm_shuffle_epi32(state0, 0x1B);
    t1 = _mm_shuffle_epi32(state1, 0xB1);
    _mm_storeu_si128(reinterpret_cast<__m128i*>(h), _mm_blend_epi16(t0, t1, 0xF0));
    _mm_storeu_si128(reinterpret_cast<__m128i*>(h + 4), _mm_alignr_epi8(t1, t0, 8));
}
#endif

using BlocksFn = void (*)(uint32_t*, const uint8_t*, size_t);
BlocksFn pick_blocks() {
#ifdef HAS_SHA2
    if (HAS_SHA2) return blocks_arm;
#elif defined(HAS_X86_SHA)
    if (__builtin_cpu_supports("sha") && __builtin_cpu_supports("sse4.1")) return blocks_x86;
#endif
    return blocks_soft;
}

void blocks(uint32_t h[8], const uint8_t* p, size_t n) {
    static const BlocksFn f = pick_blocks();
    f(h, p, n);
}

}  // namespace

Sha256::Sha256() { std::memcpy(h, tables().h0, sizeof h); }

void Sha256::update(const void* data, size_t n) {
    const uint8_t* p = static_cast<const uint8_t*>(data);
    size_t have = len % 64;
    len += n;
    if (have) {
        size_t take = 64 - have < n ? 64 - have : n;
        std::memcpy(buf + have, p, take);
        p += take;
        n -= take;
        if (have + take < 64) return;
        blocks(h, buf, 1);
    }
    blocks(h, p, n / 64);
    p += n / 64 * 64;
    n %= 64;
    if (n) std::memcpy(buf, p, n);
}

void Sha256::final(uint8_t out[32]) {
    uint64_t bits = len * 8;
    uint8_t pad = 0x80;
    update(&pad, 1);
    uint8_t zero = 0;
    while (len % 64 != 56) update(&zero, 1);
    uint8_t be[8];
    for (int i = 0; i < 8; ++i) be[i] = uint8_t(bits >> (56 - 8 * i));
    update(be, 8);
    for (int i = 0; i < 8; ++i) {
        out[4 * i] = uint8_t(h[i] >> 24);
        out[4 * i + 1] = uint8_t(h[i] >> 16);
        out[4 * i + 2] = uint8_t(h[i] >> 8);
        out[4 * i + 3] = uint8_t(h[i]);
    }
}

}
