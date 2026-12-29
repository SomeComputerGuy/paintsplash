/* Espresso (Wii U PowerPC) CPU state and helpers used by recompiled code.
 *
 * Guest memory is a 4 GiB window mapped at a fixed host address, so a guest
 * effective address converts to a host pointer with a single add. Android
 * kernels often give apps only a 39-bit (512 GiB) address space, so the window
 * sits lower there.
 */
#pragma once
#include <math.h>
#include <stdint.h>
#include <string.h>

#include "ppc_nan.h"

#ifdef __cplusplus
extern "C" {
#endif

#if defined(__ANDROID__) || (defined(__linux__) && defined(__aarch64__))
#define PPC_MEM_BASE ((uint8_t*)0x1000000000ull)
#else
#define PPC_MEM_BASE ((uint8_t*)0x200000000000ull)
#endif

typedef struct Cpu {
    uint32_t r[32];
    uint32_t lr, ctr;
    uint8_t cr[32];         /* one byte per CR bit; bit 4n+0 = crN.lt, +1 gt, +2 eq, +3 so */
    uint8_t xer_so, xer_ov, xer_ca;
    uint8_t xer_bc;
    uint8_t main_thread;
    struct { double ps0, ps1; } f[32];
    uint32_t fpscr;
    uint32_t gqr[8];
    uint32_t res_addr, res_val; /* lwarx/stwcx. reservation */
    uint32_t pc;               /* target for indirect dispatch */
    uint32_t core;             /* host-side: which emulated core this thread runs on */
    uint32_t preempt;          /* host-side: this thread's copy of g_core_preempt (the device-recompiled
                                  code's entry check: one load); in what was padding, sizeof unchanged */
    void* thread;              /* host-side: owning guest thread object */
} Cpu;

typedef void (*PpcFunc)(Cpu*);

/* runtime entry points */
void ppc_host_call(Cpu* c, PpcFunc fn);
void ppc_dispatch(Cpu* c);                       /* call/jump to c->pc */
void ppc_unimplemented(Cpu* c, uint32_t addr, uint32_t insn);
void ppc_undef_call(Cpu* c, uint32_t addr);
void ppc_trap(Cpu* c, uint32_t addr);
uint64_t ppc_timebase(void);
double ppc_fres(double x);
double ppc_frsqrte(double x);

#define MUSTTAIL __attribute__((musttail))
#if defined(_WIN32) && defined(__aarch64__)
#define PPC_PRESERVE(registers)
#else
#define PPC_PRESERVE(registers) __attribute__((registers))
#endif
/* compiler barrier at loop heads: guest memory is re-read every iteration, so a guest busy-wait
   sees stores from other threads (no hardware fence; the guest's own sync instructions provide those) */
#define PPC_LOOP_HEAD() __asm__ __volatile__("" ::: "memory")

/* optional guest function-entry trace (runtime switch, see runtime/src/trace.cpp) */
extern int g_ppc_trace;
void ppc_trace_enter(uint32_t addr);
/* per-core scheduling: a higher-priority thread on this core is ready, yield at the next function entry */
extern volatile int g_core_preempt[3];
void ppc_preempt(Cpu* c);
void ppc_yield(Cpu* c);  /* the same inside a function, where a save state could not continue */
/* the same check in the device-recompiled code (recomp/ops.c ppcop_enter), which may also continue
   elsewhere than at the start: 0 from the start, 1 return at once, else the return address of a call
   in the function to continue at (save states: a thread's call chain rebuilt, threads.cpp) */
/* preserve_most: the rare slow path saves what it uses, so a function's fast path needs no stack
   frame for it (small functions are called very often) */
PPC_PRESERVE(preserve_most) uint32_t ppc_entry(Cpu* c, uint32_t fn, uint32_t size);
/* the game code's functions by address, (addr - 0x02000000) / 4 over 16 MiB (dispatch, core.cpp):
   indirect calls in the device-recompiled code look up here before falling back to ppc_dispatch */
extern PpcFunc* g_ppc_text_table;
__attribute__((noreturn)) void ppc_resume_failed(Cpu* c);  /* that return address isn't a call of the function */
#ifdef PPC_NO_TRACE
#define PPC_ENTER(a) do {                                                     \
        if (__builtin_expect(g_core_preempt[c->core], 0)) ppc_preempt(c);     \
    } while (0)
#else
#define PPC_ENTER(a) do {                                                     \
        if (__builtin_expect(g_ppc_trace, 0)) ppc_trace_enter(a);             \
        if (__builtin_expect(g_core_preempt[c->core], 0)) ppc_preempt(c);     \
    } while (0)
#endif

/* ---- memory ---- */
static inline uint8_t* ppc_ptr(uint32_t ea) { return PPC_MEM_BASE + ea; }
static inline uint8_t ld8(uint32_t ea) { return *ppc_ptr(ea); }
static inline uint16_t ld16(uint32_t ea) { uint16_t v; memcpy(&v, ppc_ptr(ea), 2); return __builtin_bswap16(v); }
static inline uint32_t ld32(uint32_t ea) { uint32_t v; memcpy(&v, ppc_ptr(ea), 4); return __builtin_bswap32(v); }
static inline uint64_t ld64(uint32_t ea) { uint64_t v; memcpy(&v, ppc_ptr(ea), 8); return __builtin_bswap64(v); }
static inline void st8(uint32_t ea, uint8_t v) { *ppc_ptr(ea) = v; }
static inline void st16(uint32_t ea, uint16_t v) { v = __builtin_bswap16(v); memcpy(ppc_ptr(ea), &v, 2); }
static inline void st32(uint32_t ea, uint32_t v) { v = __builtin_bswap32(v); memcpy(ppc_ptr(ea), &v, 4); }
static inline void st64(uint32_t ea, uint64_t v) { v = __builtin_bswap64(v); memcpy(ppc_ptr(ea), &v, 8); }

/* ---- bit casts ---- */
static inline double u64_as_f64(uint64_t u) { double d; memcpy(&d, &u, 8); return d; }
static inline uint64_t f64_as_u64(double d) { uint64_t u; memcpy(&u, &d, 8); return u; }
static inline float u32_as_f32(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }
static inline uint32_t f32_as_u32(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }

#if defined(__clang__) && (defined(__aarch64__) || defined(__x86_64__))
#define PPC_COLD_PRESERVE __attribute__((noinline, cold)) PPC_PRESERVE(preserve_all)
#else
#define PPC_COLD_PRESERVE __attribute__((noinline, cold))
#endif
static PPC_COLD_PRESERVE uint32_t ppc_stfs_bits_slow(uint64_t b) {
    uint32_t e = (uint32_t)(b >> 52) & 0x7FF;
    if (e > 896 || e < 874)
        return (uint32_t)((b >> 32) & 0xC0000000u) | (uint32_t)((b >> 29) & 0x3FFFFFFFu);
    uint32_t sign = (uint32_t)(b >> 32) & 0x80000000u;
    uint64_t frac = 0x0010000000000000ull | (b & 0x000FFFFFFFFFFFFFull);
    return sign | (uint32_t)(frac >> (897 - e + 29));
}
static inline uint32_t ppc_stfs_bits(double d) {
    float f = (float)d;
    if (__builtin_expect((double)f == d, 1)) return f32_as_u32(f);
    return ppc_stfs_bits_slow(f64_as_u64(d));
}
static inline uint32_t ppc_psq_bits(double d) {
    uint32_t w = ppc_stfs_bits(d);
    return __builtin_expect(((f64_as_u64(d) >> 52) & 0x7FF) > 896, 1) ? w : w & 0x80000000u;
}
static PPC_COLD_PRESERVE double ppc_lfs_nan(uint32_t w) {
    return u64_as_f64(((uint64_t)(w & 0xC0000000u) << 32) | 0x7FF0000000000000ull |
                      ((uint64_t)(w & 0x3FFFFFFFu) << 29));
}
static inline double ppc_lfs_value(uint32_t w) {
    float f = u32_as_f32(w);
    return __builtin_expect(f != f, 0) ? ppc_lfs_nan(w) : f;
}
static inline double ldf32(uint32_t ea) { return ppc_lfs_value(ld32(ea)); }
static inline double ldf64(uint32_t ea) { return u64_as_f64(ld64(ea)); }
static inline void stf32(uint32_t ea, double d) { st32(ea, ppc_stfs_bits(d)); }
static inline void stf64(uint32_t ea, double d) { st64(ea, f64_as_u64(d)); }

/* ---- integer helpers ---- */
static inline uint32_t rotl32(uint32_t v, uint32_t sh) { sh &= 31; return sh ? (v << sh) | (v >> (32 - sh)) : v; }

static inline void cr_set_s(Cpu* c, int f, int32_t a, int32_t b) {
    c->cr[4 * f + 0] = a < b; c->cr[4 * f + 1] = a > b; c->cr[4 * f + 2] = a == b; c->cr[4 * f + 3] = c->xer_so;
}
static inline void cr_set_u(Cpu* c, int f, uint32_t a, uint32_t b) {
    c->cr[4 * f + 0] = a < b; c->cr[4 * f + 1] = a > b; c->cr[4 * f + 2] = a == b; c->cr[4 * f + 3] = c->xer_so;
}
static inline void cr0_rc(Cpu* c, uint32_t v) { cr_set_s(c, 0, (int32_t)v, 0); }
#ifdef PPC_CR_CHECK
#define PPC_CR_DEAD(c, i) ((c)->cr[i] = 0x55)
void ppc_cr_poisoned(Cpu* c, int bit, uint32_t addr);
static inline uint8_t ppc_cr_read(Cpu* c, int bit, uint32_t addr) {
    if (__builtin_expect(c->cr[bit] == 0x55, 0)) ppc_cr_poisoned(c, bit, addr);
    return c->cr[bit];
}
#else
#define PPC_CR_DEAD(c, i) ((void)0)
#endif
static inline __attribute__((always_inline)) void cr_set_s_m(Cpu* c, int f, int32_t a, int32_t b, int m) {
    if (m & 1) c->cr[4 * f + 0] = a < b; else PPC_CR_DEAD(c, 4 * f + 0);
    if (m & 2) c->cr[4 * f + 1] = a > b; else PPC_CR_DEAD(c, 4 * f + 1);
    if (m & 4) c->cr[4 * f + 2] = a == b; else PPC_CR_DEAD(c, 4 * f + 2);
    if (m & 8) c->cr[4 * f + 3] = c->xer_so; else PPC_CR_DEAD(c, 4 * f + 3);
}
static inline __attribute__((always_inline)) void cr_set_u_m(Cpu* c, int f, uint32_t a, uint32_t b, int m) {
    if (m & 1) c->cr[4 * f + 0] = a < b; else PPC_CR_DEAD(c, 4 * f + 0);
    if (m & 2) c->cr[4 * f + 1] = a > b; else PPC_CR_DEAD(c, 4 * f + 1);
    if (m & 4) c->cr[4 * f + 2] = a == b; else PPC_CR_DEAD(c, 4 * f + 2);
    if (m & 8) c->cr[4 * f + 3] = c->xer_so; else PPC_CR_DEAD(c, 4 * f + 3);
}
static inline __attribute__((always_inline)) void cr0_rc_m(Cpu* c, uint32_t v, int m) { cr_set_s_m(c, 0, (int32_t)v, 0, m); }
#ifdef PPC_CR_CHECK
#define PPC_CRL_DEAD(p) (*(p) = 0x55)
static inline uint8_t ppc_crl_read(Cpu* c, uint8_t v, int bit, uint32_t addr) {
    if (__builtin_expect(v == 0x55, 0)) ppc_cr_poisoned(c, bit, addr);
    return v;
}
#else
#define PPC_CRL_DEAD(p) ((void)0)
#endif
static inline __attribute__((always_inline)) void crl_set_s_m(uint8_t* lt, uint8_t* gt, uint8_t* eq, uint8_t* so,
                                                              const Cpu* c, int32_t a, int32_t b, int m) {
    if (m & 1) *lt = a < b; else PPC_CRL_DEAD(lt);
    if (m & 2) *gt = a > b; else PPC_CRL_DEAD(gt);
    if (m & 4) *eq = a == b; else PPC_CRL_DEAD(eq);
    if (m & 8) *so = c->xer_so; else PPC_CRL_DEAD(so);
}
static inline __attribute__((always_inline)) void crl_set_u_m(uint8_t* lt, uint8_t* gt, uint8_t* eq, uint8_t* so,
                                                              const Cpu* c, uint32_t a, uint32_t b, int m) {
    if (m & 1) *lt = a < b; else PPC_CRL_DEAD(lt);
    if (m & 2) *gt = a > b; else PPC_CRL_DEAD(gt);
    if (m & 4) *eq = a == b; else PPC_CRL_DEAD(eq);
    if (m & 8) *so = c->xer_so; else PPC_CRL_DEAD(so);
}
static inline __attribute__((always_inline)) void crl_set_f_m(uint8_t* lt, uint8_t* gt, uint8_t* eq, uint8_t* so,
                                                              const Cpu* c, double a, double b, int m) {
    (void)c;
    if (m & 1) *lt = a < b; else PPC_CRL_DEAD(lt);
    if (m & 2) *gt = a > b; else PPC_CRL_DEAD(gt);
    if (m & 4) *eq = a == b; else PPC_CRL_DEAD(eq);
    if (m & 8) *so = (uint8_t)(isnan(a) || isnan(b)); else PPC_CRL_DEAD(so);
}
static inline __attribute__((always_inline)) void crl0_rc_m(uint8_t* lt, uint8_t* gt, uint8_t* eq, uint8_t* so,
                                                            const Cpu* c, uint32_t v, int m) {
    crl_set_s_m(lt, gt, eq, so, c, (int32_t)v, 0, m);
}
#define crl_set_s(lt, gt, eq, so, c, a, b) crl_set_s_m(lt, gt, eq, so, c, a, b, 15)
#define crl_set_u(lt, gt, eq, so, c, a, b) crl_set_u_m(lt, gt, eq, so, c, a, b, 15)
#define crl_set_f(lt, gt, eq, so, c, a, b) crl_set_f_m(lt, gt, eq, so, c, a, b, 15)
#define crl0_rc(lt, gt, eq, so, c, v) crl0_rc_m(lt, gt, eq, so, c, v, 15)

static inline uint32_t ppc_divw(uint32_t a, uint32_t b) {
    if (b == 0 || (a == 0x80000000u && b == 0xFFFFFFFFu)) return ((int32_t)a < 0) ? 0xFFFFFFFFu : 0;
    return (uint32_t)((int32_t)a / (int32_t)b);
}
static inline uint32_t ppc_divwu(uint32_t a, uint32_t b) { return b ? a / b : 0; }

static inline uint32_t ppc_mfcr(const Cpu* c) {
    uint32_t v = 0;
    for (int i = 0; i < 32; i++) v |= (uint32_t)(c->cr[i] & 1) << (31 - i);
    return v;
}
static inline void ppc_mtcrf(Cpu* c, uint32_t crm, uint32_t v) {
    for (int f = 0; f < 8; f++)
        if (crm & (0x80u >> f))
            for (int b = 0; b < 4; b++) c->cr[4 * f + b] = (v >> (31 - (4 * f + b))) & 1;
}
static inline uint32_t ppc_mfxer(const Cpu* c) {
    return ((uint32_t)c->xer_so << 31) | ((uint32_t)c->xer_ov << 30) | ((uint32_t)c->xer_ca << 29) | c->xer_bc;
}
static inline void ppc_mtxer(Cpu* c, uint32_t v) {
    c->xer_so = (v >> 31) & 1; c->xer_ov = (v >> 30) & 1; c->xer_ca = (v >> 29) & 1; c->xer_bc = v & 0x7F;
}

/* lwarx / stwcx. */
static inline uint32_t ppc_lwarx(Cpu* c, uint32_t ea) {
    uint32_t raw = __atomic_load_n((uint32_t*)ppc_ptr(ea), __ATOMIC_SEQ_CST);
    c->res_addr = ea; c->res_val = raw;
    return __builtin_bswap32(raw);
}
static inline void ppc_stwcx(Cpu* c, uint32_t ea, uint32_t v) {
    int ok = 0;
    if (c->res_addr == ea) {
        uint32_t expected = c->res_val;
        ok = __atomic_compare_exchange_n((uint32_t*)ppc_ptr(ea), &expected, __builtin_bswap32(v), 0,
                                         __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    }
    c->res_addr = 0xFFFFFFFFu;
    c->cr[0] = 0; c->cr[1] = 0; c->cr[2] = (uint8_t)ok; c->cr[3] = c->xer_so;
}

static inline void ppc_dcbz(uint32_t ea) { memset(ppc_ptr(ea & ~31u), 0, 32); }

/* ---- floating point ---- */
static inline double round25(double d) {
    uint64_t v = f64_as_u64(d);
    v = (v & 0xFFFFFFFFF8000000ull) + (v & 0x8000000ull);
    return u64_as_f64(v);
}
#define PPC_MIN_SINGLE 0x1p-126
#define PPC_MIN_DOUBLE 0x1p-1022
#define PPC_RARE(x) __builtin_expect(!!(x), 0)

static inline double ppc_single(double r, double a, double b, double c) {
    float f = (float)r;
    if (PPC_RARE(!(fabsf(f) > (float)PPC_MIN_SINGLE))) {
        if (r != r) f = (float)ppc_nan(a, b, c);
        else if (fabs(r) < PPC_MIN_SINGLE) f = copysignf(0.0f, f);
    }
    return f;
}
static inline double to_single(double d) { return ppc_single(d, d, d, d); }

static inline double ppc_adds(double a, double b) { return ppc_single(a + b, a, b, b); }
static inline double ppc_subs(double a, double b) { return ppc_single(a - b, a, b, b); }
static inline double ppc_divs(double a, double b) { return ppc_single(a / b, a, b, b); }
static inline double ppc_muls(double a, double c) { return ppc_single(a * round25(c), a, c, c); }

static inline double ppc_towards_exact(double r, double a, double c, double b) {
    double p = b - r, q = r + p, e = fma(a, c, p) + (b - q);
    if (e == 0) return r;
    return u64_as_f64(f64_as_u64(r) + ((e > 0) == (r > 0) ? 1 : -1));
}
static inline int ppc_single_tie(double r) { return f64_as_u64(r) << 35 == 1ull << 63; }
static inline double ppc_madds(double a, double c, double b, int sub, int neg) {
    const double sb = sub ? -b : b, c25 = round25(c);
    double r = fma(a, c25, sb);
    if (r != r) return (float)ppc_nan(a, b, c);
    if (ppc_single_tie(r) || fabs(r) == PPC_MIN_SINGLE) r = ppc_towards_exact(r, a, c25, sb);
    r = to_single(r);
    return neg ? -r : r;
}

static inline double ppc_double(double r, double a, double b, double c) {
    if (PPC_RARE(!(fabs(r) >= PPC_MIN_DOUBLE))) return r != r ? ppc_nan(a, b, c) : copysign(0.0, r);
    return r;
}
static PPC_COLD_PRESERVE int ppc_madd_below(double a, double c, double b) {
    const double s = 0x1p200;
    if (fabs(b) == PPC_MIN_DOUBLE && fabs(a * c) < PPC_MIN_DOUBLE / 4) return a != 0 && c != 0 && copysign(1, a) * copysign(1, c) * copysign(1, b) < 0;
    if (fabs(a) < fabs(c)) a *= s;
    else c *= s;
    b *= s;
    double r = fma(a, c, b);
    if (fabs(r) == PPC_MIN_DOUBLE * s) r = ppc_towards_exact(r, a, c, b);
    return fabs(r) < PPC_MIN_DOUBLE * s;
}
static PPC_COLD_PRESERVE int ppc_div_below(double a, double b) {
    const double s = 0x1p200;
    return fma(fabs(b), PPC_MIN_DOUBLE * s, -fabs(a) * s) > 0;
}
static inline double ppc_mul(double a, double c) {
    double r = a * c;
    if (PPC_RARE(fabs(r) == PPC_MIN_DOUBLE) && ppc_madd_below(a, c, 0)) return copysign(0.0, r);
    return ppc_double(r, a, c, c);
}
static inline double ppc_div(double a, double b) {
    double r = a / b;
    if (PPC_RARE(fabs(r) == PPC_MIN_DOUBLE) && ppc_div_below(a, b)) return copysign(0.0, r);
    return ppc_double(r, a, b, b);
}
static inline double ppc_madd(double a, double c, double b, int sub, int neg) {
    const double sb = sub ? -b : b;
    double r = fma(a, c, sb);
    if (PPC_RARE(!(fabs(r) > PPC_MIN_DOUBLE))) {
        if (r != r) return ppc_nan(a, b, c);
        if (fabs(r) < PPC_MIN_DOUBLE || ppc_madd_below(a, c, sb)) r = copysign(0.0, r);
    }
    return neg ? -r : r;
}

static inline void cr_set_f(Cpu* c, int f, double a, double b) {
    c->cr[4 * f + 0] = a < b; c->cr[4 * f + 1] = a > b;
    c->cr[4 * f + 2] = a == b; c->cr[4 * f + 3] = (uint8_t)(isnan(a) || isnan(b));
    // FPSCR's FPCC (bits 12-15) is not updated: only mffs could read it, and the game compares through
    // CR. It cost ~10 instructions per compare (~1.3% of the game thread); Dolphin leaves it out as well
    // by default (FPRF emulation off).
}
static inline __attribute__((always_inline)) void cr_set_f_m(Cpu* c, int f, double a, double b, int m) {
    if (m & 1) c->cr[4 * f + 0] = a < b; else PPC_CR_DEAD(c, 4 * f + 0);
    if (m & 2) c->cr[4 * f + 1] = a > b; else PPC_CR_DEAD(c, 4 * f + 1);
    if (m & 4) c->cr[4 * f + 2] = a == b; else PPC_CR_DEAD(c, 4 * f + 2);
    if (m & 8) c->cr[4 * f + 3] = (uint8_t)(isnan(a) || isnan(b)); else PPC_CR_DEAD(c, 4 * f + 3);
}

static inline uint64_t ppc_fctiwz(double d) {
    int32_t r;
    if (isnan(d)) r = (int32_t)0x80000000;
    else if (d >= 2147483647.0) r = 0x7FFFFFFF;
    else if (d <= -2147483648.0) r = (int32_t)0x80000000;
    else r = (int32_t)d;
    return 0xFFF8000000000000ull | (uint32_t)r;
}
static inline uint64_t ppc_fctiw(Cpu* c, double d) {
    switch (c->fpscr & 3) {
    case 0: d = nearbyint(d); break; /* default host mode is round-to-nearest-even */
    case 1: d = trunc(d); break;
    case 2: d = ceil(d); break;
    case 3: d = floor(d); break;
    }
    return ppc_fctiwz(d);
}
static inline double ppc_fsel(double a, double b, double cc) { return a >= 0.0 ? cc : b; }

/* ---- paired single quantization ---- */
/* 2^e for the 6-bit signed GQR scale, built from float bits (no libm call) */
static inline float psq_pow2(int e) { return u32_as_f32((uint32_t)(127 + e) << 23); }
static inline double psq_dequant(uint32_t data, uint32_t type, uint32_t scale) {
    if (type < 4) return ppc_lfs_value(data);
    float s = psq_pow2(-(int)((int32_t)(scale << 26) >> 26));
    switch (type) {
    case 4: return (float)(uint8_t)data * s;
    case 5: return (float)(uint16_t)data * s;
    case 6: return (float)(int8_t)data * s;
    case 7: return (float)(int16_t)data * s;
    default: return ppc_lfs_value(data);
    }
}
static inline uint32_t psq_quant(double d, uint32_t type, uint32_t scale) {
    if (type < 4) return ppc_psq_bits(d);
    float v = (float)d;
    if (__builtin_expect(v != v, 0)) v = (f64_as_u64(d) >> 63) ? -INFINITY : INFINITY;
    float s = psq_pow2((int)((int32_t)(scale << 26) >> 26));
    switch (type) {
    case 4: v *= s; v = v < 0 ? 0 : v > 255 ? 255 : v; return (uint8_t)(uint32_t)v;
    case 5: v *= s; v = v < 0 ? 0 : v > 65535 ? 65535 : v; return (uint16_t)(uint32_t)v;
    case 6: v *= s; v = v < -128 ? -128 : v > 127 ? 127 : v; return (uint8_t)(int32_t)v;
    case 7: v *= s; v = v < -32768 ? -32768 : v > 32767 ? 32767 : v; return (uint16_t)(int32_t)v;
    default: return ppc_psq_bits(d);
    }
}
#ifndef PPC_GQR_STATIC_FLOAT
#define PPC_GQR_STATIC_FLOAT 0
#endif
static inline __attribute__((always_inline)) void psq_load_gqr(uint32_t g, double* p0, double* p1, uint32_t ea, int w) {
    uint32_t type = (g >> 16) & 7, scale = (g >> 24) & 0x3F;
    if (type < 4) {
        *p0 = ppc_lfs_value(ld32(ea));
        *p1 = w ? 1.0 : ppc_lfs_value(ld32(ea + 4));
        return;
    }
    int sz = (type == 4 || type == 6) ? 1 : (type == 5 || type == 7) ? 2 : 4;
    uint32_t d0 = sz == 1 ? ld8(ea) : sz == 2 ? ld16(ea) : ld32(ea);
    *p0 = psq_dequant(d0, type, scale);
    if (w) *p1 = 1.0;
    else {
        uint32_t d1 = sz == 1 ? ld8(ea + 1) : sz == 2 ? ld16(ea + 2) : ld32(ea + 4);
        *p1 = psq_dequant(d1, type, scale);
    }
}
static inline __attribute__((always_inline)) void psq_load_l(Cpu* c, double* p0, double* p1, uint32_t ea, int w, int i) {
    if (((PPC_GQR_STATIC_FLOAT >> i) & 1) || __builtin_expect(((c->gqr[i] >> 16) & 7) < 4, 1)) {
        *p0 = ppc_lfs_value(ld32(ea));
        *p1 = w ? 1.0 : ppc_lfs_value(ld32(ea + 4));
        return;
    }
    psq_load_gqr(c->gqr[i], p0, p1, ea, w);
}
static inline __attribute__((always_inline)) void psq_load(Cpu* c, int fd, uint32_t ea, int w, int i) {
    psq_load_l(c, &c->f[fd].ps0, &c->f[fd].ps1, ea, w, i);
}
static inline __attribute__((always_inline)) void psq_store_gqr(uint32_t g, double v0, double v1, uint32_t ea, int w) {
    uint32_t type = g & 7, scale = (g >> 8) & 0x3F;
    if (type < 4) {
        st32(ea, ppc_psq_bits(v0));
        if (!w) st32(ea + 4, ppc_psq_bits(v1));
        return;
    }
    int sz = (type == 4 || type == 6) ? 1 : (type == 5 || type == 7) ? 2 : 4;
    uint32_t d0 = psq_quant(v0, type, scale);
    if (sz == 1) st8(ea, d0); else if (sz == 2) st16(ea, d0); else st32(ea, d0);
    if (!w) {
        uint32_t d1 = psq_quant(v1, type, scale);
        if (sz == 1) st8(ea + 1, d1); else if (sz == 2) st16(ea + 2, d1); else st32(ea + 4, d1);
    }
}
static inline __attribute__((always_inline)) void psq_store_l(Cpu* c, double v0, double v1, uint32_t ea, int w, int i) {
    if (((PPC_GQR_STATIC_FLOAT >> i) & 1) || __builtin_expect((c->gqr[i] & 7) < 4, 1)) {
        st32(ea, ppc_psq_bits(v0));
        if (!w) st32(ea + 4, ppc_psq_bits(v1));
        return;
    }
    psq_store_gqr(c->gqr[i], v0, v1, ea, w);
}
static inline __attribute__((always_inline)) void psq_store(Cpu* c, int fs, uint32_t ea, int w, int i) {
    psq_store_l(c, c->f[fs].ps0, c->f[fs].ps1, ea, w, i);
}

#ifdef __cplusplus
}
#endif
