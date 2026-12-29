#include <cmath>
#include <cstring>

#include "game_functions.h"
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

inline float espresso_sqrt_est(float x) {
    const float y0 = (float)ppc_frsqrte((double)x);
    const float half_x = 0.5f * x;
    const float t = half_x * y0;
    const float diff = -std::fmaf(t, y0, -1.5f);
    const float y1 = y0 * diff;
    return x * y1;
}

inline void copy34(uint32_t dst, uint32_t src) {
    if (dst != src) memmove(ppc_ptr(dst), ppc_ptr(src), 48);
}

#if defined(__aarch64__)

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

#else

#if defined(__x86_64__)
static inline bool host_has_sse41_fma() {
    static const bool ok = __builtin_cpu_supports("sse4.1") && __builtin_cpu_supports("fma");
    return ok;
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
#endif

inline void ld_f4_arr(uint32_t ea, float out[4]) {
    out[0] = ldf(ea); out[1] = ldf(ea + 4); out[2] = ldf(ea + 8); out[3] = ldf(ea + 12);
}

inline void st_f4_arr(uint32_t ea, const float in[4]) {
    stf(ea, in[0]); stf(ea + 4, in[1]); stf(ea + 8, in[2]); stf(ea + 12, in[3]);
}

inline void mul34_scalar(uint32_t dst, uint32_t a, uint32_t b) {
    float B[3][4], A[3][4], C[3][4];
    for (int r = 0; r < 3; r++) { ld_f4_arr(b + 16u * r, B[r]); ld_f4_arr(a + 16u * r, A[r]); }
    for (int r = 0; r < 3; r++) {
        for (int k = 0; k < 4; k++) {
            float v = B[0][k] * A[r][0];
            v = std::fmaf(B[1][k], A[r][1], v);
            v = std::fmaf(B[2][k], A[r][2], v);
            if (k == 2) v = std::fmaf(0.0f, A[r][3], v);
            else if (k == 3) v = std::fmaf(1.0f, A[r][3], v);
            C[r][k] = v;
        }
    }
    for (int r = 0; r < 3; r++) st_f4_arr(dst + 16u * r, C[r]);
}

inline void mul34_scale_trans_scalar(uint32_t dst, uint32_t a, uint32_t b, float sx, float sy, float sz) {
    float B[3][4], A[3][4], C[3][4];
    for (int r = 0; r < 3; r++) { ld_f4_arr(b + 16u * r, B[r]); ld_f4_arr(a + 16u * r, A[r]); }
    B[0][3] *= sx; B[1][3] *= sy; B[2][3] *= sz;
    for (int r = 0; r < 3; r++) {
        for (int k = 0; k < 4; k++) {
            float v = B[0][k] * A[r][0];
            v = std::fmaf(B[1][k], A[r][1], v);
            v = std::fmaf(B[2][k], A[r][2], v);
            if (k == 2) v = std::fmaf(0.0f, A[r][3], v);
            else if (k == 3) v = std::fmaf(1.0f, A[r][3], v);
            C[r][k] = v;
        }
    }
    for (int r = 0; r < 3; r++) st_f4_arr(dst + 16u * r, C[r]);
}

inline void scale_cols_scalar(uint32_t dst, uint32_t src, uint32_t localS) {
    const float sc[4] = {ldf(localS + 4), ldf(localS + 8), ldf(localS + 12), 1.0f};
    for (int r = 0; r < 3; r++) {
        float v[4];
        ld_f4_arr(src + 16u * r, v);
        for (int k = 0; k < 4; k++) v[k] *= sc[k];
        st_f4_arr(dst + 16u * r, v);
    }
}

inline void scale_and_mul34_scalar(uint32_t dst, uint32_t src, uint32_t localS, uint32_t b) {
    const float sc[4] = {ldf(localS + 4), ldf(localS + 8), ldf(localS + 12), 1.0f};
    float A[3][4], B[3][4], C[3][4];
    for (int r = 0; r < 3; r++) {
        ld_f4_arr(src + 16u * r, A[r]);
        for (int k = 0; k < 4; k++) A[r][k] *= sc[k];
        ld_f4_arr(b + 16u * r, B[r]);
    }
    for (int r = 0; r < 3; r++) {
        for (int k = 0; k < 4; k++) {
            float v = B[0][k] * A[r][0];
            v = std::fmaf(B[1][k], A[r][1], v);
            v = std::fmaf(B[2][k], A[r][2], v);
            if (k == 2) v = std::fmaf(0.0f, A[r][3], v);
            else if (k == 3) v = std::fmaf(1.0f, A[r][3], v);
            C[r][k] = v;
        }
    }
    for (int r = 0; r < 3; r++) st_f4_arr(dst + 16u * r, C[r]);
}

inline void mul34(uint32_t dst, uint32_t a, uint32_t b) {
#if defined(__x86_64__)
    if (host_has_sse41_fma()) { mul34_sse(dst, a, b); return; }
#endif
    mul34_scalar(dst, a, b);
}

inline void mul34_scale_trans(uint32_t dst, uint32_t a, uint32_t b, float sx, float sy, float sz) {
#if defined(__x86_64__)
    if (host_has_sse41_fma()) { mul34_scale_trans_sse(dst, a, b, sx, sy, sz); return; }
#endif
    mul34_scale_trans_scalar(dst, a, b, sx, sy, sz);
}

inline void scale_cols(uint32_t dst, uint32_t src, uint32_t localS) {
#if defined(__x86_64__)
    if (host_has_sse41_fma()) { scale_cols_sse(dst, src, localS); return; }
#endif
    scale_cols_scalar(dst, src, localS);
}

inline void scale_and_mul34(uint32_t dst, uint32_t src, uint32_t localS, uint32_t b) {
#if defined(__x86_64__)
    if (host_has_sse41_fma()) { scale_and_mul34_sse(dst, src, localS, b); return; }
#endif
    scale_and_mul34_scalar(dst, src, localS, b);
}

#endif

}  // namespace

// 0269BC08: transform bounding sphere (center, radius) by 3x4 matrix with max axis scale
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
#else
    float s[4], m0[4], m1[4], m2[4];
    ld_f4_arr(src, s);
    ld_f4_arr(mtx, m0);
    ld_f4_arr(mtx + 16, m1);
    ld_f4_arr(mtx + 32, m2);

    const float cx = std::fmaf(m0[2], s[2], m0[0] * s[0]) + std::fmaf(m0[3], 1.0f, m0[1] * s[1]);
    const float cy = std::fmaf(m1[2], s[2], m1[0] * s[0]) + std::fmaf(m1[3], 1.0f, m1[1] * s[1]);
    const float cz = std::fmaf(m2[2], s[2], m2[0] * s[0]) + std::fmaf(m2[3], 1.0f, m2[1] * s[1]);

    const float sx2 = std::fmaf(m2[0], m2[0], std::fmaf(m0[0], m0[0], m1[0] * m1[0]));
    const float sy2 = std::fmaf(m2[1], m2[1], std::fmaf(m0[1], m0[1], m1[1] * m1[1]));
    const float sz2 = std::fmaf(m2[2], m2[2], std::fmaf(m0[2], m0[2], m1[2] * m1[2]));
    const float sr = s[3];
#endif

    const float m01 = (sx2 - sy2) >= 0.0f ? sx2 : sy2;
    const float maxS2 = (m01 - sz2) >= 0.0f ? m01 : sz2;
    const float scale = (maxS2 == 0.0f) ? 0.0f : espresso_sqrt_est(maxS2);
    const float nr = sr * scale;

    const float out[4] = {cx, cy, cz, nr};
#if defined(__aarch64__)
    st_f4(dst, vld1q_f32(out));
#else
    st_f4_arr(dst, out);
#endif
    return 1;
}

// 0269C92C: sphere vs frustum planes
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
#else
    float s[4];
    ld_f4_arr(sphere, s);
    for (int32_t i = 0; i < count; i++) {
        float pl[4];
        ld_f4_arr(frustum + 24u + (uint32_t)i * 16u, pl);
        const float d = std::fmaf(pl[2], s[2], pl[0] * s[0] + pl[1] * s[1]) + pl[3];
        if (d > s[3]) {
            c->r[3] = 0;
            return 1;
        }
    }
#endif
    c->r[3] = 1;
    return 1;
}

// 0269BF24: transform AABB (center + half-extents) by 3x4 matrix -> (min, max)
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
#else
    const float sx = ldf(src), sy = ldf(src + 4), sz = ldf(src + 8);
    const float hx = ldf(src + 12), hy = ldf(src + 16), hz = ldf(src + 20);
    float m0[4], m1[4], m2[4];
    ld_f4_arr(mtx, m0);
    ld_f4_arr(mtx + 16, m1);
    ld_f4_arr(mtx + 32, m2);

    const float cx = std::fmaf(m0[2], sz, m0[0] * sx) + std::fmaf(m0[3], 1.0f, m0[1] * sy);
    const float cy = std::fmaf(m1[2], sz, m1[0] * sx) + std::fmaf(m1[3], 1.0f, m1[1] * sy);
    const float cz = std::fmaf(m2[2], sz, m2[0] * sx) + std::fmaf(m2[3], 1.0f, m2[1] * sy);

    const float ex = std::fmaf(std::fabs(m0[2]), hz, std::fmaf(std::fabs(m0[1]), hy, std::fabs(m0[0]) * hx));
    const float ey = std::fmaf(std::fabs(m1[2]), hz, std::fmaf(std::fabs(m1[1]), hy, std::fabs(m1[0]) * hx));
    const float ez = std::fmaf(std::fabs(m2[2]), hz, std::fmaf(std::fabs(m2[1]), hy, std::fabs(m2[0]) * hx));

    stf(dst, cx - ex);
    stf(dst + 4, cy - ey);
    stf(dst + 8, cz - ez);
    stf(dst + 12, cx + ex);
    stf(dst + 16, cy + ey);
    stf(dst + 20, cz + ez);
#endif
    return 1;
}

// 0269BD08: merge two bounding spheres
extern "C" uint32_t hook_0269BD08(Cpu* c) {
    const uint32_t dst = c->r[3], s0 = c->r[4], s1 = c->r[5];
    if (c->preempt || !in_guest(dst, 16) || !in_guest(s0, 16) || !in_guest(s1, 16) ||
        (dst != s0 && !apart(dst, s0, 16, 16)) || (dst != s1 && !apart(dst, s1, 16, 16)))
        return 0;

    const float x0 = ldf(s0), y0 = ldf(s0 + 4), z0 = ldf(s0 + 8), r0 = ldf(s0 + 12);
    const float x1 = ldf(s1), y1 = ldf(s1 + 4), z1 = ldf(s1 + 8), r1 = ldf(s1 + 12);
    const float dx = x1 - x0, dy = y1 - y0, dz = z1 - z0, dr = r1 - r0;
    const float dr2 = dr * dr;
    static constexpr float kEps = 9.999999747378752e-05f;
    const float thresh = (dr2 - kEps) >= 0.0f ? dr2 : kEps;
    const float d2 = std::fmaf(dz, dz, dx * dx + dy * dy);
    if (d2 < thresh) {
        const uint32_t pick = (r0 > r1) ? s0 : s1;
        if (dst != pick) memmove(ppc_ptr(dst), ppc_ptr(pick), 16);
        return 1;
    }
    const float d = espresso_sqrt_est(d2);
    const float nr = 0.5f * ((r0 + r1) + d);
    const float t = (nr - r0) / d;
    stf(dst, x0 + dx * t);
    stf(dst + 4, y0 + dy * t);
    stf(dst + 8, std::fmaf(dz, t, z0));
    stf(dst + 12, nr);
    return 1;
}

// 0269C994: AABB vs frustum (optional AABB overlap + plane culling)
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
#else
    for (int32_t i = 0; i < count; i++) {
        float pl[4];
        ld_f4_arr(frustum + 24u + (uint32_t)i * 16u, pl);
        const float qx = (pl[0] >= 0.0f) ? bmin_x : bmax_x;
        const float qy = (pl[1] >= 0.0f) ? bmin_y : bmax_y;
        const float qz = (pl[2] >= 0.0f) ? bmin_z : bmax_z;
        const float d = std::fmaf(pl[2], qz, pl[0] * qx + pl[1] * qy) + pl[3];
        if (d > 0.0f) {
            c->r[3] = 0;
            return 1;
        }
    }
#endif
    c->r[3] = 1;
    return 1;
}

// 023B824C: min/max AABB of a 3D point list
extern "C" uint32_t hook_023B824C(Cpu* c) {
    if (c->preempt) return 0;
    const uint32_t outMin = c->r[3], outMax = c->r[4], pts = c->r[5];
    const int32_t count = (int32_t)c->r[6];
    if (count <= 0) return 1;
    const uint32_t bytes = (uint32_t)count * 12u;
    if ((uint64_t)count * 12ull > 0x10000000ull || !in_guest(outMin, 12) || !in_guest(outMax, 12) || !in_guest(pts, bytes) ||
        !apart(outMin, outMax, 12, 12) || !apart(outMin, pts, 12, bytes) || !apart(outMax, pts, 12, bytes))
        return 0;

    float minx = ldf(pts), miny = ldf(pts + 4), minz = ldf(pts + 8);
    float maxx = minx, maxy = miny, maxz = minz;
    for (int32_t i = 1; i < count; i++) {
        const uint32_t p = pts + (uint32_t)i * 12u;
        const float x = ldf(p), y = ldf(p + 4), z = ldf(p + 8);
        if (x < minx) minx = x;
        if (y < miny) miny = y;
        if (z < minz) minz = z;
        if (maxx < x) maxx = x;
        if (maxy < y) maxy = y;
        if (maxz < z) maxz = z;
    }
    stf(outMin, minx);
    stf(outMin + 4, miny);
    stf(outMin + 8, minz);
    stf(outMax, maxx);
    stf(outMax + 4, maxy);
    stf(outMax + 8, maxz);
    return 1;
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

// 026A70A8: nw::g3d::SkeletonObj::CalculateWorldMtx (standard scale)
extern "C" uint32_t hook_026A70A8(Cpu* c) {
    if (c->preempt) return 0;
    const uint32_t skel = c->r[3], rootMtx = c->r[4];
    if (!in_guest(skel, 48)) return 0;
    const uint32_t boneTable = ld32(skel + 8);
    const uint32_t localBase = ld32(skel + 12);
    const uint32_t worldBase = ld32(skel + 16);
    const uint32_t boneCount = ld16(skel + 44);
    if (!bone_buffers_safe(skel, rootMtx, boneTable, localBase, worldBase, boneCount)) return 0;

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
}

// 026A7570: nw::g3d::SkeletonObj::CalculateWorldMtx (Maya scale-compensate)
extern "C" uint32_t hook_026A7570(Cpu* c) {
    if (c->preempt) return 0;
    const uint32_t skel = c->r[3], rootMtx = c->r[4];
    if (!in_guest(skel, 48)) return 0;
    const uint32_t boneTable = ld32(skel + 8);
    const uint32_t localBase = ld32(skel + 12);
    const uint32_t worldBase = ld32(skel + 16);
    const uint32_t boneCount = ld16(skel + 44);
    if (!bone_buffers_safe(skel, rootMtx, boneTable, localBase, worldBase, boneCount)) return 0;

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
}
