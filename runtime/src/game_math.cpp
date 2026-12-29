// SPDX-License-Identifier: MPL-2.0
#include <cmath>
#include <cstring>

#include "game_functions.h"
#include "mem_writes.h"
#include "runtime.h"

#if defined(__aarch64__)
#include <arm_neon.h>
#elif defined(__x86_64__)
#include <immintrin.h>
#endif

namespace {

inline bool in_guest(uint32_t ea, uint32_t size) {
    return (uint64_t)ea + (uint64_t)size <= 0x100000000ull;
}

inline bool apart(uint32_t a, uint32_t b, uint32_t sizeA, uint32_t sizeB) {
    return (uint64_t)a + sizeA <= (uint64_t)b || (uint64_t)b + sizeB <= (uint64_t)a;
}

inline float ldf(uint32_t ea) { return u32_as_f32(ld32(ea)); }
inline void stf(uint32_t ea, float v) { st32(ea, f32_as_u32(v)); }

inline void copy34(uint32_t dst, uint32_t src) {
    if (dst != src) memmove(ppc_ptr(dst), ppc_ptr(src), 48);
}

static bool bone_buffers_safe(uint32_t skel, uint32_t rootMtx, uint32_t boneTable, uint32_t localBase, uint32_t worldBase, uint32_t boneCount) {
    const uint32_t n = boneCount ? boneCount : 1u;
    const uint32_t wBytes = n * 48u, lBytes = n * 64u;
    if (!in_guest(skel, 48) || !in_guest(rootMtx, 48) || !in_guest(localBase, lBytes) || !in_guest(worldBase, wBytes)) return false;
    if (!apart(worldBase, localBase, wBytes, lBytes) || !apart(worldBase, rootMtx, wBytes, 48) ||
        !apart(localBase, rootMtx, lBytes, 48) || !apart(skel, worldBase, 48, wBytes) || !apart(skel, localBase, 48, lBytes))
        return false;
    if (boneCount > 1) {
        const uint32_t tBytes = boneCount * 64u;
        if (!in_guest(boneTable, tBytes) || !apart(worldBase, boneTable, wBytes, tBytes) ||
            !apart(localBase, boneTable, lBytes, tBytes) || !apart(skel, boneTable, 48, tBytes))
            return false;
        for (uint32_t i = 1; i < boneCount; i++) {
            const uint32_t entry = boneTable + i * 64u;
            if (ld16(entry + 4) >= boneCount || ld16(entry + 6) >= boneCount) return false;
        }
    }
    return true;
}

#if defined(__aarch64__)

inline float espresso_sqrt_est(float x) {
    const float y0 = (float)ppc_frsqrte((double)x);
    const float half_x = 0.5f * x;
    const float t = half_x * y0;
    const float diff = -std::fmaf(t, y0, -1.5f);
    const float y1 = y0 * diff;
    return x * y1;
}

inline float32x4_t ld_f4(uint32_t ea) {
    return vreinterpretq_f32_u8(vrev32q_u8(vld1q_u8(ppc_ptr(ea))));
}

inline void st_f4(uint32_t ea, float32x4_t v) {
    vst1q_u8(ppc_ptr(ea), vrev32q_u8(vreinterpretq_u8_f32(v)));
}

inline float32x2_t ld_f2(uint32_t ea) {
    return vreinterpret_f32_u8(vrev32_u8(vld1_u8(ppc_ptr(ea))));
}

inline void st_f2(uint32_t ea, float32x2_t v) {
    vst1_u8(ppc_ptr(ea), vrev32_u8(vreinterpret_u8_f32(v)));
}

inline void mul34_rows_neon(uint32_t dst, float32x4_t a0, float32x4_t a1, float32x4_t a2,
                            float32x4_t b0, float32x4_t b1, float32x4_t b2) {
    static constexpr float kZeroOneArr[2] = {0.0f, 1.0f};
    const float32x2_t kZeroOne = vld1_f32(kZeroOneArr);

    float32x4_t c0 = vmulq_laneq_f32(b0, a0, 0);
    c0 = vfmaq_laneq_f32(c0, b1, a0, 1);
    c0 = vfmaq_laneq_f32(c0, b2, a0, 2);
    c0 = vcombine_f32(vget_low_f32(c0), vfma_laneq_f32(vget_high_f32(c0), kZeroOne, a0, 3));

    float32x4_t c1 = vmulq_laneq_f32(b0, a1, 0);
    c1 = vfmaq_laneq_f32(c1, b1, a1, 1);
    c1 = vfmaq_laneq_f32(c1, b2, a1, 2);
    c1 = vcombine_f32(vget_low_f32(c1), vfma_laneq_f32(vget_high_f32(c1), kZeroOne, a1, 3));

    float32x4_t c2 = vmulq_laneq_f32(b0, a2, 0);
    c2 = vfmaq_laneq_f32(c2, b1, a2, 1);
    c2 = vfmaq_laneq_f32(c2, b2, a2, 2);
    c2 = vcombine_f32(vget_low_f32(c2), vfma_laneq_f32(vget_high_f32(c2), kZeroOne, a2, 3));

    st_f4(dst, c0);
    st_f4(dst + 16, c1);
    st_f4(dst + 32, c2);
}

inline void mul34(uint32_t dst, uint32_t a, uint32_t b) {
    mul34_rows_neon(dst, ld_f4(a), ld_f4(a + 16), ld_f4(a + 32), ld_f4(b), ld_f4(b + 16), ld_f4(b + 32));
}

inline void mul34_scale_trans(uint32_t dst, uint32_t a, uint32_t b, float sx, float sy, float sz) {
    float32x4_t b0 = ld_f4(b), b1 = ld_f4(b + 16), b2 = ld_f4(b + 32);
    b0 = vsetq_lane_f32(vgetq_lane_f32(b0, 3) * sx, b0, 3);
    b1 = vsetq_lane_f32(vgetq_lane_f32(b1, 3) * sy, b1, 3);
    b2 = vsetq_lane_f32(vgetq_lane_f32(b2, 3) * sz, b2, 3);
    mul34_rows_neon(dst, ld_f4(a), ld_f4(a + 16), ld_f4(a + 32), b0, b1, b2);
}

inline void scale_cols(uint32_t dst, uint32_t src, uint32_t localS) {
    const float32x2_t sxy = ld_f2(localS + 4);
    const float32x2_t sz1 = vset_lane_f32(1.0f, vdup_n_f32(ldf(localS + 12)), 1);
    const float32x4_t sc = vcombine_f32(sxy, sz1);
    st_f4(dst, vmulq_f32(ld_f4(src), sc));
    st_f4(dst + 16, vmulq_f32(ld_f4(src + 16), sc));
    st_f4(dst + 32, vmulq_f32(ld_f4(src + 32), sc));
}

inline void scale_and_mul34(uint32_t dst, uint32_t src, uint32_t localS, uint32_t b) {
    const float32x2_t sxy = ld_f2(localS + 4);
    const float32x2_t sz1 = vset_lane_f32(1.0f, vdup_n_f32(ldf(localS + 12)), 1);
    const float32x4_t sc = vcombine_f32(sxy, sz1);
    mul34_rows_neon(dst, vmulq_f32(ld_f4(src), sc), vmulq_f32(ld_f4(src + 16), sc), vmulq_f32(ld_f4(src + 32), sc),
                    ld_f4(b), ld_f4(b + 16), ld_f4(b + 32));
}

#elif defined(__x86_64__)

static inline bool host_has_sse41_fma() {
    static const bool ok = __builtin_cpu_supports("sse4.1") && __builtin_cpu_supports("fma");
    return ok;
}

__attribute__((target("sse4.1,fma")))
inline float fma_sse(float a, float b, float c) {
    return _mm_cvtss_f32(_mm_fmadd_ss(_mm_set_ss(a), _mm_set_ss(b), _mm_set_ss(c)));
}

__attribute__((target("sse4.1,fma")))
inline float espresso_sqrt_est_sse(float x) {
    const float y0 = (float)ppc_frsqrte((double)x);
    const float half_x = 0.5f * x;
    const float t = half_x * y0;
    const float diff = -fma_sse(t, y0, -1.5f);
    const float y1 = y0 * diff;
    return x * y1;
}

__attribute__((target("sse4.1,fma")))
inline __m128 ld_f4_sse(uint32_t ea) {
    const __m128i shuf = _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
    return _mm_castsi128_ps(_mm_shuffle_epi8(_mm_loadu_si128((const __m128i*)ppc_ptr(ea)), shuf));
}

__attribute__((target("sse4.1,fma")))
inline void st_f4_sse(uint32_t ea, __m128 v) {
    const __m128i shuf = _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
    _mm_storeu_si128((__m128i*)ppc_ptr(ea), _mm_shuffle_epi8(_mm_castps_si128(v), shuf));
}

__attribute__((target("sse4.1,fma")))
inline __m128 mul34_row_sse(__m128 a, __m128 b0, __m128 b1, __m128 b2, __m128 kZeroOne) {
    __m128 c = _mm_mul_ps(b0, _mm_shuffle_ps(a, a, 0x00));
    c = _mm_fmadd_ps(b1, _mm_shuffle_ps(a, a, 0x55), c);
    c = _mm_fmadd_ps(b2, _mm_shuffle_ps(a, a, 0xAA), c);
    __m128 hi = _mm_fmadd_ps(kZeroOne, _mm_shuffle_ps(a, a, 0xFF), c);
    return _mm_blend_ps(c, hi, 0xC);
}

__attribute__((target("sse4.1,fma")))
inline void mul34_rows_sse(uint32_t dst, __m128 a0, __m128 a1, __m128 a2, __m128 b0, __m128 b1, __m128 b2) {
    const __m128 kZeroOne = _mm_setr_ps(0.0f, 0.0f, 0.0f, 1.0f);
    st_f4_sse(dst, mul34_row_sse(a0, b0, b1, b2, kZeroOne));
    st_f4_sse(dst + 16, mul34_row_sse(a1, b0, b1, b2, kZeroOne));
    st_f4_sse(dst + 32, mul34_row_sse(a2, b0, b1, b2, kZeroOne));
}

__attribute__((target("sse4.1,fma")))
inline void mul34_sse(uint32_t dst, uint32_t a, uint32_t b) {
    mul34_rows_sse(dst, ld_f4_sse(a), ld_f4_sse(a + 16), ld_f4_sse(a + 32), ld_f4_sse(b), ld_f4_sse(b + 16), ld_f4_sse(b + 32));
}

__attribute__((target("sse4.1,fma")))
inline void mul34_scale_trans_sse(uint32_t dst, uint32_t a, uint32_t b, float sx, float sy, float sz) {
    __m128 b0 = ld_f4_sse(b), b1 = ld_f4_sse(b + 16), b2 = ld_f4_sse(b + 32);
    b0 = _mm_mul_ps(b0, _mm_setr_ps(1.0f, 1.0f, 1.0f, sx));
    b1 = _mm_mul_ps(b1, _mm_setr_ps(1.0f, 1.0f, 1.0f, sy));
    b2 = _mm_mul_ps(b2, _mm_setr_ps(1.0f, 1.0f, 1.0f, sz));
    mul34_rows_sse(dst, ld_f4_sse(a), ld_f4_sse(a + 16), ld_f4_sse(a + 32), b0, b1, b2);
}

__attribute__((target("sse4.1,fma")))
inline void scale_cols_sse(uint32_t dst, uint32_t src, uint32_t localS) {
    const __m128 sc = _mm_setr_ps(ldf(localS + 4), ldf(localS + 8), ldf(localS + 12), 1.0f);
    st_f4_sse(dst, _mm_mul_ps(ld_f4_sse(src), sc));
    st_f4_sse(dst + 16, _mm_mul_ps(ld_f4_sse(src + 16), sc));
    st_f4_sse(dst + 32, _mm_mul_ps(ld_f4_sse(src + 32), sc));
}

__attribute__((target("sse4.1,fma")))
inline void scale_and_mul34_sse(uint32_t dst, uint32_t src, uint32_t localS, uint32_t b) {
    const __m128 sc = _mm_setr_ps(ldf(localS + 4), ldf(localS + 8), ldf(localS + 12), 1.0f);
    mul34_rows_sse(dst, _mm_mul_ps(ld_f4_sse(src), sc), _mm_mul_ps(ld_f4_sse(src + 16), sc), _mm_mul_ps(ld_f4_sse(src + 32), sc),
                   ld_f4_sse(b), ld_f4_sse(b + 16), ld_f4_sse(b + 32));
}

__attribute__((target("sse4.1,fma")))
void sphere_xform_sse(uint32_t dst, uint32_t src, uint32_t mtx) {
    alignas(16) float s[4], m0[4], m1[4], m2[4], col2[4];
    const __m128 vs = ld_f4_sse(src);
    const __m128 vm0 = ld_f4_sse(mtx);
    const __m128 vm1 = ld_f4_sse(mtx + 16);
    const __m128 vm2 = ld_f4_sse(mtx + 32);
    _mm_store_ps(s, vs);
    _mm_store_ps(m0, vm0);
    _mm_store_ps(m1, vm1);
    _mm_store_ps(m2, vm2);
    _mm_store_ps(col2, _mm_fmadd_ps(vm2, vm2, _mm_fmadd_ps(vm0, vm0, _mm_mul_ps(vm1, vm1))));

    const float cx = fma_sse(m0[2], s[2], m0[0] * s[0]) + fma_sse(m0[3], 1.0f, m0[1] * s[1]);
    const float cy = fma_sse(m1[2], s[2], m1[0] * s[0]) + fma_sse(m1[3], 1.0f, m1[1] * s[1]);
    const float cz = fma_sse(m2[2], s[2], m2[0] * s[0]) + fma_sse(m2[3], 1.0f, m2[1] * s[1]);
    const float m01 = (col2[0] - col2[1]) >= 0.0f ? col2[0] : col2[1];
    const float maxS2 = (m01 - col2[2]) >= 0.0f ? m01 : col2[2];
    const float scale = (maxS2 == 0.0f) ? 0.0f : espresso_sqrt_est_sse(maxS2);
    st_f4_sse(dst, _mm_setr_ps(cx, cy, cz, s[3] * scale));
}

__attribute__((target("sse4.1,fma")))
uint32_t sphere_frustum_sse(uint32_t frustum, uint32_t sphere, int32_t count) {
    alignas(16) float s[4];
    _mm_store_ps(s, ld_f4_sse(sphere));
    for (int32_t i = 0; i < count; i++) {
        alignas(16) float pl[4];
        _mm_store_ps(pl, ld_f4_sse(frustum + 24u + (uint32_t)i * 16u));
        const float d = fma_sse(pl[2], s[2], pl[0] * s[0] + pl[1] * s[1]) + pl[3];
        if (d > s[3]) return 0;
    }
    return 1;
}

__attribute__((target("sse4.1,fma")))
void box_xform_sse(uint32_t dst, uint32_t src, uint32_t mtx) {
    const float sx = ldf(src), sy = ldf(src + 4), sz = ldf(src + 8);
    const float hx = ldf(src + 12), hy = ldf(src + 16), hz = ldf(src + 20);
    alignas(16) float m0[4], m1[4], m2[4];
    const __m128 vm0 = ld_f4_sse(mtx);
    const __m128 vm1 = ld_f4_sse(mtx + 16);
    const __m128 vm2 = ld_f4_sse(mtx + 32);
    _mm_store_ps(m0, vm0);
    _mm_store_ps(m1, vm1);
    _mm_store_ps(m2, vm2);

    const __m128 signMask = _mm_castsi128_ps(_mm_set1_epi32(0x7FFFFFFF));
    alignas(16) float a0[4], a1[4], a2[4];
    _mm_store_ps(a0, _mm_and_ps(vm0, signMask));
    _mm_store_ps(a1, _mm_and_ps(vm1, signMask));
    _mm_store_ps(a2, _mm_and_ps(vm2, signMask));

    const float cx = fma_sse(m0[2], sz, m0[0] * sx) + fma_sse(m0[3], 1.0f, m0[1] * sy);
    const float cy = fma_sse(m1[2], sz, m1[0] * sx) + fma_sse(m1[3], 1.0f, m1[1] * sy);
    const float cz = fma_sse(m2[2], sz, m2[0] * sx) + fma_sse(m2[3], 1.0f, m2[1] * sy);

    const float ex = fma_sse(a0[2], hz, fma_sse(a0[1], hy, a0[0] * hx));
    const float ey = fma_sse(a1[2], hz, fma_sse(a1[1], hy, a1[0] * hx));
    const float ez = fma_sse(a2[2], hz, fma_sse(a2[1], hy, a2[0] * hx));

    stf(dst, cx - ex);
    stf(dst + 4, cy - ey);
    stf(dst + 8, cz - ez);
    stf(dst + 12, cx + ex);
    stf(dst + 16, cy + ey);
    stf(dst + 20, cz + ez);
}

__attribute__((target("sse4.1,fma")))
void sphere_merge_sse(uint32_t dst, uint32_t s0, uint32_t s1) {
    alignas(16) float a[4], b[4], d[4];
    const __m128 va = ld_f4_sse(s0), vb = ld_f4_sse(s1);
    _mm_store_ps(a, va);
    _mm_store_ps(b, vb);
    _mm_store_ps(d, _mm_sub_ps(vb, va));
    const float dr2 = d[3] * d[3];
    static constexpr float kEps = 9.999999747378752e-05f;
    const float thresh = (dr2 - kEps) >= 0.0f ? dr2 : kEps;
    const float d2 = fma_sse(d[2], d[2], d[0] * d[0] + d[1] * d[1]);
    if (d2 < thresh) {
        const uint32_t pick = (a[3] > b[3]) ? s0 : s1;
        if (dst != pick) memmove(ppc_ptr(dst), ppc_ptr(pick), 16);
        return;
    }
    const float dist = espresso_sqrt_est_sse(d2);
    const float nr = 0.5f * ((a[3] + b[3]) + dist);
    const float t = (nr - a[3]) / dist;
    st_f4_sse(dst, _mm_setr_ps(a[0] + d[0] * t, a[1] + d[1] * t, fma_sse(d[2], t, a[2]), nr));
}

__attribute__((target("sse4.1,fma")))
uint32_t box_frustum_sse(uint32_t frustum, float bmin_x, float bmin_y, float bmin_z,
                         float bmax_x, float bmax_y, float bmax_z, int32_t count) {
    const __m128 bmin = _mm_setr_ps(bmin_x, bmin_y, bmin_z, 0.0f);
    const __m128 bmax = _mm_setr_ps(bmax_x, bmax_y, bmax_z, 0.0f);
    const __m128 zero = _mm_setzero_ps();
    for (int32_t i = 0; i < count; i++) {
        const __m128 pl = ld_f4_sse(frustum + 24u + (uint32_t)i * 16u);
        const __m128 q = _mm_blendv_ps(bmax, bmin, _mm_cmpge_ps(pl, zero));
        alignas(16) float p[4], qv[4];
        _mm_store_ps(p, pl);
        _mm_store_ps(qv, q);
        const float d = fma_sse(p[2], qv[2], p[0] * qv[0] + p[1] * qv[1]) + p[3];
        if (d > 0.0f) return 0;
    }
    return 1;
}

__attribute__((target("sse4.1,fma")))
void point_aabb_sse(uint32_t outMin, uint32_t outMax, uint32_t pts, int32_t count) {
    __m128 mn = _mm_setr_ps(ldf(pts), ldf(pts + 4), ldf(pts + 8), 0.0f);
    __m128 mx = mn;
    for (int32_t i = 1; i < count; i++) {
        const uint32_t p = pts + (uint32_t)i * 12u;
        const __m128 v = _mm_setr_ps(ldf(p), ldf(p + 4), ldf(p + 8), 0.0f);
        mn = _mm_blendv_ps(mn, v, _mm_cmplt_ps(v, mn));
        mx = _mm_blendv_ps(mx, v, _mm_cmplt_ps(mx, v));
    }
    alignas(16) float lo[4], hi[4];
    _mm_store_ps(lo, mn);
    _mm_store_ps(hi, mx);
    stf(outMin, lo[0]);
    stf(outMin + 4, lo[1]);
    stf(outMin + 8, lo[2]);
    stf(outMax, hi[0]);
    stf(outMax + 4, hi[1]);
    stf(outMax + 8, hi[2]);
}

__attribute__((target("sse4.1,fma")))
void bone_mtx_1_sse(uint32_t skel, uint32_t rootMtx, uint32_t boneTable, uint32_t localBase, uint32_t worldBase, uint32_t boneCount) {
    st16(skel + 4, (uint16_t)(ld16(skel + 4) | 4u));
    const uint32_t f0 = ld32(localBase);
    if ((f0 & 0x0C000000u) == 0x0C000000u) copy34(worldBase, rootMtx);
    else mul34_sse(worldBase, rootMtx, localBase + 16u);
    st32(localBase, (f0 & 0x0FFFFFFFu) | ((f0 << 4) & 0x30000000u));

    for (uint32_t i = 1; i < boneCount; i++) {
        const uint32_t entry = boneTable + i * 64u;
        const uint32_t bIdx = ld16(entry + 4);
        const uint32_t pIdx = ld16(entry + 6);
        const uint32_t localB = localBase + bIdx * 64u;
        const uint32_t localP = localBase + pIdx * 64u;
        uint32_t fb = ld32(localB);
        uint32_t fp = ld32(localP);
        fb = (fb & 0x0FFFFFFFu) | ((fp & (fb << 4)) & 0xF0000000u);
        st32(localB, fb);
        fp = ld32(localP);
        const uint32_t worldB = worldBase + bIdx * 48u;
        const uint32_t worldP = worldBase + pIdx * 48u;
        if ((fp & 0x03000000u) == 0x03000000u) {
            if ((fb & 0x0C000000u) == 0x0C000000u) copy34(worldB, worldP);
            else mul34_sse(worldB, worldP, localB + 16u);
        } else {
            if ((fb & 0x0C000000u) == 0x0C000000u) scale_cols_sse(worldB, worldP, localP);
            else scale_and_mul34_sse(worldB, worldP, localP, localB + 16u);
        }
    }
    for (uint32_t i = 0; i < boneCount; i++) {
        const uint32_t localI = localBase + i * 64u;
        if ((ld32(localI) & 0x03000000u) != 0x03000000u) {
            const uint32_t worldI = worldBase + i * 48u;
            scale_cols_sse(worldI, worldI, localI);
        }
    }
}

__attribute__((target("sse4.1,fma")))
void bone_mtx_2_sse(uint32_t skel, uint32_t rootMtx, uint32_t boneTable, uint32_t localBase, uint32_t worldBase, uint32_t boneCount) {
    st16(skel + 4, (uint16_t)(ld16(skel + 4) | 4u));
    const uint32_t f0 = ld32(localBase);
    if ((f0 & 0x0C000000u) == 0x0C000000u) copy34(worldBase, rootMtx);
    else mul34_sse(worldBase, rootMtx, localBase + 16u);
    st32(localBase, (f0 & 0x0FFFFFFFu) | ((f0 << 4) & 0x30000000u));

    for (uint32_t i = 1; i < boneCount; i++) {
        const uint32_t entry = boneTable + i * 64u;
        const uint32_t bIdx = ld16(entry + 4);
        const uint32_t pIdx = ld16(entry + 6);
        const uint32_t localB = localBase + bIdx * 64u;
        const uint32_t localP = localBase + pIdx * 64u;
        uint32_t fb = ld32(localB);
        uint32_t fp = ld32(localP);
        fb = (fb & 0x0FFFFFFFu) | ((fp & (fb << 4)) & 0xF0000000u);
        st32(localB, fb);
        fp = ld32(localP);
        const uint32_t worldB = worldBase + bIdx * 48u;
        const uint32_t worldP = worldBase + pIdx * 48u;
        if ((fb & 0x0C000000u) == 0x0C000000u) {
            if ((fb & 0x00800000u) != 0 || (fp & 0x03000000u) == 0x03000000u) copy34(worldB, worldP);
            else scale_cols_sse(worldB, worldP, localP);
        } else if ((fp & 0x03000000u) == 0x03000000u) {
            mul34_sse(worldB, worldP, localB + 16u);
        } else if ((fb & 0x00800000u) != 0) {
            mul34_scale_trans_sse(worldB, worldP, localB + 16u, ldf(localP + 4), ldf(localP + 8), ldf(localP + 12));
        } else {
            scale_and_mul34_sse(worldB, worldP, localP, localB + 16u);
        }
    }
    for (uint32_t i = 0; i < boneCount; i++) {
        const uint32_t localI = localBase + i * 64u;
        if ((ld32(localI) & 0x03000000u) != 0x03000000u) {
            const uint32_t worldI = worldBase + i * 48u;
            scale_cols_sse(worldI, worldI, localI);
        }
    }
}

#endif

}

extern "C" uint32_t hook_0269BC08(Cpu* c) {
    const uint32_t dst = c->r[3], src = c->r[4], mtx = c->r[5];
    if (c->preempt || !in_guest(dst, 16) || !in_guest(src, 16) || !in_guest(mtx, 48) ||
        !apart(dst, mtx, 16, 48) || (dst != src && !apart(dst, src, 16, 16)))
        return 0;

#if defined(__aarch64__)
    const float32x4_t s = ld_f4(src);
    const float32x4_t m0 = ld_f4(mtx);
    const float32x4_t m1 = ld_f4(mtx + 16);
    const float32x4_t m2 = ld_f4(mtx + 32);

    const float32x2_t sxy = vget_low_f32(s);
    const float32x2_t sz1 = vset_lane_f32(1.0f, vget_high_f32(s), 1);

    const float32x2_t p0 = vfma_f32(vmul_f32(vget_low_f32(m0), sxy), vget_high_f32(m0), sz1);
    const float32x2_t p1 = vfma_f32(vmul_f32(vget_low_f32(m1), sxy), vget_high_f32(m1), sz1);
    const float32x2_t p2 = vfma_f32(vmul_f32(vget_low_f32(m2), sxy), vget_high_f32(m2), sz1);

    const float cx = vget_lane_f32(p0, 0) + vget_lane_f32(p0, 1);
    const float cy = vget_lane_f32(p1, 0) + vget_lane_f32(p1, 1);
    const float cz = vget_lane_f32(p2, 0) + vget_lane_f32(p2, 1);

    const float32x4_t col2 = vfmaq_f32(vfmaq_f32(vmulq_f32(m1, m1), m0, m0), m2, m2);
    const float sx2 = vgetq_lane_f32(col2, 0);
    const float sy2 = vgetq_lane_f32(col2, 1);
    const float sz2 = vgetq_lane_f32(col2, 2);
    const float sr = vgetq_lane_f32(s, 3);

    const float m01 = (sx2 - sy2) >= 0.0f ? sx2 : sy2;
    const float maxS2 = (m01 - sz2) >= 0.0f ? m01 : sz2;
    const float scale = (maxS2 == 0.0f) ? 0.0f : espresso_sqrt_est(maxS2);
    const float out[4] = {cx, cy, cz, sr * scale};
    st_f4(dst, vld1q_f32(out));
    return 1;
#elif defined(__x86_64__)
    if (!host_has_sse41_fma()) return 0;
    sphere_xform_sse(dst, src, mtx);
    return 1;
#else
    return 0;
#endif
}

extern "C" uint32_t hook_0269C92C(Cpu* c) {
    if (c->preempt) return 0;
    const uint32_t frustum = c->r[3], sphere = c->r[4];
    if (!in_guest(frustum, 124) || !in_guest(sphere, 16)) return 0;
    const int32_t count = (int32_t)ld32(frustum + 120);
    if (count <= 0) {
        c->r[3] = 1;
        return 1;
    }
    if ((uint64_t)count * 16ull > 0x10000000ull || !in_guest(frustum + 24u, (uint32_t)count * 16u)) return 0;
#if defined(__aarch64__)
    const float32x4_t s = ld_f4(sphere);
    const float32x2_t sxy = vget_low_f32(s);
    const float sz = vgetq_lane_f32(s, 2);
    const float sr = vgetq_lane_f32(s, 3);
    for (int32_t i = 0; i < count; i++) {
        const float32x4_t pl = ld_f4(frustum + 24u + (uint32_t)i * 16u);
        const float32x2_t xy = vmul_f32(vget_low_f32(pl), sxy);
        const float d = std::fmaf(vgetq_lane_f32(pl, 2), sz, vget_lane_f32(xy, 0) + vget_lane_f32(xy, 1)) + vgetq_lane_f32(pl, 3);
        if (d > sr) {
            c->r[3] = 0;
            return 1;
        }
    }
    c->r[3] = 1;
    return 1;
#elif defined(__x86_64__)
    if (!host_has_sse41_fma()) return 0;
    c->r[3] = sphere_frustum_sse(frustum, sphere, count);
    return 1;
#else
    return 0;
#endif
}

extern "C" uint32_t hook_0269BF24(Cpu* c) {
    if (c->preempt) return 0;
    const uint32_t dst = c->r[3], src = c->r[4], mtx = c->r[5];
    if (!in_guest(dst, 24) || !in_guest(src, 24) || !in_guest(mtx, 48)) return 0;

#if defined(__aarch64__)
    const float32x2_t cxy = ld_f2(src);
    const float32x2_t cz1 = vset_lane_f32(1.0f, vdup_n_f32(ldf(src + 8)), 1);
    const float hx = ldf(src + 12), hy = ldf(src + 16), hz = ldf(src + 20);
    const float32x4_t m0 = ld_f4(mtx);
    const float32x4_t m1 = ld_f4(mtx + 16);
    const float32x4_t m2 = ld_f4(mtx + 32);

    const float32x2_t p0 = vfma_f32(vmul_f32(vget_low_f32(m0), cxy), vget_high_f32(m0), cz1);
    const float32x2_t p1 = vfma_f32(vmul_f32(vget_low_f32(m1), cxy), vget_high_f32(m1), cz1);
    const float32x2_t p2 = vfma_f32(vmul_f32(vget_low_f32(m2), cxy), vget_high_f32(m2), cz1);

    const float32x4_t a0 = vabsq_f32(m0);
    const float32x4_t a1 = vabsq_f32(m1);
    const float32x4_t a2 = vabsq_f32(m2);

    const float32x2_t col0 = {vgetq_lane_f32(a0, 0), vgetq_lane_f32(a1, 0)};
    const float32x2_t col1 = {vgetq_lane_f32(a0, 1), vgetq_lane_f32(a1, 1)};
    const float32x2_t col2 = {vgetq_lane_f32(a0, 2), vgetq_lane_f32(a1, 2)};

    const float32x2_t exy = vfma_n_f32(vfma_n_f32(vmul_n_f32(col0, hx), col1, hy), col2, hz);
    const float ez = std::fmaf(vgetq_lane_f32(a2, 2), hz, std::fmaf(vgetq_lane_f32(a2, 1), hy, vgetq_lane_f32(a2, 0) * hx));

    const float32x2_t center_xy = {vget_lane_f32(p0, 0) + vget_lane_f32(p0, 1),
                                   vget_lane_f32(p1, 0) + vget_lane_f32(p1, 1)};
    const float center_z = vget_lane_f32(p2, 0) + vget_lane_f32(p2, 1);

    st_f2(dst, vsub_f32(center_xy, exy));
    stf(dst + 8, center_z - ez);
    st_f2(dst + 12, vadd_f32(center_xy, exy));
    stf(dst + 20, center_z + ez);
    return 1;
#elif defined(__x86_64__)
    if (!host_has_sse41_fma()) return 0;
    box_xform_sse(dst, src, mtx);
    return 1;
#else
    return 0;
#endif
}

extern "C" uint32_t hook_0269BD08(Cpu* c) {
    const uint32_t dst = c->r[3], s0 = c->r[4], s1 = c->r[5];
    if (c->preempt || !in_guest(dst, 16) || !in_guest(s0, 16) || !in_guest(s1, 16) ||
        (dst != s0 && !apart(dst, s0, 16, 16)) || (dst != s1 && !apart(dst, s1, 16, 16)))
        return 0;

#if defined(__aarch64__)
    const float32x4_t a = ld_f4(s0);
    const float32x4_t b = ld_f4(s1);
    const float32x4_t diff = vsubq_f32(b, a);
    const float32x4_t sq = vmulq_f32(diff, diff);
    const float dr2 = vgetq_lane_f32(sq, 3);
    static constexpr float kEps = 9.999999747378752e-05f;
    const float thresh = (dr2 - kEps) >= 0.0f ? dr2 : kEps;
    const float d2 = std::fmaf(vgetq_lane_f32(diff, 2), vgetq_lane_f32(diff, 2), vgetq_lane_f32(sq, 0) + vgetq_lane_f32(sq, 1));
    const float r0 = vgetq_lane_f32(a, 3), r1 = vgetq_lane_f32(b, 3);
    if (d2 < thresh) {
        const uint32_t pick = (r0 > r1) ? s0 : s1;
        if (dst != pick) memmove(ppc_ptr(dst), ppc_ptr(pick), 16);
        return 1;
    }
    const float d = espresso_sqrt_est(d2);
    const float nr = 0.5f * ((r0 + r1) + d);
    const float t = (nr - r0) / d;
    const float32x2_t xy = vadd_f32(vget_low_f32(a), vmul_n_f32(vget_low_f32(diff), t));
    const float z = std::fmaf(vgetq_lane_f32(diff, 2), t, vgetq_lane_f32(a, 2));
    st_f2(dst, xy);
    stf(dst + 8, z);
    stf(dst + 12, nr);
    return 1;
#elif defined(__x86_64__)
    if (!host_has_sse41_fma()) return 0;
    sphere_merge_sse(dst, s0, s1);
    return 1;
#else
    return 0;
#endif
}

extern "C" uint32_t hook_0269C994(Cpu* c) {
    if (c->preempt) return 0;
    const uint32_t frustum = c->r[3], box = c->r[4];
    if (!in_guest(frustum, 128) || !in_guest(box, 24)) return 0;
    const float bmin_x = ldf(box), bmin_y = ldf(box + 4), bmin_z = ldf(box + 8);
    const float bmax_x = ldf(box + 12), bmax_y = ldf(box + 16), bmax_z = ldf(box + 20);
    if (ld32(frustum + 124) != 0) {
        if (ldf(frustum) > bmax_x || bmin_x > ldf(frustum + 12) ||
            ldf(frustum + 4) > bmax_y || bmin_y > ldf(frustum + 16) ||
            ldf(frustum + 8) > bmax_z || bmin_z > ldf(frustum + 20)) {
            c->r[3] = 0;
            return 1;
        }
    }
    const int32_t count = (int32_t)ld32(frustum + 120);
    if (count <= 0) {
        c->r[3] = 1;
        return 1;
    }
    if ((uint64_t)count * 16ull > 0x10000000ull || !in_guest(frustum + 24u, (uint32_t)count * 16u)) return 0;
#if defined(__aarch64__)
    const float32x2_t bmin_xy = {bmin_x, bmin_y};
    const float32x2_t bmax_xy = {bmax_x, bmax_y};
    const float32x2_t zero2 = vdup_n_f32(0.0f);
    for (int32_t i = 0; i < count; i++) {
        const float32x4_t pl = ld_f4(frustum + 24u + (uint32_t)i * 16u);
        const float32x2_t pxy = vget_low_f32(pl);
        const float pz = vgetq_lane_f32(pl, 2);
        const float pd = vgetq_lane_f32(pl, 3);
        const float32x2_t qxy = vbsl_f32(vcge_f32(pxy, zero2), bmin_xy, bmax_xy);
        const float qz = (pz >= 0.0f) ? bmin_z : bmax_z;
        const float32x2_t prod = vmul_f32(pxy, qxy);
        const float d = std::fmaf(pz, qz, vget_lane_f32(prod, 0) + vget_lane_f32(prod, 1)) + pd;
        if (d > 0.0f) {
            c->r[3] = 0;
            return 1;
        }
    }
    c->r[3] = 1;
    return 1;
#elif defined(__x86_64__)
    if (!host_has_sse41_fma()) return 0;
    c->r[3] = box_frustum_sse(frustum, bmin_x, bmin_y, bmin_z, bmax_x, bmax_y, bmax_z, count);
    return 1;
#else
    return 0;
#endif
}

extern "C" uint32_t hook_023B824C(Cpu* c) {
    if (c->preempt) return 0;
    const uint32_t outMin = c->r[3], outMax = c->r[4], pts = c->r[5];
    const int32_t count = (int32_t)c->r[6];
    if (count <= 0) return 1;
    const uint32_t bytes = (uint32_t)count * 12u;
    if ((uint64_t)count * 12ull > 0x10000000ull || !in_guest(outMin, 12) || !in_guest(outMax, 12) || !in_guest(pts, bytes) ||
        !apart(outMin, outMax, 12, 12) || !apart(outMin, pts, 12, bytes) || !apart(outMax, pts, 12, bytes))
        return 0;

#if defined(__aarch64__)
    float32x2_t mnxy = ld_f2(pts), mxxy = mnxy;
    float mnz = ldf(pts + 8), mxz = mnz;
    for (int32_t i = 1; i < count; i++) {
        const uint32_t p = pts + (uint32_t)i * 12u;
        const float32x2_t xy = ld_f2(p);
        const float z = ldf(p + 8);
        mnxy = vbsl_f32(vclt_f32(xy, mnxy), xy, mnxy);
        mxxy = vbsl_f32(vclt_f32(mxxy, xy), xy, mxxy);
        if (z < mnz) mnz = z;
        if (mxz < z) mxz = z;
    }
    st_f2(outMin, mnxy);
    stf(outMin + 8, mnz);
    st_f2(outMax, mxxy);
    stf(outMax + 8, mxz);
    return 1;
#elif defined(__x86_64__)
    if (!host_has_sse41_fma()) return 0;
    point_aabb_sse(outMin, outMax, pts, count);
    return 1;
#else
    return 0;
#endif
}

extern "C" uint32_t hook_026A70A8(Cpu* c) {
    if (c->preempt) return 0;
    const uint32_t skel = c->r[3], rootMtx = c->r[4];
    if (!in_guest(skel, 48)) return 0;
    const uint32_t boneTable = ld32(skel + 8);
    const uint32_t localBase = ld32(skel + 12);
    const uint32_t worldBase = ld32(skel + 16);
    const uint32_t boneCount = ld16(skel + 44);
    if (!bone_buffers_safe(skel, rootMtx, boneTable, localBase, worldBase, boneCount)) return 0;

#if defined(__aarch64__)
    st16(skel + 4, (uint16_t)(ld16(skel + 4) | 4u));
    const uint32_t f0 = ld32(localBase);
    if ((f0 & 0x0C000000u) == 0x0C000000u) copy34(worldBase, rootMtx);
    else mul34(worldBase, rootMtx, localBase + 16u);
    st32(localBase, (f0 & 0x0FFFFFFFu) | ((f0 << 4) & 0x30000000u));

    for (uint32_t i = 1; i < boneCount; i++) {
        const uint32_t entry = boneTable + i * 64u;
        const uint32_t bIdx = ld16(entry + 4);
        const uint32_t pIdx = ld16(entry + 6);
        const uint32_t localB = localBase + bIdx * 64u;
        const uint32_t localP = localBase + pIdx * 64u;
        uint32_t fb = ld32(localB);
        uint32_t fp = ld32(localP);
        fb = (fb & 0x0FFFFFFFu) | ((fp & (fb << 4)) & 0xF0000000u);
        st32(localB, fb);
        fp = ld32(localP);
        const uint32_t worldB = worldBase + bIdx * 48u;
        const uint32_t worldP = worldBase + pIdx * 48u;
        if ((fp & 0x03000000u) == 0x03000000u) {
            if ((fb & 0x0C000000u) == 0x0C000000u) copy34(worldB, worldP);
            else mul34(worldB, worldP, localB + 16u);
        } else {
            if ((fb & 0x0C000000u) == 0x0C000000u) scale_cols(worldB, worldP, localP);
            else scale_and_mul34(worldB, worldP, localP, localB + 16u);
        }
    }
    for (uint32_t i = 0; i < boneCount; i++) {
        const uint32_t localI = localBase + i * 64u;
        if ((ld32(localI) & 0x03000000u) != 0x03000000u) {
            const uint32_t worldI = worldBase + i * 48u;
            scale_cols(worldI, worldI, localI);
        }
    }
    return 1;
#elif defined(__x86_64__)
    if (!host_has_sse41_fma()) return 0;
    bone_mtx_1_sse(skel, rootMtx, boneTable, localBase, worldBase, boneCount);
    return 1;
#else
    return 0;
#endif
}

extern "C" uint32_t hook_026A7570(Cpu* c) {
    if (c->preempt) return 0;
    const uint32_t skel = c->r[3], rootMtx = c->r[4];
    if (!in_guest(skel, 48)) return 0;
    const uint32_t boneTable = ld32(skel + 8);
    const uint32_t localBase = ld32(skel + 12);
    const uint32_t worldBase = ld32(skel + 16);
    const uint32_t boneCount = ld16(skel + 44);
    if (!bone_buffers_safe(skel, rootMtx, boneTable, localBase, worldBase, boneCount)) return 0;

#if defined(__aarch64__)
    st16(skel + 4, (uint16_t)(ld16(skel + 4) | 4u));
    const uint32_t f0 = ld32(localBase);
    if ((f0 & 0x0C000000u) == 0x0C000000u) copy34(worldBase, rootMtx);
    else mul34(worldBase, rootMtx, localBase + 16u);
    st32(localBase, (f0 & 0x0FFFFFFFu) | ((f0 << 4) & 0x30000000u));

    for (uint32_t i = 1; i < boneCount; i++) {
        const uint32_t entry = boneTable + i * 64u;
        const uint32_t bIdx = ld16(entry + 4);
        const uint32_t pIdx = ld16(entry + 6);
        const uint32_t localB = localBase + bIdx * 64u;
        const uint32_t localP = localBase + pIdx * 64u;
        uint32_t fb = ld32(localB);
        uint32_t fp = ld32(localP);
        fb = (fb & 0x0FFFFFFFu) | ((fp & (fb << 4)) & 0xF0000000u);
        st32(localB, fb);
        fp = ld32(localP);
        const uint32_t worldB = worldBase + bIdx * 48u;
        const uint32_t worldP = worldBase + pIdx * 48u;
        if ((fb & 0x0C000000u) == 0x0C000000u) {
            if ((fb & 0x00800000u) != 0 || (fp & 0x03000000u) == 0x03000000u) copy34(worldB, worldP);
            else scale_cols(worldB, worldP, localP);
        } else if ((fp & 0x03000000u) == 0x03000000u) {
            mul34(worldB, worldP, localB + 16u);
        } else if ((fb & 0x00800000u) != 0) {
            mul34_scale_trans(worldB, worldP, localB + 16u, ldf(localP + 4), ldf(localP + 8), ldf(localP + 12));
        } else {
            scale_and_mul34(worldB, worldP, localP, localB + 16u);
        }
    }
    for (uint32_t i = 0; i < boneCount; i++) {
        const uint32_t localI = localBase + i * 64u;
        if ((ld32(localI) & 0x03000000u) != 0x03000000u) {
            const uint32_t worldI = worldBase + i * 48u;
            scale_cols(worldI, worldI, localI);
        }
    }
    return 1;
#elif defined(__x86_64__)
    if (!host_has_sse41_fma()) return 0;
    bone_mtx_2_sse(skel, rootMtx, boneTable, localBase, worldBase, boneCount);
    return 1;
#else
    return 0;
#endif
}

#if defined(__x86_64__)
__attribute__((target("sse4.1,fma")))
static inline float sqrtf_sse(float x) {
    const double xd = (double)x;
    const double y0 = ppc_frsqrte(xd);
    const float t = (float)(y0 * (double)(x * 0.5f));
    const float diff = (float)(-_mm_cvtsd_f64(_mm_fmadd_sd(_mm_set_sd(y0), _mm_set_sd((double)t), _mm_set_sd(-1.5))));
    const float y1 = (float)(y0 * (double)diff);
    float s = x * y1;
    const float s_next = u32_as_f32(f32_as_u32(s) + 1u);
    if (s * s_next < x) s = s_next;
    return s;
}

__attribute__((target("sse4.1,fma")))
static bool proj_point_sse(uint32_t p, uint32_t m) {
    const float x = ldf(p), y = ldf(p + 4), z = ldf(p + 8);
    const __m128 xyxy = _mm_setr_ps(x, y, x, y);
    const __m128 z1z1 = _mm_setr_ps(z, 1.0f, z, 1.0f);
    const __m128 r0 = ld_f4_sse(m);
    const __m128 r1 = ld_f4_sse(m + 16);
    const __m128 r2 = ld_f4_sse(m + 32);
    const __m128 r3 = ld_f4_sse(m + 48);
    const __m128 s01 = _mm_fmadd_ps(_mm_movehl_ps(r1, r0), z1z1, _mm_mul_ps(_mm_movelh_ps(r0, r1), xyxy));
    const __m128 s23 = _mm_fmadd_ps(_mm_movehl_ps(r3, r2), z1z1, _mm_mul_ps(_mm_movelh_ps(r2, r3), xyxy));
    const __m128 sums = _mm_hadd_ps(s01, s23);
    float out[4];
    _mm_storeu_ps(out, sums);
    if (!std::isfinite(out[0]) || !std::isfinite(out[1]) || !std::isfinite(out[2]) || !std::isfinite(out[3]) || out[3] == 0.0f) return false;
    const float invW = 1.0f / out[3];
    const float nx = out[0] * invW, ny = out[1] * invW, nz = out[2] * invW;
    if (!std::isfinite(nx) || !std::isfinite(ny) || !std::isfinite(nz)) return false;
    stf(p, nx);
    stf(p + 4, ny);
    stf(p + 8, nz);
    return true;
}

__attribute__((target("sse4.1,fma")))
static inline void bone_trig_sse(float a, __m128d vInvPi, __m128d vBias, float& s_out, float& c_out) {
    constexpr float kScale = 5.960464477539063e-08f;
    constexpr uint32_t kLut = 0x1009EFECu;
    const double d = _mm_cvtsd_f64(_mm_fmadd_sd(_mm_set_sd((double)a), vInvPi, vBias));
    uint64_t du;
    memcpy(&du, &d, 8);
    const uint32_t lo = (uint32_t)du;
    const float frac = (float)(lo & 0x00FFFFFFu) * kScale;
    const __m128 e = ld_f4_sse(kLut + ((lo >> 24) & 0xFFu) * 16u);
    float ef[4];
    _mm_storeu_ps(ef, e);
    s_out = _mm_cvtss_f32(_mm_fmadd_ss(_mm_set_ss(ef[2]), _mm_set_ss(frac), _mm_set_ss(ef[0])));
    c_out = _mm_cvtss_f32(_mm_fmadd_ss(_mm_set_ss(ef[3]), _mm_set_ss(frac), _mm_set_ss(ef[1])));
}

__attribute__((target("sse4.1,fma")))
static void bone_euler_sse(uint32_t localBase, uint32_t srcBase, uint32_t mapPtr, uint32_t count) {
    constexpr double kBias = 3145728.0;
    constexpr double kInvPi = 0.3183098861837907;
    const __m128d vInvPi = _mm_set_sd(kInvPi);
    const __m128d vBias = _mm_set_sd(kBias);
    for (uint32_t i = 0; i < count; i++) {
        const uint32_t idxRaw = ld32(mapPtr + i * 4u);
        if ((int32_t)idxRaw < 0) continue;
        const uint32_t src = srcBase + i * 48u;
        const uint32_t dst = localBase + (idxRaw & 0x7FFFu) * 64u;
        const uint32_t sFlags = ld32(src);
        st32(dst, (ld32(dst) & ~0x0F800000u) | (sFlags & 0x0F800000u));
        memcpy(ppc_ptr(dst + 4u), ppc_ptr(src + 4u), 12);
        st32(dst + 0x1Cu, ld32(src + 0x10u));
        st32(dst + 0x2Cu, ld32(src + 0x14u));
        st32(dst + 0x3Cu, ld32(src + 0x18u));
        float sx, cx, sy, cy, sz, cz;
        bone_trig_sse(ldf(src + 0x20u), vInvPi, vBias, sx, cx);
        bone_trig_sse(ldf(src + 0x24u), vInvPi, vBias, sy, cy);
        bone_trig_sse(ldf(src + 0x28u), vInvPi, vBias, sz, cz);
        const float sx_sy = sx * sy, cx_cz = cx * cz, cx_sz = cx * sz;
        const float sx_sz = sx * sz, sx_cz = sx * cz;
        stf(dst + 0x10u, cy * cz);
        stf(dst + 0x14u, _mm_cvtss_f32(_mm_fmsub_ss(_mm_set_ss(sx_sy), _mm_set_ss(cz), _mm_set_ss(cx_sz))));
        stf(dst + 0x18u, _mm_cvtss_f32(_mm_fmadd_ss(_mm_set_ss(cx_cz), _mm_set_ss(sy), _mm_set_ss(sx_sz))));
        stf(dst + 0x20u, cy * sz);
        stf(dst + 0x24u, _mm_cvtss_f32(_mm_fmadd_ss(_mm_set_ss(sx_sy), _mm_set_ss(sz), _mm_set_ss(cx_cz))));
        stf(dst + 0x28u, _mm_cvtss_f32(_mm_fmsub_ss(_mm_set_ss(cx_sz), _mm_set_ss(sy), _mm_set_ss(sx_cz))));
        stf(dst + 0x30u, -sy);
        stf(dst + 0x34u, sx * cy);
        stf(dst + 0x38u, cx * cy);
    }
}
#endif

extern "C" uint32_t hook_0274C924(Cpu* c) {
    if (c->preempt || !in_guest(c->r[1], 8)) return 0;
    const float x = (float)c->f[1].ps0;
    const uint32_t u = f32_as_u32(x);
    if ((u & 0x7FFFFFFFu) == 0u) {
        st32(c->r[1] + 4u, c->lr);
        c->f[1].ps0 = c->f[1].ps1 = 0.0;
        return 1;
    }
    if (u < 0x01000000u || u >= 0x7F000000u) return 0;
#if defined(__aarch64__)
    const double xd = (double)x;
    const double y0 = ppc_frsqrte(xd);
    const float t = (float)(y0 * (double)(x * 0.5f));
    const float diff = (float)(-std::fma(y0, (double)t, -1.5));
    const float y1 = (float)(y0 * (double)diff);
    float s = x * y1;
    const float s_next = u32_as_f32(f32_as_u32(s) + 1u);
    if (s * s_next < x) s = s_next;
    st32(c->r[1] + 4u, c->lr);
    c->f[1].ps0 = c->f[1].ps1 = (double)s;
    return 1;
#elif defined(__x86_64__)
    if (!host_has_sse41_fma()) return 0;
    const float s = sqrtf_sse(x);
    st32(c->r[1] + 4u, c->lr);
    c->f[1].ps0 = c->f[1].ps1 = (double)s;
    return 1;
#else
    return 0;
#endif
}

extern "C" uint32_t hook_023B66FC(Cpu* c) {
    if (c->preempt) return 0;
    const uint32_t p = c->r[3], m = c->r[4];
    if (!in_guest(p, 12) || !in_guest(m, 64)) return 0;
#if defined(__aarch64__)
    const float x = ldf(p), y = ldf(p + 4), z = ldf(p + 8);
    const float xyArr[4] = {x, y, x, y};
    const float z1Arr[4] = {z, 1.0f, z, 1.0f};
    const float32x4_t xyxy = vld1q_f32(xyArr);
    const float32x4_t z1z1 = vld1q_f32(z1Arr);
    const float32x4_t r0 = ld_f4(m);
    const float32x4_t r1 = ld_f4(m + 16);
    const float32x4_t r2 = ld_f4(m + 32);
    const float32x4_t r3 = ld_f4(m + 48);
    const float32x4_t lo01 = vcombine_f32(vget_low_f32(r0), vget_low_f32(r1));
    const float32x4_t hi01 = vcombine_f32(vget_high_f32(r0), vget_high_f32(r1));
    const float32x4_t s01 = vfmaq_f32(vmulq_f32(lo01, xyxy), hi01, z1z1);
    const float32x4_t lo23 = vcombine_f32(vget_low_f32(r2), vget_low_f32(r3));
    const float32x4_t hi23 = vcombine_f32(vget_high_f32(r2), vget_high_f32(r3));
    const float32x4_t s23 = vfmaq_f32(vmulq_f32(lo23, xyxy), hi23, z1z1);
    const float32x4_t sums = vpaddq_f32(s01, s23);
    float out[4];
    vst1q_f32(out, sums);
    if (!std::isfinite(out[0]) || !std::isfinite(out[1]) || !std::isfinite(out[2]) || !std::isfinite(out[3]) || out[3] == 0.0f) return 0;
    const float invW = 1.0f / out[3];
    const float nx = out[0] * invW, ny = out[1] * invW, nz = out[2] * invW;
    if (!std::isfinite(nx) || !std::isfinite(ny) || !std::isfinite(nz)) return 0;
    stf(p, nx);
    stf(p + 4, ny);
    stf(p + 8, nz);
    return 1;
#elif defined(__x86_64__)
    if (!host_has_sse41_fma()) return 0;
    return proj_point_sse(p, m) ? 1 : 0;
#else
    return 0;
#endif
}

extern "C" uint32_t hook_026AAB50(Cpu* c) {
    if (c->preempt) return 0;
    const uint32_t anim = c->r[3], skel = c->r[4];
    if (!in_guest(anim, 0x54u) || !in_guest(skel, 0x10u)) return 0;
    const uint32_t count = ld16(anim + 0x40u);
    if (count == 0u) {
        st16(skel + 4u, (uint16_t)(ld16(skel + 4u) | 4u));
        st32(anim + 0x50u, ld32(anim + 0x50u) | 8u);
        return 1;
    }
    const uint32_t localBase = ld32(skel + 0xCu);
    const uint32_t srcBase = ld32(anim + 0x2Cu);
    const uint32_t mapPtr = ld32(anim + 0x38u);
    const uint32_t srcBytes = count * 48u;
    const uint32_t mapBytes = count * 4u;
    if (!in_guest(srcBase, srcBytes) || !in_guest(mapPtr, mapBytes)) return 0;
    uint32_t maxIdx = 0;
    bool anyActive = false;
    for (uint32_t i = 0; i < count; i++) {
        const uint32_t idxRaw = ld32(mapPtr + i * 4u);
        if ((int32_t)idxRaw < 0) continue;
        anyActive = true;
        const uint32_t bIdx = idxRaw & 0x7FFFu;
        if (bIdx > maxIdx) maxIdx = bIdx;
        const uint32_t src = srcBase + i * 48u;
        const float ax = ldf(src + 0x20u), ay = ldf(src + 0x24u), az = ldf(src + 0x28u);
        if (!std::isfinite(ax) || !std::isfinite(ay) || !std::isfinite(az) ||
            std::fabs(ax) >= 1048576.0f || std::fabs(ay) >= 1048576.0f || std::fabs(az) >= 1048576.0f)
            return 0;
    }
    if (anyActive) {
        const uint32_t localBytes = (maxIdx + 1u) * 64u;
        if (!in_guest(localBase, localBytes)) return 0;
        if (!apart(localBase, anim, localBytes, 0x54u) || !apart(localBase, skel, localBytes, 0x10u) ||
            !apart(localBase, srcBase, localBytes, srcBytes) || !apart(localBase, mapPtr, localBytes, mapBytes) ||
            !apart(localBase, 0x1009EFECu, localBytes, 4096u))
            return 0;
    }
#if defined(__aarch64__)
    st16(skel + 4u, (uint16_t)(ld16(skel + 4u) | 4u));
    st32(anim + 0x50u, ld32(anim + 0x50u) | 8u);
    if (!anyActive) return 1;
    constexpr float kScale = 5.960464477539063e-08f;
    constexpr double kBias = 3145728.0;
    constexpr double kInvPi = 0.3183098861837907;
    constexpr uint32_t kLut = 0x1009EFECu;
    auto trig = [&](float a, float& s_out, float& c_out) {
        const double d = std::fma((double)a, kInvPi, kBias);
        uint64_t du;
        memcpy(&du, &d, 8);
        const uint32_t lo = (uint32_t)du;
        const float frac = (float)(lo & 0x00FFFFFFu) * kScale;
        const float32x4_t e = ld_f4(kLut + ((lo >> 24) & 0xFFu) * 16u);
        const float32x2_t res = vfma_n_f32(vget_low_f32(e), vget_high_f32(e), frac);
        s_out = vget_lane_f32(res, 0);
        c_out = vget_lane_f32(res, 1);
    };
    for (uint32_t i = 0; i < count; i++) {
        const uint32_t idxRaw = ld32(mapPtr + i * 4u);
        if ((int32_t)idxRaw < 0) continue;
        const uint32_t src = srcBase + i * 48u;
        const uint32_t dst = localBase + (idxRaw & 0x7FFFu) * 64u;
        st32(dst, (ld32(dst) & ~0x0F800000u) | (ld32(src) & 0x0F800000u));
        memcpy(ppc_ptr(dst + 4u), ppc_ptr(src + 4u), 12);
        st32(dst + 0x1Cu, ld32(src + 0x10u));
        st32(dst + 0x2Cu, ld32(src + 0x14u));
        st32(dst + 0x3Cu, ld32(src + 0x18u));
        float sx, cx, sy, cy, sz, cz;
        trig(ldf(src + 0x20u), sx, cx);
        trig(ldf(src + 0x24u), sy, cy);
        trig(ldf(src + 0x28u), sz, cz);
        const float sx_sy = sx * sy, cx_cz = cx * cz, cx_sz = cx * sz;
        const float sx_sz = sx * sz, sx_cz = sx * cz;
        stf(dst + 0x10u, cy * cz);
        stf(dst + 0x14u, std::fmaf(sx_sy, cz, -cx_sz));
        stf(dst + 0x18u, std::fmaf(cx_cz, sy, sx_sz));
        stf(dst + 0x20u, cy * sz);
        stf(dst + 0x24u, std::fmaf(sx_sy, sz, cx_cz));
        stf(dst + 0x28u, std::fmaf(cx_sz, sy, -sx_cz));
        stf(dst + 0x30u, -sy);
        stf(dst + 0x34u, sx * cy);
        stf(dst + 0x38u, cx * cy);
    }
    return 1;
#elif defined(__x86_64__)
    if (!host_has_sse41_fma()) return 0;
    st16(skel + 4u, (uint16_t)(ld16(skel + 4u) | 4u));
    st32(anim + 0x50u, ld32(anim + 0x50u) | 8u);
    if (!anyActive) return 1;
    bone_euler_sse(localBase, srcBase, mapPtr, count);
    return 1;
#else
    return 0;
#endif
}

extern "C" uint32_t hook_0259FBF0(Cpu* c) {
    if (c->preempt) return 0;
    const uint32_t obj = ld32(0x10165C7Cu);
    if (!obj || !in_guest(obj, 0x84u)) return 0;
    const int32_t fftSize = (int32_t)ld32(obj + 0x1Cu);
    const int32_t half = fftSize / 2;
    if (half > 2) {
        const int32_t minDb = (int32_t)ld32(obj + 0x80u);
        if (minDb > -100) return 0;
        const uint32_t magPtr = ld32(obj + 0x28u);
        const uint32_t bins = (uint32_t)(half - 2);
        if (!magPtr || !in_guest(magPtr + 4u, bins * 4u)) return 0;
        const uint8_t* p = ppc_ptr(magPtr + 4u);
        uint32_t i = 0;
#if defined(__aarch64__)
        uint32x4_t acc = vdupq_n_u32(0);
        for (; i + 4u <= bins; i += 4u) acc = vorrq_u32(acc, vld1q_u32((const uint32_t*)(p + i * 4u)));
        if (vmaxvq_u32(acc) != 0u) return 0;
#elif defined(__x86_64__)
        __m128i acc = _mm_setzero_si128();
        for (; i + 4u <= bins; i += 4u) acc = _mm_or_si128(acc, _mm_loadu_si128((const __m128i*)(p + i * 4u)));
        if (_mm_movemask_epi8(_mm_cmpeq_epi32(acc, _mm_setzero_si128())) != 0xFFFF) return 0;
#endif
        for (; i < bins; i++) {
            uint32_t w;
            memcpy(&w, p + i * 4u, 4);
            if (w != 0u) return 0;
        }
        const float fMinDb = (float)minDb;
        for (uint32_t k = 0; k < 8u; k++) {
            const uint32_t tPtr = ld32(0x10165B7Cu + k * 8u);
            if (!tPtr || !in_guest(tPtr, 32u)) return 0;
            for (uint32_t j = 0; j < 8u; j++) {
                const float th = ldf(tPtr + j * 4u);
                if (th >= 0.0f) break;
                if (!(fMinDb < th)) return 0;
            }
        }
    }
    for (uint32_t k = 0; k < 8u; k++) {
        st32(0x10165B3Cu + k * 8u, (uint32_t)-100);
        st32(0x10165C3Cu + k * 8u, (uint32_t)-100);
    }
    if (in_guest(c->r[1], 8u)) st32(c->r[1] + 4u, c->lr);
    return 1;
}

extern "C" uint32_t hook_021EAA98(Cpu* c) {
    if (c->preempt) return 0;
    const uint32_t tree = c->r[3], bPtr = c->r[4], elem = c->r[5];
    if (!in_guest(tree, 8u) || !in_guest(bPtr, 4u)) return 0;
    const uint32_t buckets = ld32(tree + 4u);
    if (!buckets || !in_guest(buckets, 341u * 16u)) return 0;
    const uint8_t* bp = ppc_ptr(bPtr);
    const uint32_t b0 = bp[0], b1 = bp[1], b2 = bp[2], b3 = bp[3];
    if ((b0 | b1 | b2 | b3) >= 16u) return 0;
    static constexpr uint16_t kSpread[16] = {
        0x00, 0x01, 0x04, 0x05, 0x10, 0x11, 0x14, 0x15,
        0x40, 0x41, 0x44, 0x45, 0x50, 0x51, 0x54, 0x55
    };
    static constexpr uint32_t kBase[5] = {0u, 1u, 5u, 21u, 85u};
    uint32_t cells[256];
    uint32_t nCells = 0;
    for (int lv = 0; lv < 5; lv++) {
        const uint32_t sh = (uint32_t)(4 - lv);
        const uint32_t mask = (1u << lv) - 1u;
        const uint32_t x1 = (b0 >> sh) & mask;
        const uint32_t x0 = (b1 >> sh) & mask;
        const uint32_t y1 = (b2 >> sh) & mask;
        const uint32_t y0 = (b3 >> sh) & mask;
        if (x0 > x1 || y0 > y1) continue;
        for (uint32_t x = x0; x <= x1; x++) {
            const uint32_t sx = (uint32_t)kSpread[x & 0xFu] | ((uint32_t)kSpread[(x >> 4) & 0xFu] << 8);
            for (uint32_t y = y0; y <= y1; y++) {
                const uint32_t sy = (uint32_t)kSpread[y & 0xFu] | ((uint32_t)kSpread[(y >> 4) & 0xFu] << 8);
                const uint32_t idx = kBase[lv] + (sx | (sy << 1));
                if (idx >= 341u || nCells >= 256u) return 0;
                const uint32_t vec = buckets + idx * 16u;
                const uint32_t beg = ld32(vec + 4u), end = ld32(vec + 8u), cap = ld32(vec + 12u);
                if (!beg || end >= cap || !in_guest(end, 4u)) return 0;
                cells[nCells++] = vec;
            }
        }
    }
    for (uint32_t i = 0; i < nCells; i++) {
        const uint32_t vec = cells[i];
        const uint32_t end = ld32(vec + 8u);
        st32(end, elem);
        st32(vec + 8u, end + 4u);
    }
    if (in_guest(c->r[1], 8u)) st32(c->r[1] + 4u, c->lr);
    return 1;
}

#if defined(__aarch64__)
inline void mul34_le_neon(uint32_t dst, uint32_t a, uint32_t b) {
    static constexpr float kZeroOneArr[2] = {0.0f, 1.0f};
    const float32x2_t kZeroOne = vld1_f32(kZeroOneArr);
    const float32x4_t a0 = ld_f4(a), a1 = ld_f4(a + 16), a2 = ld_f4(a + 32);
    const float32x4_t b0 = ld_f4(b), b1 = ld_f4(b + 16), b2 = ld_f4(b + 32);
    float32x4_t c0 = vmulq_laneq_f32(b0, a0, 0);
    c0 = vfmaq_laneq_f32(c0, b1, a0, 1);
    c0 = vfmaq_laneq_f32(c0, b2, a0, 2);
    c0 = vcombine_f32(vget_low_f32(c0), vfma_laneq_f32(vget_high_f32(c0), kZeroOne, a0, 3));
    float32x4_t c1 = vmulq_laneq_f32(b0, a1, 0);
    c1 = vfmaq_laneq_f32(c1, b1, a1, 1);
    c1 = vfmaq_laneq_f32(c1, b2, a1, 2);
    c1 = vcombine_f32(vget_low_f32(c1), vfma_laneq_f32(vget_high_f32(c1), kZeroOne, a1, 3));
    float32x4_t c2 = vmulq_laneq_f32(b0, a2, 0);
    c2 = vfmaq_laneq_f32(c2, b1, a2, 1);
    c2 = vfmaq_laneq_f32(c2, b2, a2, 2);
    c2 = vcombine_f32(vget_low_f32(c2), vfma_laneq_f32(vget_high_f32(c2), kZeroOne, a2, 3));
    uint8_t* dp = ppc_ptr(dst);
    vst1q_u8(dp, vreinterpretq_u8_f32(c0));
    vst1q_u8(dp + 16, vreinterpretq_u8_f32(c1));
    vst1q_u8(dp + 32, vreinterpretq_u8_f32(c2));
}

inline void copy34_le_neon(uint32_t dst, uint32_t src) {
    const uint8_t* sp = ppc_ptr(src);
    uint8_t* dp = ppc_ptr(dst);
    vst1q_u8(dp, vrev32q_u8(vld1q_u8(sp)));
    vst1q_u8(dp + 16, vrev32q_u8(vld1q_u8(sp + 16)));
    vst1q_u8(dp + 32, vrev32q_u8(vld1q_u8(sp + 32)));
}
#elif defined(__x86_64__)
__attribute__((target("sse4.1,fma")))
static void skin_mtx_sse(uint32_t dst, uint32_t worldBase, uint32_t invBindBase, uint32_t mtxToBone,
                         uint32_t smoothCount, uint32_t rigidCount, bool swapEndian) {
    const __m128 kZeroOne = _mm_setr_ps(0.0f, 0.0f, 0.0f, 1.0f);
    const __m128i shuf = _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
    for (uint32_t i = 0; i < smoothCount; i++) {
        const uint32_t bIdx = (uint32_t)(int16_t)ld16(mtxToBone + i * 2u);
        const uint32_t a = worldBase + bIdx * 48u;
        const uint32_t b = invBindBase + i * 48u;
        const uint32_t d = dst + i * 48u;
        const __m128 b0 = ld_f4_sse(b), b1 = ld_f4_sse(b + 16), b2 = ld_f4_sse(b + 32);
        const __m128 c0 = mul34_row_sse(ld_f4_sse(a), b0, b1, b2, kZeroOne);
        const __m128 c1 = mul34_row_sse(ld_f4_sse(a + 16), b0, b1, b2, kZeroOne);
        const __m128 c2 = mul34_row_sse(ld_f4_sse(a + 32), b0, b1, b2, kZeroOne);
        if (swapEndian) {
            uint8_t* dp = ppc_ptr(d);
            _mm_storeu_ps((float*)dp, c0);
            _mm_storeu_ps((float*)(dp + 16), c1);
            _mm_storeu_ps((float*)(dp + 32), c2);
        } else {
            st_f4_sse(d, c0);
            st_f4_sse(d + 16, c1);
            st_f4_sse(d + 32, c2);
        }
    }
    for (uint32_t i = 0; i < rigidCount; i++) {
        const uint32_t idx = smoothCount + i;
        const uint32_t bIdx = (uint32_t)(int16_t)ld16(mtxToBone + idx * 2u);
        const uint32_t src = worldBase + bIdx * 48u;
        const uint32_t d = dst + idx * 48u;
        if (swapEndian) {
            const uint8_t* sp = ppc_ptr(src);
            uint8_t* dp = ppc_ptr(d);
            _mm_storeu_si128((__m128i*)dp, _mm_shuffle_epi8(_mm_loadu_si128((const __m128i*)sp), shuf));
            _mm_storeu_si128((__m128i*)(dp + 16), _mm_shuffle_epi8(_mm_loadu_si128((const __m128i*)(sp + 16)), shuf));
            _mm_storeu_si128((__m128i*)(dp + 32), _mm_shuffle_epi8(_mm_loadu_si128((const __m128i*)(sp + 32)), shuf));
        } else {
            copy34(d, src);
        }
    }
}
#endif

extern "C" uint32_t hook_0269A260(Cpu* c) {
    if (c->preempt) return 0;
    const uint32_t skel = c->r[3], bufIdx = c->r[4];
    if (!in_guest(skel, 0x40u)) return 0;
    const uint32_t bufSize = ld32(skel + 0x1Cu);
    if (bufSize == 0u) return 1;
    const uint32_t res = ld32(skel);
    if (!res || !in_guest(res, 0x20u)) return 0;
    const uint32_t smoothCount = ld16(res + 0xAu);
    const uint32_t rigidCount = ld16(res + 0xCu);
    const uint32_t totalCount = smoothCount + rigidCount;
    const uint32_t off18 = ld32(res + 0x18u);
    const uint32_t off1C = ld32(res + 0x1Cu);
    const uint32_t mtxToBone = off18 ? (res + 0x18u + off18) : 0u;
    const uint32_t invBindBase = off1C ? (res + 0x1Cu + off1C) : 0u;
    const uint32_t worldBase = ld32(skel + 0x10u);
    const uint32_t extDst = ld32(skel + 0x3Cu);
    const uint64_t dst64 = extDst ? (uint64_t)extDst : ((uint64_t)ld32(skel + 0x18u) + (uint64_t)bufSize * (uint64_t)bufIdx);
    if (dst64 >= 0x100000000ull) return 0;
    const uint32_t dst = (uint32_t)dst64;
    const uint32_t outBytes = totalCount * 48u;
    const bool dcRange = (extDst == 0u);
    if (dcRange && dst64 + (uint64_t)bufSize + 31ull >= 0x100000000ull) return 0;
    const uint32_t dcBeg = dst & ~31u;
    const uint32_t dcEnd = (dst + bufSize + 31u) & ~31u;
    const uint32_t dcLen = dcEnd - dcBeg;
    const bool dcValid = dcRange && !((dst >= 0xE8000000u && dst < 0xEC000000u) ||
                                      ((dst + bufSize - 1u) >= 0xE8000000u && (dst + bufSize - 1u) < 0xEC000000u));
    const uint32_t writeStart = dcValid ? std::min(dcBeg, dst) : dst;
    const uint32_t writeEnd = dcValid ? std::max(dcEnd, dst + outBytes) : (dst + outBytes);
    const uint32_t writeLen = writeEnd - writeStart;
    if (writeEnd < writeStart || !in_guest(writeStart, writeLen)) return 0;
    if (!apart(writeStart, skel, writeLen, 0x40u) || !apart(writeStart, res, writeLen, 0x20u)) return 0;
    if (totalCount > 0u) {
        if (!mtxToBone || !in_guest(mtxToBone, totalCount * 2u)) return 0;
        if (smoothCount > 0u && (!invBindBase || !in_guest(invBindBase, smoothCount * 48u))) return 0;
        int32_t maxBone = -1;
        for (uint32_t i = 0; i < totalCount; i++) {
            const int32_t bi = (int16_t)ld16(mtxToBone + i * 2u);
            if (bi < 0) return 0;
            if (bi > maxBone) maxBone = bi;
        }
        const uint32_t worldBytes = (uint32_t)(maxBone + 1) * 48u;
        if (!worldBase || !in_guest(worldBase, worldBytes)) return 0;
        if (!apart(writeStart, worldBase, writeLen, worldBytes) ||
            !apart(writeStart, mtxToBone, writeLen, totalCount * 2u) ||
            (smoothCount > 0u && !apart(writeStart, invBindBase, writeLen, smoothCount * 48u)))
            return 0;
    }
#if defined(__aarch64__) || defined(__x86_64__)
#if defined(__x86_64__)
    if (!host_has_sse41_fma()) return 0;
#endif
    const uint16_t flags = (uint16_t)(ld16(skel + 4u) | 0x10u);
    st16(skel + 4u, flags);
    const bool swapEndian = (flags & 2u) != 0u;
    if (dcValid) {
        if (dst > dcBeg) memset(ppc_ptr(dcBeg), 0, dst - dcBeg);
        if (dcEnd > dst + outBytes) memset(ppc_ptr(dst + outBytes), 0, dcEnd - (dst + outBytes));
    }
#if defined(__aarch64__)
    for (uint32_t i = 0; i < smoothCount; i++) {
        const uint32_t bIdx = (uint32_t)(int16_t)ld16(mtxToBone + i * 2u);
        const uint32_t a = worldBase + bIdx * 48u;
        const uint32_t b = invBindBase + i * 48u;
        const uint32_t d = dst + i * 48u;
        if (swapEndian) mul34_le_neon(d, a, b);
        else mul34(d, a, b);
    }
    for (uint32_t i = 0; i < rigidCount; i++) {
        const uint32_t idx = smoothCount + i;
        const uint32_t bIdx = (uint32_t)(int16_t)ld16(mtxToBone + idx * 2u);
        const uint32_t src = worldBase + bIdx * 48u;
        const uint32_t d = dst + idx * 48u;
        if (swapEndian) copy34_le_neon(d, src);
        else copy34(d, src);
    }
#else
    skin_mtx_sse(dst, worldBase, invBindBase, mtxToBone, smoothCount, rigidCount, swapEndian);
#endif
    if (dcRange) memw::mark(dcBeg, dcLen);
    if (in_guest(c->r[1], 8u)) st32(c->r[1] + 4u, c->lr);
    return 1;
#else
    return 0;
#endif
}
