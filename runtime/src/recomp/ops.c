/* Semantics of the Espresso instructions that don't change control flow, one function per
 * instruction form, for the on-device recompiler (recomp/emit.cpp).
 *
 * Each function decodes its operands from the instruction word `w` itself. The recompiler emits a
 * call per guest instruction with `w` (and `addr`) as constants; after inlining, LLVM folds the
 * decoding away, so the result is the same as tools/recomp/ppc2c.py's C (which this is a port
 * of; semantics follow Cemu's interpreter). This file is compiled to LLVM bitcode at APK build
 * time (runtime code, no game code) and natively for ppcop_select().
 *
 * Branches, calls, returns and indirect jumps are handled by the recompiler, not here.
 */
#include "ppc.h"

#define OP(name) __attribute__((always_inline)) void ppcop_##name(Cpu* __restrict c, uint32_t w, uint32_t addr)
#define D ((w >> 21) & 31)
#define A ((w >> 16) & 31)
#define B ((w >> 11) & 31)
#define CC ((w >> 6) & 31)
#define SIMM ((uint32_t)(int32_t)(int16_t)(w & 0xFFFF))
#define UIMM (w & 0xFFFFu)
#define RA0 (A ? c->r[A] : 0u)
#define RC (w & 1)
#define OE ((w >> 10) & 1)
#define F0(n) c->f[n].ps0
#define F1(n) c->f[n].ps1
#define UNUSED (void)addr

static inline void rc0(Cpu* c, uint32_t w, uint32_t v) { if (w & 1) cr0_rc(c, v); }
static inline void fprc(Cpu* c, uint32_t w) { if (w & 1) c->cr[4] = c->cr[5] = c->cr[6] = c->cr[7] = 0; }
static inline uint32_t ppc_mask(uint32_t mb, uint32_t me) {
    uint32_t m = 0;
    for (uint32_t i = mb;; i = (i + 1) & 31) {
        m |= 1u << (31 - i);
        if (i == me) break;
    }
    return m;
}
static inline void set_ov(Cpu* c, uint8_t o) { c->xer_ov = o; c->xer_so |= o; }
static inline void trap_if(Cpu* c, uint32_t to, uint32_t x, uint32_t y, uint32_t addr) {
    if (to == 31) { ppc_trap(c, addr); return; }
    if (((to & 16) && (int32_t)x < (int32_t)y) || ((to & 8) && (int32_t)x > (int32_t)y) || ((to & 4) && x == y) ||
        ((to & 2) && x < y) || ((to & 1) && x > y))
        ppc_trap(c, addr);
}

/* function entry: trace and the per-core check (as PPC_ENTER in ppc.h); `addr` is the function, `w`
 * its size. Where it continues: 0 from the start, else see ppc_entry (emit.cpp branches on it). */
__attribute__((always_inline)) uint32_t ppcop_enter(Cpu* __restrict c, uint32_t w, uint32_t addr) {
    /* one load from the Cpu and a branch (the thread's copy of g_core_preempt, threads.cpp; the global
       array cost a GOT load, the core index and the flag: ~4% of the game thread on a Helio G85). While
       tracing is on the flags stay set and ppc_entry traces */
    if (__builtin_expect(c->preempt, 0)) return ppc_entry(c, addr, w);
    return 0;
}

/* ---- condition register (op 19) ---- */
OP(crand) { UNUSED; c->cr[D] = c->cr[A] & c->cr[B]; }
OP(cror) { UNUSED; c->cr[D] = c->cr[A] | c->cr[B]; }
OP(crxor) { UNUSED; c->cr[D] = c->cr[A] ^ c->cr[B]; }
OP(crnand) { UNUSED; c->cr[D] = !(c->cr[A] & c->cr[B]); }
OP(crnor) { UNUSED; c->cr[D] = !(c->cr[A] | c->cr[B]); }
OP(creqv) { UNUSED; c->cr[D] = !(c->cr[A] ^ c->cr[B]); }
OP(crandc) { UNUSED; c->cr[D] = c->cr[A] & !c->cr[B]; }
OP(crorc) { UNUSED; c->cr[D] = c->cr[A] | !c->cr[B]; }
OP(mcrf) { UNUSED; memmove(&c->cr[4 * (D >> 2)], &c->cr[4 * (A >> 2)], 4); }
OP(isync) { UNUSED; (void)c; (void)w; __atomic_thread_fence(__ATOMIC_ACQUIRE); }

/* ---- integer immediate ---- */
OP(addi) { UNUSED; c->r[D] = RA0 + SIMM; }
OP(addis) { UNUSED; c->r[D] = RA0 + (UIMM << 16); }
OP(addic) { UNUSED; uint64_t t = (uint64_t)c->r[A] + SIMM; c->r[D] = (uint32_t)t; c->xer_ca = (uint8_t)(t >> 32); if ((w >> 26) == 13) cr0_rc(c, c->r[D]); }
OP(subfic) { UNUSED; uint64_t t = (uint64_t)(uint32_t)~c->r[A] + SIMM + 1; c->r[D] = (uint32_t)t; c->xer_ca = (uint8_t)(t >> 32); }
/* unsigned: the same low 32 bits without signed overflow, which is undefined in C and lets the
   compiler assume it never happens; the game overflows on purpose (original project defb89f) */
OP(mulli) { UNUSED; c->r[D] = c->r[A] * SIMM; }
OP(cmpli) { UNUSED; cr_set_u(c, D >> 2, c->r[A], UIMM); }
OP(cmpi) { UNUSED; cr_set_s(c, D >> 2, (int32_t)c->r[A], (int32_t)SIMM); }
OP(ori) { UNUSED; c->r[A] = c->r[D] | UIMM; }
OP(oris) { UNUSED; c->r[A] = c->r[D] | (UIMM << 16); }
OP(xori) { UNUSED; c->r[A] = c->r[D] ^ UIMM; }
OP(xoris) { UNUSED; c->r[A] = c->r[D] ^ (UIMM << 16); }
OP(andi) { UNUSED; c->r[A] = c->r[D] & UIMM; cr0_rc(c, c->r[A]); }
OP(andis) { UNUSED; c->r[A] = c->r[D] & (UIMM << 16); cr0_rc(c, c->r[A]); }

/* ---- rotates ---- */
OP(rlwinm) { UNUSED; c->r[A] = rotl32(c->r[D], B) & ppc_mask(CC, (w >> 1) & 31); rc0(c, w, c->r[A]); }
OP(rlwimi) { UNUSED; uint32_t m = ppc_mask(CC, (w >> 1) & 31); c->r[A] = (rotl32(c->r[D], B) & m) | (c->r[A] & ~m); rc0(c, w, c->r[A]); }
OP(rlwnm) { UNUSED; c->r[A] = rotl32(c->r[D], c->r[B] & 31) & ppc_mask(CC, (w >> 1) & 31); rc0(c, w, c->r[A]); }

/* ---- integer loads / stores, D-form ----
 * The offset is added to the register in 32 bits and wraps, as the console computes the address. */
#define DP(off) (PPC_MEM_BASE + (uint64_t)(uint32_t)(RA0 + (uint32_t)(int32_t)(off)))
static inline uint32_t ld32p(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return __builtin_bswap32(v); }
static inline uint16_t ld16p(const uint8_t* p) { uint16_t v; memcpy(&v, p, 2); return __builtin_bswap16(v); }
static inline uint64_t ld64p(const uint8_t* p) { uint64_t v; memcpy(&v, p, 8); return __builtin_bswap64(v); }
static inline void st32p(uint8_t* p, uint32_t v) { v = __builtin_bswap32(v); memcpy(p, &v, 4); }
static inline void st16p(uint8_t* p, uint16_t v) { v = __builtin_bswap16(v); memcpy(p, &v, 2); }
static inline void st64p(uint8_t* p, uint64_t v) { v = __builtin_bswap64(v); memcpy(p, &v, 8); }
static inline double ldf32p(const uint8_t* p) { return ppc_lfs_value(ld32p(p)); }
OP(lwz) { UNUSED; c->r[D] = ld32p(DP(SIMM)); }
OP(lwzu) { UNUSED; uint32_t ea = c->r[A] + SIMM; c->r[D] = ld32(ea); c->r[A] = ea; }
OP(lbz) { UNUSED; c->r[D] = *DP(SIMM); }
OP(lbzu) { UNUSED; uint32_t ea = c->r[A] + SIMM; c->r[D] = ld8(ea); c->r[A] = ea; }
OP(lhz) { UNUSED; c->r[D] = ld16p(DP(SIMM)); }
OP(lhzu) { UNUSED; uint32_t ea = c->r[A] + SIMM; c->r[D] = ld16(ea); c->r[A] = ea; }
OP(lha) { UNUSED; c->r[D] = (uint32_t)(int32_t)(int16_t)ld16p(DP(SIMM)); }
OP(lhau) { UNUSED; uint32_t ea = c->r[A] + SIMM; c->r[D] = (uint32_t)(int32_t)(int16_t)ld16(ea); c->r[A] = ea; }
OP(stw) { UNUSED; st32p(DP(SIMM), c->r[D]); }
OP(stwu) { UNUSED; uint32_t ea = c->r[A] + SIMM; st32(ea, c->r[D]); c->r[A] = ea; }
OP(stb) { UNUSED; *DP(SIMM) = (uint8_t)c->r[D]; }
OP(stbu) { UNUSED; uint32_t ea = c->r[A] + SIMM; st8(ea, (uint8_t)c->r[D]); c->r[A] = ea; }
OP(sth) { UNUSED; st16p(DP(SIMM), (uint16_t)c->r[D]); }
OP(sthu) { UNUSED; uint32_t ea = c->r[A] + SIMM; st16(ea, (uint16_t)c->r[D]); c->r[A] = ea; }
OP(lmw) { UNUSED; uint32_t ea = RA0 + SIMM; for (uint32_t r = D; r < 32; r++) c->r[r] = ld32(ea + 4 * (r - D)); }
OP(stmw) { UNUSED; uint32_t ea = RA0 + SIMM; for (uint32_t r = D; r < 32; r++) st32(ea + 4 * (r - D), c->r[r]); }

/* ---- floating point loads / stores, D-form ---- */
int ppc_is_single(double d) __attribute__((const, nothrow));
int ppc_is_float(double d) __attribute__((const, nothrow));
static inline uint32_t stfs_bits(double d) { return ppc_is_float(d) ? f32_as_u32((float)d) : ppc_stfs_bits(d); }
static inline uint32_t psq_bits(double d) {
    if (!ppc_is_float(d)) return ppc_psq_bits(d);
    uint32_t w = f32_as_u32((float)d);
    return w & 0x7F800000u ? w : w & 0x80000000u;
}
OP(lfs) { UNUSED; double v = ldf32p(DP(SIMM)); F0(D) = v; F1(D) = v; }
OP(lfsu) { UNUSED; uint32_t ea = c->r[A] + SIMM; double v = ldf32(ea); F0(D) = v; F1(D) = v; c->r[A] = ea; }
OP(lfd) { UNUSED; F0(D) = u64_as_f64(ld64p(DP(SIMM))); }
OP(lfdu) { UNUSED; uint32_t ea = c->r[A] + SIMM; F0(D) = ldf64(ea); c->r[A] = ea; }
OP(stfs) { UNUSED; st32p(DP(SIMM), stfs_bits(F0(D))); }
OP(stfsu) { UNUSED; uint32_t ea = c->r[A] + SIMM; st32(ea, stfs_bits(F0(D))); c->r[A] = ea; }
OP(stfd) { UNUSED; st64p(DP(SIMM), f64_as_u64(F0(D))); }
OP(stfdu) { UNUSED; uint32_t ea = c->r[A] + SIMM; stf64(ea, F0(D)); c->r[A] = ea; }
#define PSQ_OFF ((uint32_t)((int32_t)(w << 20) >> 20))
/* paired-single quantized loads and stores: the game's GQRs are almost always type 0 (plain
   floats), which is two 32-bit loads or stores. That path is inlined; the scaled integer types go
   through the shared helpers (ppc.h), which LLVM kept out of line anyway (psq_load was ~5% of the
   game thread on a Helio G85 when every psq_l called it). */
#define INLINE static inline __attribute__((always_inline))
typedef float V2f __attribute__((vector_size(8)));
typedef uint32_t V2u __attribute__((vector_size(8)));
typedef uint8_t V8b __attribute__((vector_size(8)));
typedef double V2d __attribute__((vector_size(16)));
typedef uint64_t V2q __attribute__((vector_size(16)));
typedef double FprPair __attribute__((vector_size(16), aligned(8), may_alias));
int ppc_is_single2(V2d d) __attribute__((const, nothrow));
int ppc_is_float2(V2d d) __attribute__((const, nothrow));
int ppc_is_flushed2(V2d d) __attribute__((const, nothrow));
#define FV(n) (*(FprPair*)&c->f[n])
#define NARROW(v) __builtin_convertvector(v, V2f)
#define WIDE(v) __builtin_convertvector(v, V2d)
#define MIN_SINGLE ((float)PPC_MIN_SINGLE)
INLINE V2u pair_swap(V2u v) { V8b b = (V8b)v; return (V2u)__builtin_shufflevector(b, b, 3, 2, 1, 0, 7, 6, 5, 4); }
INLINE int pair_all(V2u m) { return (uint64_t)m == ~0ull; }
#if defined(__aarch64__)
INLINE int pair_ordered(V2f v) { float m = __builtin_reduce_minimum(v); return m == m; }
INLINE int pair_normal(V2f v) { return __builtin_reduce_minimum(__builtin_elementwise_abs(v)) > MIN_SINGLE; }
#else
INLINE int pair_ordered(V2f v) { return pair_all((V2u)(v == v)); }
INLINE int pair_normal(V2f v) { return pair_all((V2u)(__builtin_elementwise_abs(v) > MIN_SINGLE)); }
#endif
PPC_COLD_PRESERVE static V2d psq_get_nan(V2u w) { return (V2d){ppc_lfs_value(w[0]), ppc_lfs_value(w[1])}; }
PPC_COLD_PRESERVE static void psq_put_slow(uint8_t* p, V2d d) { st32p(p, ppc_psq_bits(d[0])); st32p(p + 4, ppc_psq_bits(d[1])); }
INLINE V2d psq_get(const uint8_t* p) {
    V2u w;
    memcpy(&w, p, 8);
    w = pair_swap(w);
    return __builtin_expect(pair_ordered((V2f)w), 1) ? WIDE((V2f)w) : psq_get_nan(w);
}
INLINE void psq_put(uint8_t* p, V2d d) {
    V2f f = NARROW(d);
    if (!ppc_is_float2(d)) {
        int same = ppc_is_single2(d) ? pair_ordered(f) : pair_all(__builtin_convertvector((V2q)(WIDE(f) == d), V2u));
        if (PPC_RARE(!same)) { psq_put_slow(p, d); return; }
    }
    V2u w = (V2u)f;
    if (!ppc_is_flushed2(d)) w &= ~((V2u)(__builtin_elementwise_abs(f) < MIN_SINGLE) & 0x7FFFFFFFu);
    w = pair_swap(w);
    memcpy(p, &w, 8);
}
__attribute__((noinline)) PPC_PRESERVE(preserve_all) static V2f psq_load_far(uint32_t gqr, uint32_t ea, int w) {
    Cpu c;
    double p0, p1;
    c.gqr[0] = gqr;
    psq_load_l(&c, &p0, &p1, ea, w, 0);
    return (V2f){(float)p0, (float)p1};
}
__attribute__((noinline)) PPC_PRESERVE(preserve_all) static void psq_store_far(uint32_t gqr, double p0, double p1, uint32_t ea, int w) {
    Cpu c;
    c.gqr[0] = gqr;
    psq_store_l(&c, p0, p1, ea, w, 0);
}
INLINE void psq_ld_at(Cpu* c, int fd, const uint8_t* p, uint32_t ea, int w, int i) {
    int far = !__builtin_expect(((c->gqr[i] >> 16) & 7) < 4, 1);
    if (!w) { FV(fd) = far ? WIDE(psq_load_far(c->gqr[i], ea, 0)) : psq_get(p); return; }
    c->f[fd].ps0 = far ? psq_load_far(c->gqr[i], ea, 1)[0] : ppc_lfs_value(ld32p(p));
    c->f[fd].ps1 = 1.0;
}
INLINE void psq_st_at(Cpu* c, int fs, uint8_t* p, uint32_t ea, int w, int i) {
    if (!__builtin_expect((c->gqr[i] & 7) < 4, 1)) psq_store_far(c->gqr[i], c->f[fs].ps0, c->f[fs].ps1, ea, w);
    else if (w) st32p(p, psq_bits(c->f[fs].ps0));
    else psq_put(p, FV(fs));
}
#define psq_ld(c, fd, ea, w, i) psq_ld_at(c, fd, ppc_ptr(ea), ea, w, i)
#define psq_st(c, fs, ea, w, i) psq_st_at(c, fs, ppc_ptr(ea), ea, w, i)
/* D-form (as DP above) */
#define psq_ld_d(c, fd, ra, off, w, i) psq_ld_at(c, fd, PPC_MEM_BASE + (uint64_t)((ra) + (uint32_t)(off)), (ra) + (uint32_t)(off), w, i)
#define psq_st_d(c, fs, ra, off, w, i) psq_st_at(c, fs, PPC_MEM_BASE + (uint64_t)((ra) + (uint32_t)(off)), (ra) + (uint32_t)(off), w, i)
OP(psq_l) { UNUSED; psq_ld_d(c, D, RA0, (int32_t)PSQ_OFF, (w >> 15) & 1, (w >> 12) & 7); }
OP(psq_lu) { UNUSED; uint32_t ea = c->r[A] + PSQ_OFF; psq_ld(c, D, ea, (w >> 15) & 1, (w >> 12) & 7); c->r[A] = ea; }
OP(psq_st) { UNUSED; psq_st_d(c, D, RA0, (int32_t)PSQ_OFF, (w >> 15) & 1, (w >> 12) & 7); }
OP(psq_stu) { UNUSED; uint32_t ea = c->r[A] + PSQ_OFF; psq_st(c, D, ea, (w >> 15) & 1, (w >> 12) & 7); c->r[A] = ea; }

/* ---- traps, system call ---- */
OP(twi) { trap_if(c, D, c->r[A], SIMM, addr); }
OP(tw) { trap_if(c, D, c->r[A], c->r[B], addr); }
OP(unimplemented) { ppc_unimplemented(c, addr, w); }
OP(undefcall) { (void)w; ppc_undef_call(c, addr); }

/* ---- op 31: XO-form arithmetic ---- */
OP(add) {
    UNUSED;
    uint32_t x = c->r[A], y = c->r[B], r = x + y;
    c->r[D] = r;
    if (OE) set_ov(c, (uint8_t)((~(x ^ y) & (x ^ r)) >> 31));
    rc0(c, w, r);
}
OP(subf) {
    UNUSED;
    uint32_t x = ~c->r[A], y = c->r[B], r = c->r[B] - c->r[A];
    c->r[D] = r;
    if (OE) set_ov(c, (uint8_t)((~(x ^ y) & (x ^ r)) >> 31));
    rc0(c, w, r);
}
#define CARRY(expr) do { uint64_t t = (expr); c->r[D] = (uint32_t)t; c->xer_ca = (uint8_t)(t >> 32); rc0(c, w, c->r[D]); } while (0)
OP(addc) { UNUSED; CARRY((uint64_t)c->r[A] + c->r[B]); }
OP(adde) { UNUSED; CARRY((uint64_t)c->r[A] + c->r[B] + c->xer_ca); }
OP(subfc) { UNUSED; CARRY((uint64_t)(uint32_t)~c->r[A] + c->r[B] + 1); }
OP(subfe) { UNUSED; CARRY((uint64_t)(uint32_t)~c->r[A] + c->r[B] + c->xer_ca); }
OP(addme) { UNUSED; CARRY((uint64_t)c->r[A] + c->xer_ca + 0xFFFFFFFFu); }
OP(addze) { UNUSED; CARRY((uint64_t)c->r[A] + c->xer_ca); }
OP(subfme) { UNUSED; CARRY((uint64_t)(uint32_t)~c->r[A] + c->xer_ca + 0xFFFFFFFFu); }
OP(subfze) { UNUSED; CARRY((uint64_t)(uint32_t)~c->r[A] + c->xer_ca); }
OP(neg) {
    UNUSED;
    uint32_t a = c->r[A];
    if (OE) set_ov(c, a == 0x80000000u);
    c->r[D] = 0u - a;
    rc0(c, w, c->r[D]);
}
OP(mullw) {
    UNUSED;
    int64_t t = (int64_t)(int32_t)c->r[A] * (int32_t)c->r[B];
    c->r[D] = (uint32_t)t;
    if (OE) set_ov(c, t != (int32_t)t);
    rc0(c, w, c->r[D]);
}
OP(mulhw) { UNUSED; c->r[D] = (uint32_t)(((int64_t)(int32_t)c->r[A] * (int32_t)c->r[B]) >> 32); rc0(c, w, c->r[D]); }
OP(mulhwu) { UNUSED; c->r[D] = (uint32_t)(((uint64_t)c->r[A] * c->r[B]) >> 32); rc0(c, w, c->r[D]); }
OP(divw) {
    UNUSED;
    uint32_t a = c->r[A], b = c->r[B];
    if (OE) set_ov(c, b == 0 || (a == 0x80000000u && b == 0xFFFFFFFFu));
    c->r[D] = ppc_divw(a, b);
    rc0(c, w, c->r[D]);
}
OP(divwu) {
    UNUSED;
    uint32_t a = c->r[A], b = c->r[B];
    if (OE) set_ov(c, b == 0);
    c->r[D] = ppc_divwu(a, b);
    rc0(c, w, c->r[D]);
}

/* ---- op 31: logical, shifts, extends (rS = D) ---- */
OP(and) { UNUSED; c->r[A] = c->r[D] & c->r[B]; rc0(c, w, c->r[A]); }
OP(or) { UNUSED; c->r[A] = c->r[D] | c->r[B]; rc0(c, w, c->r[A]); }
OP(xor) { UNUSED; c->r[A] = c->r[D] ^ c->r[B]; rc0(c, w, c->r[A]); }
OP(andc) { UNUSED; c->r[A] = c->r[D] & ~c->r[B]; rc0(c, w, c->r[A]); }
OP(orc) { UNUSED; c->r[A] = c->r[D] | ~c->r[B]; rc0(c, w, c->r[A]); }
OP(nand) { UNUSED; c->r[A] = ~(c->r[D] & c->r[B]); rc0(c, w, c->r[A]); }
OP(nor) { UNUSED; c->r[A] = ~(c->r[D] | c->r[B]); rc0(c, w, c->r[A]); }
OP(eqv) { UNUSED; c->r[A] = ~(c->r[D] ^ c->r[B]); rc0(c, w, c->r[A]); }
OP(slw) { UNUSED; uint32_t n = c->r[B]; c->r[A] = (n & 0x20) ? 0 : c->r[D] << (n & 31); rc0(c, w, c->r[A]); }
OP(srw) { UNUSED; uint32_t n = c->r[B]; c->r[A] = (n & 0x20) ? 0 : c->r[D] >> (n & 31); rc0(c, w, c->r[A]); }
OP(sraw) {
    UNUSED;
    uint32_t n = c->r[B] & 0x3F;
    int32_t s = (int32_t)c->r[D];
    if (n > 31) { c->r[A] = (uint32_t)(s >> 31); c->xer_ca = s < 0; }
    else { c->r[A] = (uint32_t)(s >> n); c->xer_ca = s < 0 && n && ((uint32_t)s << (32 - n)) != 0; }
    rc0(c, w, c->r[A]);
}
OP(srawi) {
    UNUSED;
    uint32_t sh = B;
    int32_t s = (int32_t)c->r[D];
    if (sh == 0) { c->r[A] = (uint32_t)s; c->xer_ca = 0; }
    else { c->xer_ca = s < 0 && (s & ((1u << sh) - 1)); c->r[A] = (uint32_t)(s >> sh); }
    rc0(c, w, c->r[A]);
}
OP(cntlzw) { UNUSED; uint32_t s = c->r[D]; c->r[A] = s ? (uint32_t)__builtin_clz(s) : 32; rc0(c, w, c->r[A]); }
OP(extsb) { UNUSED; c->r[A] = (uint32_t)(int32_t)(int8_t)c->r[D]; rc0(c, w, c->r[A]); }
OP(extsh) { UNUSED; c->r[A] = (uint32_t)(int32_t)(int16_t)c->r[D]; rc0(c, w, c->r[A]); }
OP(cmp) { UNUSED; cr_set_s(c, D >> 2, (int32_t)c->r[A], (int32_t)c->r[B]); }
OP(cmpl) { UNUSED; cr_set_u(c, D >> 2, c->r[A], c->r[B]); }

/* ---- op 31: indexed loads / stores ---- */
#define EAX (RA0 + c->r[B])
OP(lwzx) { UNUSED; c->r[D] = ld32(EAX); }
OP(lbzx) { UNUSED; c->r[D] = ld8(EAX); }
OP(lhzx) { UNUSED; c->r[D] = ld16(EAX); }
OP(lhax) { UNUSED; c->r[D] = (uint32_t)(int32_t)(int16_t)ld16(EAX); }
OP(lwzux) { UNUSED; uint32_t ea = c->r[A] + c->r[B]; c->r[D] = ld32(ea); c->r[A] = ea; }
OP(lbzux) { UNUSED; uint32_t ea = c->r[A] + c->r[B]; c->r[D] = ld8(ea); c->r[A] = ea; }
OP(lhzux) { UNUSED; uint32_t ea = c->r[A] + c->r[B]; c->r[D] = ld16(ea); c->r[A] = ea; }
OP(lhaux) { UNUSED; uint32_t ea = c->r[A] + c->r[B]; c->r[D] = (uint32_t)(int32_t)(int16_t)ld16(ea); c->r[A] = ea; }
OP(stwx) { UNUSED; st32(EAX, c->r[D]); }
OP(stbx) { UNUSED; st8(EAX, (uint8_t)c->r[D]); }
OP(sthx) { UNUSED; st16(EAX, (uint16_t)c->r[D]); }
OP(stwux) { UNUSED; uint32_t ea = c->r[A] + c->r[B]; st32(ea, c->r[D]); c->r[A] = ea; }
OP(stbux) { UNUSED; uint32_t ea = c->r[A] + c->r[B]; st8(ea, (uint8_t)c->r[D]); c->r[A] = ea; }
OP(sthux) { UNUSED; uint32_t ea = c->r[A] + c->r[B]; st16(ea, (uint16_t)c->r[D]); c->r[A] = ea; }
OP(lwbrx) { UNUSED; c->r[D] = __builtin_bswap32(ld32(EAX)); }
OP(lhbrx) { UNUSED; c->r[D] = __builtin_bswap16(ld16(EAX)); }
OP(stwbrx) { UNUSED; st32(EAX, __builtin_bswap32(c->r[D])); }
OP(sthbrx) { UNUSED; st16(EAX, __builtin_bswap16((uint16_t)c->r[D])); }
OP(lwarx) { UNUSED; c->r[D] = ppc_lwarx(c, EAX); }
OP(stwcx) { UNUSED; ppc_stwcx(c, EAX, c->r[D]); }
OP(lswi) {
    UNUSED;
    uint32_t n = B ? B : 32, ea = RA0, r = (D - 1) & 31;
    for (uint32_t i = 0; i < n; i++) {
        if (i % 4 == 0) { r = (r + 1) & 31; c->r[r] = 0; }
        c->r[r] |= (uint32_t)ld8(ea + i) << (24 - 8 * (i % 4));
    }
}
OP(stswi) {
    UNUSED;
    uint32_t n = B ? B : 32, ea = RA0, r = (D - 1) & 31;
    for (uint32_t i = 0; i < n; i++) {
        if (i % 4 == 0) r = (r + 1) & 31;
        st8(ea + i, (uint8_t)(c->r[r] >> (24 - 8 * (i % 4))));
    }
}
OP(lfsx) { UNUSED; double v = ldf32(EAX); F0(D) = v; F1(D) = v; }
OP(lfsux) { UNUSED; uint32_t ea = c->r[A] + c->r[B]; double v = ldf32(ea); F0(D) = v; F1(D) = v; c->r[A] = ea; }
OP(lfdx) { UNUSED; F0(D) = ldf64(EAX); }
OP(lfdux) { UNUSED; uint32_t ea = c->r[A] + c->r[B]; F0(D) = ldf64(ea); c->r[A] = ea; }
OP(stfsx) { UNUSED; st32(EAX, stfs_bits(F0(D))); }
OP(stfsux) { UNUSED; uint32_t ea = c->r[A] + c->r[B]; st32(ea, stfs_bits(F0(D))); c->r[A] = ea; }
OP(stfdx) { UNUSED; stf64(EAX, F0(D)); }
OP(stfdux) { UNUSED; uint32_t ea = c->r[A] + c->r[B]; stf64(ea, F0(D)); c->r[A] = ea; }
OP(stfiwx) { UNUSED; st32(EAX, (uint32_t)f64_as_u64(F0(D))); }

/* cache ops are no-ops except dcbz; sync/eieio are real barriers (see ppc2c.py) */
OP(dcbz) { UNUSED; ppc_dcbz(EAX); }
OP(sync) { UNUSED; (void)c; (void)w; __atomic_thread_fence(__ATOMIC_SEQ_CST); }
OP(nop) { UNUSED; (void)c; (void)w; }

/* ---- op 31: special registers ---- */
#define SPR (((w >> 16) & 0x1F) | (((w >> 11) & 0x1F) << 5))
OP(mfspr) {
    UNUSED;
    uint32_t spr = SPR, v = 0;
    if (spr == 8) v = c->lr;
    else if (spr == 9) v = c->ctr;
    else if (spr == 1) v = ppc_mfxer(c);
    else if (spr >= 912 && spr <= 919) v = c->gqr[spr - 912];
    else if (spr >= 896 && spr <= 903) v = c->gqr[spr - 896];
    else if (spr == 268 || spr == 269) v = (uint32_t)(ppc_timebase() >> (spr == 268 ? 0 : 32));
    c->r[D] = v;
}
OP(mtspr) {
    UNUSED;
    uint32_t spr = SPR, v = c->r[D];
    if (spr == 8) c->lr = v;
    else if (spr == 9) c->ctr = v;
    else if (spr == 1) ppc_mtxer(c, v);
    else if (spr >= 912 && spr <= 919) c->gqr[spr - 912] = v;
    else if (spr >= 896 && spr <= 903) c->gqr[spr - 896] = v;
}
OP(mftb) { UNUSED; c->r[D] = (uint32_t)(ppc_timebase() >> (SPR == 268 ? 0 : 32)); }
OP(mfcr) { UNUSED; c->r[D] = ppc_mfcr(c); }
OP(mtcrf) { UNUSED; ppc_mtcrf(c, (w >> 12) & 0xFF, c->r[D]); }
OP(mcrxr) {
    UNUSED;
    uint32_t f = D >> 2;
    c->cr[4 * f] = c->xer_so; c->cr[4 * f + 1] = c->xer_ov; c->cr[4 * f + 2] = c->xer_ca; c->cr[4 * f + 3] = 0;
    c->xer_so = c->xer_ov = c->xer_ca = 0;
}

/* ---- single precision results ---- */
#define RARE_ARGS double a, double b, double c
#define RARE_FN(name, expr) \
    __attribute__((noinline, cold)) PPC_PRESERVE(preserve_all) static float rare_##name(RARE_ARGS) { (void)a; (void)b; (void)c; return (float)(expr); }
RARE_FN(rsp, to_single(a))
RARE_FN(adds, ppc_adds(a, b))
RARE_FN(subs, ppc_subs(a, b))
RARE_FN(divs, ppc_divs(a, b))
RARE_FN(muls, ppc_muls(a, c))
RARE_FN(madds, ppc_madds(a, c, b, 0, 0))
RARE_FN(msubs, ppc_madds(a, c, b, 1, 0))
RARE_FN(nmadds, ppc_madds(a, c, b, 0, 1))
RARE_FN(nmsubs, ppc_madds(a, c, b, 1, 1))
INLINE int is_rare(float f) { return PPC_RARE(!(fabsf(f) > (float)PPC_MIN_SINGLE)) && f != 0; }
#define BOTH(x, y) (ppc_is_single(x) && ppc_is_single(y))
#define RAW_ARGS double a, double b, double c, int* tie
INLINE float raw_adds(RAW_ARGS) { (void)c; (void)tie; return BOTH(a, b) ? (float)a + (float)b : (float)(a + b); }
INLINE float raw_subs(RAW_ARGS) { (void)c; (void)tie; return BOTH(a, b) ? (float)a - (float)b : (float)(a - b); }
INLINE float raw_divs(RAW_ARGS) { (void)c; (void)tie; return BOTH(a, b) ? (float)a / (float)b : (float)(a / b); }
INLINE float raw_muls(RAW_ARGS) { (void)b; (void)tie; return BOTH(a, c) ? (float)a * (float)c : (float)(a * round25(c)); }
INLINE float raw_rsp(RAW_ARGS) { (void)b; (void)c; (void)tie; return (float)a; }
INLINE float raw_madds(RAW_ARGS) {
#if defined(__aarch64__)
    if (BOTH(a, c) && ppc_is_single(b)) return fmaf((float)a, (float)c, (float)b);
#endif
    double r = BOTH(a, c) ? a * c + b : fma(a, round25(c), b);
    *tie |= ppc_single_tie(r);
    return (float)r;
}
INLINE float raw_msubs(RAW_ARGS) { return raw_madds(a, -b, c, tie); }
#if defined(__aarch64__)
#define KEEP_APART(f) __asm__("" : "+w"(f))
#define PAIR_KEEP_APART(v) KEEP_APART(v)
#else
#define KEEP_APART(f) __asm__("" : "+x"(f))
#define PAIR_KEEP_APART(v) (void)0
#endif
INLINE float raw_nmadds(RAW_ARGS) { float f = raw_madds(a, b, c, tie); KEEP_APART(f); return -f; }
INLINE float raw_nmsubs(RAW_ARGS) { return raw_nmadds(a, -b, c, tie); }
INLINE double narrowed(double d) { return ppc_is_single(d) ? (double)(float)d : d; }
#define SINGLE_OP(name, a, b, c) ({ \
    const double a_ = (a), b_ = (b), c_ = (c); \
    int tie = 0; \
    float f_ = raw_##name(a_, b_, c_, &tie); \
    if (is_rare(f_) || PPC_RARE(tie)) f_ = rare_##name(narrowed(a_), narrowed(b_), narrowed(c_)); \
    (double)f_; })

/* ---- op 59: single precision ---- */
#define SET_SINGLE(...) do { double v = (__VA_ARGS__); F0(D) = v; F1(D) = v; fprc(c, w); } while (0)
OP(fdivs) { UNUSED; SET_SINGLE(SINGLE_OP(divs, F0(A), F0(B), 0)); }
OP(fsubs) { UNUSED; SET_SINGLE(SINGLE_OP(subs, F0(A), F0(B), 0)); }
OP(fadds) { UNUSED; SET_SINGLE(SINGLE_OP(adds, F0(A), F0(B), 0)); }
OP(fmuls) { UNUSED; SET_SINGLE(SINGLE_OP(muls, F0(A), 0, F0(CC))); }
OP(fmsubs) { UNUSED; SET_SINGLE(SINGLE_OP(msubs, F0(A), F0(B), F0(CC))); }
OP(fmadds) { UNUSED; SET_SINGLE(SINGLE_OP(madds, F0(A), F0(B), F0(CC))); }
OP(fnmsubs) { UNUSED; SET_SINGLE(SINGLE_OP(nmsubs, F0(A), F0(B), F0(CC))); }
OP(fnmadds) { UNUSED; SET_SINGLE(SINGLE_OP(nmadds, F0(A), F0(B), F0(CC))); }
OP(fres) { UNUSED; SET_SINGLE(to_single(ppc_fres(F0(B)))); }

/* ---- op 63: double precision and FPSCR ---- */
#define SET_DOUBLE(...) do { F0(D) = (__VA_ARGS__); fprc(c, w); } while (0)
OP(fdiv) { UNUSED; SET_DOUBLE(ppc_div(F0(A), F0(B))); }
OP(fsub) { UNUSED; SET_DOUBLE(ppc_double(F0(A) - F0(B), F0(A), F0(B), F0(B))); }
OP(fadd) { UNUSED; SET_DOUBLE(ppc_double(F0(A) + F0(B), F0(A), F0(B), F0(B))); }
OP(fsqrt) { UNUSED; SET_DOUBLE(ppc_double(sqrt(F0(B)), F0(B), F0(B), F0(B))); }
OP(fsel) { UNUSED; SET_DOUBLE(ppc_fsel(F0(A), F0(B), F0(CC))); }
OP(fmul) { UNUSED; SET_DOUBLE(ppc_mul(F0(A), F0(CC))); }
OP(frsqrte) { UNUSED; SET_DOUBLE(ppc_frsqrte(F0(B))); }
OP(fmsub) { UNUSED; SET_DOUBLE(ppc_madd(F0(A), F0(CC), F0(B), 1, 0)); }
OP(fmadd) { UNUSED; SET_DOUBLE(ppc_madd(F0(A), F0(CC), F0(B), 0, 0)); }
OP(fnmsub) { UNUSED; SET_DOUBLE(ppc_madd(F0(A), F0(CC), F0(B), 1, 1)); }
OP(fnmadd) { UNUSED; SET_DOUBLE(ppc_madd(F0(A), F0(CC), F0(B), 0, 1)); }
OP(fcmp) { UNUSED; cr_set_f(c, D >> 2, F0(A), F0(B)); }
OP(frsp) { UNUSED; SET_SINGLE(SINGLE_OP(rsp, F0(B), 0, 0)); }
OP(fctiwz) { UNUSED; SET_DOUBLE(u64_as_f64(ppc_fctiwz(F0(B)))); }
OP(fctiw) { UNUSED; SET_DOUBLE(u64_as_f64(ppc_fctiw(c, F0(B)))); }
OP(fmr) { UNUSED; SET_DOUBLE(F0(B)); }
OP(fneg) { UNUSED; SET_DOUBLE(-F0(B)); }
OP(fabs) { UNUSED; SET_DOUBLE(fabs(F0(B))); }
OP(fnabs) { UNUSED; SET_DOUBLE(-fabs(F0(B))); }
OP(mffs) { UNUSED; F0(D) = u64_as_f64(0xFFF8000000000000ull | c->fpscr); }
OP(mtfsf) {
    UNUSED;
    uint32_t fm = (w >> 17) & 0xFF, m = 0;
    for (int i = 0; i < 8; i++)
        if (fm & (0x80u >> i)) m |= 0xF0000000u >> (4 * i);
    c->fpscr = (c->fpscr & ~m) | ((uint32_t)f64_as_u64(F0(B)) & m);
}
OP(mtfsfi) { UNUSED; uint32_t sh = 28 - 4 * (D >> 2); c->fpscr = (c->fpscr & ~(0xFu << sh)) | (((w >> 12) & 0xF) << sh); }
OP(mtfsb1) { UNUSED; c->fpscr |= 0x80000000u >> D; }
OP(mtfsb0) { UNUSED; c->fpscr &= ~(0x80000000u >> D); }
OP(mcrfs) {
    UNUSED;
    uint32_t fd = D >> 2, sh = 28 - 4 * (A >> 2), v = (c->fpscr >> sh) & 0xF;
    c->cr[4 * fd] = v >> 3; c->cr[4 * fd + 1] = (v >> 2) & 1; c->cr[4 * fd + 2] = (v >> 1) & 1; c->cr[4 * fd + 3] = v & 1;
}

/* ---- op 4: paired singles ---- */
#define PAIR(e0, e1) do { double v0 = (e0), v1 = (e1); F0(D) = v0; F1(D) = v1; fprc(c, w); } while (0)
#define VEC_ARGS V2d a, V2d b, V2d c
#define SINGLE2(x, y) (ppc_is_single2(x) && ppc_is_single2(y))
INLINE V2d round25v(V2d d) { return (V2d)(((V2q)d + 0x8000000ull) & 0xFFFFFFFFF0000000ull); }
INLINE V2d narrowed2(V2d d) { return ppc_is_single2(d) ? WIDE(NARROW(d)) : d; }
INLINE V2f vec_adds(VEC_ARGS, int* tie) { (void)c; (void)tie; return SINGLE2(a, b) ? NARROW(a) + NARROW(b) : NARROW(a + b); }
INLINE V2f vec_subs(VEC_ARGS, int* tie) { (void)c; (void)tie; return SINGLE2(a, b) ? NARROW(a) - NARROW(b) : NARROW(a - b); }
INLINE V2f vec_divs(VEC_ARGS, int* tie) { (void)c; (void)tie; return SINGLE2(a, b) ? NARROW(a) / NARROW(b) : NARROW(a / b); }
INLINE V2f vec_muls(VEC_ARGS, int* tie) { (void)b; (void)tie; return SINGLE2(a, c) ? NARROW(a) * NARROW(c) : NARROW(a * round25v(c)); }
INLINE V2f vec_madds(VEC_ARGS, int* tie) {
#if defined(__aarch64__)
    if (SINGLE2(a, c) && ppc_is_single2(b)) return __builtin_elementwise_fma(NARROW(a), NARROW(c), NARROW(b));
    V2d r = __builtin_elementwise_fma(a, round25v(c), b);
#else
    V2d r = SINGLE2(a, c) ? a * c + b : __builtin_elementwise_fma(a, round25v(c), b);
#endif
    V2q t = (V2q)(((V2q)r << 35) == 1ull << 63);
#if defined(__aarch64__)
    *tie |= (uint64_t)__builtin_convertvector(t, V2u) != 0;
#else
    *tie |= __builtin_reduce_or(t) != 0;
#endif
    return NARROW(r);
}
INLINE V2f vec_msubs(VEC_ARGS, int* tie) { return vec_madds(a, -b, c, tie); }
INLINE V2f vec_nmadds(VEC_ARGS, int* tie) { return -vec_madds(a, b, c, tie); }
INLINE V2f vec_nmsubs(VEC_ARGS, int* tie) { return -vec_madds(a, -b, c, tie); }
#define RARE2(name) PPC_COLD_PRESERVE static V2f rare2_##name(VEC_ARGS) { return (V2f){rare_##name(a[0], b[0], c[0]), rare_##name(a[1], b[1], c[1])}; }
RARE2(adds) RARE2(subs) RARE2(divs) RARE2(muls) RARE2(madds) RARE2(msubs) RARE2(nmadds) RARE2(nmsubs)
#define PAIR_OP(name, a0, b0, c0) do { \
    const V2d a_ = (a0), b_ = (b0), c_ = (c0); \
    int tie = 0; \
    V2f v = vec_##name(a_, b_, c_, &tie); \
    if (PPC_RARE(!pair_normal(v)) || PPC_RARE(tie)) { \
        PAIR_KEEP_APART(v); \
        if (PPC_RARE(!pair_all((V2u)(__builtin_elementwise_abs(v) > MIN_SINGLE) | (V2u)(v == 0))) || tie) \
            v = rare2_##name(narrowed2(a_), narrowed2(b_), narrowed2(c_)); \
    } \
    FV(D) = WIDE(v); \
    fprc(c, w); \
} while (0)
#define NONE ((V2d){0, 0})
#define LANE(n, k) __builtin_shufflevector((V2d)FV(n), (V2d)FV(n), k, k)
OP(ps_sum0) { UNUSED; PAIR(SINGLE_OP(adds, F0(A), F1(B), 0), SINGLE_OP(rsp, F1(CC), 0, 0)); }
OP(ps_sum1) { UNUSED; PAIR(SINGLE_OP(rsp, F0(CC), 0, 0), SINGLE_OP(adds, F0(A), F1(B), 0)); }
OP(ps_muls0) { UNUSED; PAIR_OP(muls, FV(A), NONE, LANE(CC, 0)); }
OP(ps_muls1) { UNUSED; PAIR_OP(muls, FV(A), NONE, LANE(CC, 1)); }
OP(ps_madds0) { UNUSED; PAIR_OP(madds, FV(A), FV(B), LANE(CC, 0)); }
OP(ps_madds1) { UNUSED; PAIR_OP(madds, FV(A), FV(B), LANE(CC, 1)); }
OP(ps_div) { UNUSED; PAIR_OP(divs, FV(A), FV(B), NONE); }
OP(ps_sub) { UNUSED; PAIR_OP(subs, FV(A), FV(B), NONE); }
OP(ps_add) { UNUSED; PAIR_OP(adds, FV(A), FV(B), NONE); }
OP(ps_mul) { UNUSED; PAIR_OP(muls, FV(A), NONE, FV(CC)); }
OP(ps_msub) { UNUSED; PAIR_OP(msubs, FV(A), FV(B), FV(CC)); }
OP(ps_madd) { UNUSED; PAIR_OP(madds, FV(A), FV(B), FV(CC)); }
OP(ps_nmsub) { UNUSED; PAIR_OP(nmsubs, FV(A), FV(B), FV(CC)); }
OP(ps_nmadd) { UNUSED; PAIR_OP(nmadds, FV(A), FV(B), FV(CC)); }
OP(ps_sel) {
    UNUSED;
    double v0 = ppc_fsel(F0(A), F0(B), F0(CC)), v1 = ppc_fsel(F1(A), F1(B), F1(CC));
    F0(D) = v0; F1(D) = v1;
}
OP(ps_res) { UNUSED; PAIR(to_single(ppc_fres(F0(B))), to_single(ppc_fres(F1(B)))); }
OP(ps_rsqrte) { UNUSED; PAIR(to_single(ppc_frsqrte(F0(B))), to_single(ppc_frsqrte(F1(B)))); }
#define PSQX_EA(upd) (((upd) ? c->r[A] : RA0) + c->r[B])
OP(psq_lx) { UNUSED; psq_ld(c, D, PSQX_EA(0), (w >> 10) & 1, (w >> 7) & 7); }
OP(psq_lux) { UNUSED; uint32_t ea = PSQX_EA(1); psq_ld(c, D, ea, (w >> 10) & 1, (w >> 7) & 7); c->r[A] = ea; }
OP(psq_stx) { UNUSED; psq_st(c, D, PSQX_EA(0), (w >> 10) & 1, (w >> 7) & 7); }
OP(psq_stux) { UNUSED; uint32_t ea = PSQX_EA(1); psq_st(c, D, ea, (w >> 10) & 1, (w >> 7) & 7); c->r[A] = ea; }
OP(ps_cmp0) { UNUSED; cr_set_f(c, D >> 2, F0(A), F0(B)); }
OP(ps_cmp1) { UNUSED; cr_set_f(c, D >> 2, F1(A), F1(B)); }
#define UNARY(e0, e1) do { double v0 = (e0), v1 = (e1); F0(D) = v0; F1(D) = v1; fprc(c, w); } while (0)
OP(ps_neg) { UNUSED; UNARY(-F0(B), -F1(B)); }
OP(ps_mr) { UNUSED; UNARY(F0(B), F1(B)); }
OP(ps_nabs) { UNUSED; UNARY(-fabs(F0(B)), -fabs(F1(B))); }
OP(ps_abs) { UNUSED; UNARY(fabs(F0(B)), fabs(F1(B))); }
OP(ps_merge00) { UNUSED; UNARY(F0(A), F0(B)); }
OP(ps_merge01) { UNUSED; UNARY(F0(A), F1(B)); }
OP(ps_merge10) { UNUSED; UNARY(F1(A), F0(B)); }
OP(ps_merge11) { UNUSED; UNARY(F1(A), F1(B)); }
OP(dcbz_l) { UNUSED; ppc_dcbz(EAX); }
