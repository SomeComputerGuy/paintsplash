#include "../vk/shadow_blocks.h"
#include "../release.h"
#if defined(__aarch64__)
#include <arm_neon.h>
#elif defined(__x86_64__) || defined(_M_X64)
#include <immintrin.h>
#endif
#include <atomic>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

#include "gx2.h"
#include "gx2_regs.h"
#include "gx2_cmd.h"
#include "runtime.h"
#include "mem_writes.h"

using namespace Latte;

namespace gx2 {

constexpr uint32 LATTE_REG_BASE_CONFIG = 0x2000;
constexpr uint32 LATTE_REG_BASE_CONTEXT = 0xA000;
constexpr uint32 LATTE_REG_BASE_ALU_CONST = 0xC000;
constexpr uint32 LATTE_REG_BASE_LOOP_CONST = 0xF880;
constexpr uint32 LATTE_REG_BASE_RESOURCE = 0xE000;
constexpr uint32 LATTE_REG_BASE_SAMPLER = 0xF000;
constexpr uint32 kPm4MaxWords = 1u << 20;

static inline void pm4_pause() {
#if defined(__aarch64__)
    asm volatile("yield" ::: "memory");
#elif defined(__x86_64__) || defined(_M_X64)
    _mm_pause();
#endif
}

static bool track_writes_enabled() {
    static const bool on = [] {
        const char* e = getenv("PAINTSPLASH_TRACK_WRITES");
        return !e || atoi(e) != 0;
    }();
    return on;
}

static inline void pm4_load_be32(uint32_t* dst, const uint8_t* src, uint32_t count) {
    uint32_t k = 0;
#if defined(__aarch64__)
    for (; k + 4 <= count; k += 4) {
        uint8x16_t v = vld1q_u8(src + (size_t)k * 4);
        vst1q_u8(reinterpret_cast<uint8_t*>(dst + k), vrev32q_u8(v));
    }
#elif defined(__SSSE3__)
    const __m128i shuf = _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
    for (; k + 4 <= count; k += 4) {
        __m128i v = _mm_loadu_si128(reinterpret_cast<const __m128i*>(src + (size_t)k * 4));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + k), _mm_shuffle_epi8(v, shuf));
    }
#endif
    for (; k < count; k++) {
        uint32_t w;
        memcpy(&w, src + (size_t)k * 4, 4);
        dst[k] = __builtin_bswap32(w);
    }
}

struct Pm4Decoder {
    struct Frame { const uint32_t* words; uint32_t count; uint32_t i; uint32_t scratchBase; bool fromScratch; };
    uint32 ctx_control0 = 0;
    std::vector<uint32_t> shadow = std::vector<uint32_t>(kNumRegs);
    std::vector<Frame> stack_;
    std::vector<uint32_t> scratch_;
    uint32 reg(uint32 addr) { return addr < kNumRegs ? regs()[addr] : 0; }
    uint32 idx_type() { return reg(REGADDR::VGT_DMA_INDEX_TYPE); }
    uint32 num_inst() { uint32 n = reg(REGADDR::VGT_DMA_NUM_INSTANCES); return n ? n : 1; }
    void draw(uint32 prim, uint32 count, uint32 indexType, uint32 indexAddr, uint32 baseVertex) { gfx::draw(regs(), prim & 0x1F, count, indexType, indexAddr, baseVertex, num_inst()); }
    void draw_immediate(uint32 prim, uint32 count, uint32 indexType, const uint32_t* indexWords, uint32 indexWordCount, uint32 baseVertex) {
        static uint32 scratch = 0;
        if (!scratch) scratch = mem::host_alloc(0x4000 * 4, 4);
        for (uint32 k = 0; k < indexWordCount; k++) { uint32 v = indexWords[k]; if (indexType == 0 || indexType == 4) v = (v >> 16) | (v << 16); st32(scratch + 4 * k, v); }
        memw::mark(scratch, indexWordCount * 4);
        gfx::draw(regs(), prim & 0x1F, count, indexType, scratch, baseVertex, num_inst());
    }
    uint64_t sem_load(uint32 addr) { return ((uint64_t)__builtin_bswap32(ld32(addr + 4)) << 32) | __builtin_bswap32(ld32(addr)); }
    void sem_store(uint32 addr, uint64_t v) { st32(addr, __builtin_bswap32((uint32_t)v)); st32(addr + 4, __builtin_bswap32((uint32_t)(v >> 32))); }
    void semaphore(uint32 addr, uint32 op) {
        bool aligned = (addr & 7) == 0;
        uint64_t* p = aligned ? (uint64_t*)mem::ptr(addr) : nullptr;
        if (op == 6) {
            if (aligned) __atomic_add_fetch(p, 1, __ATOMIC_SEQ_CST);
            else sem_store(addr, sem_load(addr) + 1);
        } else if (op == 7) {
            for (uint32 spin = 0;; spin++) {
                bool got = false;
                if (aligned) {
                    uint64_t v = __atomic_load_n(p, __ATOMIC_SEQ_CST);
                    got = v && __atomic_compare_exchange_n(p, &v, v - 1, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
                } else if (uint64_t v = sem_load(addr)) { sem_store(addr, v - 1); got = true; }
                if (got) return;
                pm4_pause();
                if ((spin & 63) == 63) std::this_thread::yield();
            }
        }
    }
    void wait_mem(uint32 addr, uint32 value, uint32 mask, uint32 op) {
        for (uint32 spin = 0;; spin++) {
            uint32 v = ld32(addr) & mask;
            bool done;
            switch (op) {
            case 1: done = v < value; break;
            case 2: done = v <= value; break;
            case 3: done = v == value; break;
            case 4: done = v != value; break;
            case 5: done = v >= value; break;
            case 6: done = v > value; break;
            default: done = true; break;
            }
            if (done) return;
            pm4_pause();
            if ((spin & 63) == 63) std::this_thread::yield();
        }
    }

    void set_generic(uint32 base, const uint32_t* data, uint32 nWords, const uint32_t* end = nullptr) {
        if (!nWords) return;
        uint32 count = nWords - 1;
        uint64_t first64 = (uint64_t)base + data[0];
        if (first64 >= kNumRegs || count > kNumRegs - (uint32)first64) {
            static bool logged = false;
            if (!logged) { logged = true; LOG("[gx2] PM4 set-register packet out of range base %08X offset %08X count %u skipped", base, data[0], count); }
            return;
        }
        uint32 first = (uint32)first64;
        if (count) apply_regs_exec(first, data + 1, count);
        if (ctx_control0 == 0x80000077)
            for (uint32 k = 0; k < count; k++) if (shadow[first + k]) st32(shadow[first + k], data[1 + k]);
        if (base == LATTE_REG_BASE_CONTEXT && count && first <= mmSQ_VTX_SEMANTIC_CLEAR && first + count > mmSQ_VTX_SEMANTIC_CLEAR) {
            uint32 clear[32];
            for (uint32 i = 0; i < 32; i++) clear[i] = 0xFF;
            // the game sets them again in the next packet: written once, as both leave them, or every
            // vertex shader set again would count as a change
            const uint32_t* next = data + nWords;
            if (end - next >= 2 && next[0] >> 30 == 3 && (next[0] >> 8 & 0xFF) == 0x69 && base + next[1] == mmSQ_VTX_SEMANTIC_0) {
                const uint32 n = next[0] >> 16 & 0x3FFF;
                if (n <= 32 && end - next >= 2 + (ptrdiff_t)n) std::copy_n(next + 2, n, clear);
            }
            apply_regs_exec(mmSQ_VTX_SEMANTIC_0, clear, 32);
        }
    }
    void load_generic(uint32 base, const uint32_t* data, uint32 nWords) {
        if (nWords < 2 || (nWords & 1)) { static bool logged = false; if (!logged) { logged = true; LOG("[gx2] PM4 load-register packet with %u words skipped", nWords); } return; }
        uint32 addr = data[0];
        for (uint32 e = 0, entries = (nWords - 2) / 2; e < entries; e++) {
            uint32 regOff = data[2 + 2 * e], regCount = data[3 + 2 * e];
            uint64_t first64 = (uint64_t)base + regOff;
            if (regCount && (first64 >= kNumRegs || regCount > kNumRegs - (uint32)first64)) {
                static bool logged = false;
                if (!logged) { logged = true; LOG("[gx2] PM4 load-register packet out of range base %08X offset %08X count %u skipped", base, regOff, regCount); }
                addr += 4 * regCount; continue;
            }
            uint32_t small[64];
            std::vector<uint32_t> heap;
            uint32_t* buf = regCount <= 64 ? small : (heap.resize(regCount), heap.data());
            for (uint32 f = 0; f < regCount; f++) { shadow[base + regOff + f] = addr + 4 * f; buf[f] = ld32(addr + 4 * f); }
            if (regCount) apply_regs_exec(base + regOff, buf, regCount);
            addr += 4 * regCount;
        }
    }
    void decode(const uint32_t* words, uint32_t count, bool fromScratch = false, uint32_t scratchBase = 0) {
        const size_t stackBase = stack_.size();
        const size_t scratchStart = scratch_.size();
        stack_.push_back({words, count, 0, fromScratch ? scratchBase : (uint32_t)scratchStart, fromScratch});
        while (stack_.size() > stackBase) {
            Frame& fr = stack_.back();
            const uint32_t* fw = fr.fromScratch ? scratch_.data() + fr.scratchBase : fr.words;
            if (fr.i >= fr.count) {
                if (fr.fromScratch) scratch_.resize(fr.scratchBase);
                stack_.pop_back();
                continue;
            }
            uint32 w = fw[fr.i];
            uint32 type = w >> 30;
            if (type == 2) { fr.i++; continue; }
            if (type == 0) {
                uint32 reg = w & 0xFFFF;
                if (reg != 0x304A && reg != 0x304B) {
                    static bool logged = false;
                    if (!logged) { logged = true; LOG("[gx2] PM4 type-0 packet reg %04X skipped", reg); }
                }
                fr.i += 1 + (((w >> 16) & 0x3FFF) + 1);
                continue;
            }
            if (type != 3) { LOG("[gx2] PM4 invalid packet header %08X skipped", w); fr.i++; continue; }
            uint32 it = (w >> 8) & 0xFF;
            uint32 nWords = ((w >> 16) & 0x3FFF) + 1;
            if (fr.i + 1 + nWords > fr.count) {
                LOG("[gx2] PM4 packet %02X truncated at %u of %u words, display list ends", it, fr.i, fr.count);
                if (fr.fromScratch) scratch_.resize(fr.scratchBase);
                stack_.pop_back();
                continue;
            }
            const uint32_t* data = fw + fr.i + 1;
            switch (it) {
            case 0x69: case 0x74: set_generic(LATTE_REG_BASE_CONTEXT, data, nWords, fw + fr.count); break;
            case 0x6D: set_generic(LATTE_REG_BASE_RESOURCE, data, nWords); break;
            case 0x6A:
                if (nWords > 1 && data[0] < 0x1000 && nWords - 1 <= 0x1000 - data[0]) {
                    const uint32 first = LATTE_REG_BASE_ALU_CONST + data[0];
                    const uint32 cnt = nWords - 1;
                    apply_regs_exec(first, data + 1, cnt);
                    if (ctx_control0 == 0x80000077)
                        for (uint32 k = 0; k < cnt; k++) if (shadow[first + k]) st32(shadow[first + k], data[1 + k]);
                } else {
                    set_generic(LATTE_REG_BASE_ALU_CONST, data, nWords);
                }
                break;
            case 0x6E: set_generic(LATTE_REG_BASE_SAMPLER, data, nWords); break;
            case 0x68: set_generic(LATTE_REG_BASE_CONFIG, data, nWords); break;
            case 0x6F: set_generic(mmSQ_VTX_BASE_VTX_LOC, data, nWords); break;
            case 0x60: load_generic(LATTE_REG_BASE_CONFIG, data, nWords); break;
            case 0x61: load_generic(LATTE_REG_BASE_CONTEXT, data, nWords); break;
            case 0x62: load_generic(LATTE_REG_BASE_ALU_CONST, data, nWords); break;
            case 0x64: load_generic(LATTE_REG_BASE_LOOP_CONST, data, nWords); break;
            case 0x65: load_generic(LATTE_REG_BASE_RESOURCE, data, nWords); break;
            case 0x66: load_generic(LATTE_REG_BASE_SAMPLER, data, nWords); break;
            case 0x27:
                if (nWords >= 5) draw(reg(REGADDR::VGT_PRIMITIVE_TYPE), data[3], idx_type(), data[1], reg(mmSQ_VTX_BASE_VTX_LOC));
                break;
            case 0x2D:
                if (nWords >= 1 && ((reg(REGADDR::SQ_CONFIG) >> 24) & 0xFF) != 0xE4) draw(reg(REGADDR::VGT_PRIMITIVE_TYPE), data[0], 0, 0, reg(mmSQ_VTX_BASE_VTX_LOC));
                break;
            case 0x2E:
                if (nWords >= 2) {
                    uint32 cnt = data[0], idxWords = 0, type = idx_type();
                    if (type == 1 || type == 9) idxWords = cnt;
                    else if (type == 0 || type == 4) idxWords = (cnt + 1) / 2;
                    else { static bool logged = false; if (!logged) { logged = true; LOG("[gx2] PM4 draw-immediate with unsupported index type %u skipped", type); } }
                    if (idxWords && idxWords <= nWords - 2)
                        draw_immediate(reg(REGADDR::VGT_PRIMITIVE_TYPE), cnt, type, data + 2, idxWords, reg(mmSQ_VTX_BASE_VTX_LOC));
                }
                break;
            case 0x2A: if (nWords >= 1) apply_regs_exec(REGADDR::VGT_DMA_INDEX_TYPE, data, 1); break;
            case 0x2F: if (nWords >= 1) { uint32 n = data[0] ? data[0] : 1; apply_regs_exec(REGADDR::VGT_DMA_NUM_INSTANCES, &n, 1); } break;
            case 0x28: if (nWords >= 2) ctx_control0 = data[0]; break;
            case 0x32:
                if (nWords >= 3 && data[2]) {
                    uint32 sizeDwords = data[2];
                    if (sizeDwords > kPm4MaxWords) { static bool logged = false; if (!logged) { logged = true; LOG("[gx2] PM4 indirect buffer at %08X too large (%u words), truncated", data[0], sizeDwords); } sizeDwords = kPm4MaxWords; }
                    const uint32_t guestAddr = data[0];
                    const uint32_t base = (uint32_t)scratch_.size();
                    scratch_.resize((size_t)base + sizeDwords);
                    pm4_load_be32(scratch_.data() + base, mem::ptr(guestAddr), sizeDwords);
                    fr.i += 1 + nWords;
                    stack_.push_back({nullptr, sizeDwords, 0, base, true});
                    continue;
                }
                break;
            case 0x43: if (nWords >= 3 && (data[0] & (1u << 23)) && data[2] && data[1]) { memw::mark(data[2] << 8, data[1] << 8); gfx::invalidate(0x2, data[2] << 8, data[1] << 8); } break;
            case 0x3D:
                if (nWords == 4 && (data[0] & ~3u)) {
                    uint32 addr = data[0] & ~3u;
                    if (data[1] == 0x40000) st32(addr, data[2]);
                    else if (data[1] == 0) { st32(addr, data[2]); st32(addr + 4, data[3]); }
                    else if (data[1] == 0x20000) { st32(addr, __builtin_bswap32(data[2])); st32(addr + 4, __builtin_bswap32(data[3])); }
                }
                break;
            case 0x47:
                if (nWords >= 5 && data[0] == 0x504 && (data[2] & 0x40000000)) { st32(data[1], data[4]); st32(data[1] + 4, data[3]); }
                break;
            case 0x39: if (nWords >= 2) semaphore(data[0], (data[1] >> 29) & 7); break;
            case 0x3C: if (nWords >= 5 && (data[0] & 0x10)) wait_mem(data[1] & ~3u, data[3], data[4], data[0] & 7); break;
            case 0x34:
                if (nWords >= 4) {
                    uint32 mode = (data[0] >> 1) & 3, idx = (data[0] >> 8) & 3;
                    uint32 reg = mmVGT_STRMOUT_BUFFER_OFFSET_0 + 4 * idx;
                    if (mode == 0) { uint32 zero = 0; apply_regs_exec(reg, &zero, 1); }
                    else if (mode == 3) st32(data[1], this->reg(reg));
                }
                break;
            default: {
                static bool logged[256];
                if (!logged[it]) { logged[it] = true; LOG("[gx2] PM4 packet %02X skipped", it); }
                break;
            }
            }
            fr.i += 1 + nWords;
        }
    }
    struct Pm4Op {
        uint8_t kind = 0;
        uint32_t regOrAddr = 0;
        uint32_t offOrCnt = 0;
        uint32_t cnt = 0;
    };
    struct Pm4CachedList {
        uint32_t addr = 0, count = 0;
        uint32_t firstRaw = 0, midRaw = 0, lastRaw = 0;
        uint64_t gen = 0;
        bool valid = false, compilable = false;
        std::vector<uint32_t> words;
        std::vector<Pm4Op> ops;
    };
    static constexpr uint32_t kPm4CacheSlots = 2048;
    std::vector<Pm4CachedList> list_cache_;

    void clear_list_cache() {
        for (auto& e : list_cache_) e.valid = false;
    }
    bool try_compile_list(Pm4CachedList& e) {
        e.ops.clear();
        const uint32_t* fw = e.words.data();
        const uint32_t count = e.count;
        uint32_t i = 0;
        while (i < count) {
            const uint32_t w = fw[i];
            const uint32_t type = w >> 30;
            if (type == 2) { i++; continue; }
            if (type != 3) return false;
            const uint32_t it = (w >> 8) & 0xFF;
            const uint32_t nWords = ((w >> 16) & 0x3FFF) + 1;
            if (i + 1 + nWords > count) return false;
            const uint32_t dataOff = i + 1;
            const uint32_t* data = fw + dataOff;
            auto add_set = [&](uint32_t base) -> bool {
                if (!nWords) return true;
                const uint32_t c = nWords - 1;
                const uint64_t first64 = (uint64_t)base + data[0];
                if (first64 >= kNumRegs || c > kNumRegs - (uint32_t)first64) return false;
                const uint32_t first = (uint32_t)first64;
                if (base == LATTE_REG_BASE_CONTEXT && c && first <= mmSQ_VTX_SEMANTIC_CLEAR && first + c > mmSQ_VTX_SEMANTIC_CLEAR) return false;
                if (c) e.ops.push_back({0, first, dataOff + 1, c});
                return true;
            };
            switch (it) {
            case 0x69: case 0x74: if (!add_set(LATTE_REG_BASE_CONTEXT)) return false; break;
            case 0x6D: if (!add_set(LATTE_REG_BASE_RESOURCE)) return false; break;
            case 0x6A: if (!add_set(LATTE_REG_BASE_ALU_CONST)) return false; break;
            case 0x6E: if (!add_set(LATTE_REG_BASE_SAMPLER)) return false; break;
            case 0x68: if (!add_set(LATTE_REG_BASE_CONFIG)) return false; break;
            case 0x6F: if (!add_set(mmSQ_VTX_BASE_VTX_LOC)) return false; break;
            case 0x2A: if (nWords >= 1) e.ops.push_back({0, REGADDR::VGT_DMA_INDEX_TYPE, dataOff, 1}); break;
            case 0x2F: if (nWords >= 1) e.ops.push_back({3, REGADDR::VGT_DMA_NUM_INSTANCES, data[0] ? data[0] : 1u, 1}); break;
            case 0x27: if (nWords >= 5) e.ops.push_back({1, data[1], data[3], 0}); break;
            case 0x2D: if (nWords >= 1) e.ops.push_back({2, 0, data[0], 0}); break;
            default: return false;
            }
            i += 1 + nWords;
        }
        return true;
    }
    void run_compiled_list(const Pm4CachedList& e) {
        const uint32_t* w = e.words.data();
        for (const Pm4Op& op : e.ops) {
            if (op.kind == 0) {
                apply_regs_exec(op.regOrAddr, w + op.offOrCnt, op.cnt);
            } else if (op.kind == 1) {
                draw(reg(REGADDR::VGT_PRIMITIVE_TYPE), op.offOrCnt, idx_type(), op.regOrAddr, reg(mmSQ_VTX_BASE_VTX_LOC));
            } else if (op.kind == 2) {
                if (((reg(REGADDR::SQ_CONFIG) >> 24) & 0xFF) != 0xE4)
                    draw(reg(REGADDR::VGT_PRIMITIVE_TYPE), op.offOrCnt, 0, 0, reg(mmSQ_VTX_BASE_VTX_LOC));
            } else {
                uint32_t n = op.offOrCnt;
                apply_regs_exec(op.regOrAddr, &n, 1);
            }
        }
    }
    void decode_guest(uint32_t addr, uint32_t count) {
        if (!count || (uint64_t)addr + (uint64_t)count * 4ull > 0x100000000ull) return;
        if (track_writes_enabled() && ctx_control0 != 0x80000077 && count <= 4096) {
            if (list_cache_.empty()) list_cache_.resize(kPm4CacheSlots);
            const uint32_t slot = ((addr >> 2) ^ (count * 2654435761u)) & (kPm4CacheSlots - 1);
            Pm4CachedList& e = list_cache_[slot];
            const uint8_t* raw = mem::ptr(addr);
            uint32_t firstRaw, midRaw, lastRaw;
            memcpy(&firstRaw, raw, 4);
            memcpy(&midRaw, raw + (count >> 1) * 4, 4);
            memcpy(&lastRaw, raw + (count - 1) * 4, 4);
            if (e.valid && e.addr == addr && e.count == count &&
                e.firstRaw == firstRaw && e.midRaw == midRaw && e.lastRaw == lastRaw &&
                memw::unchanged_since(addr, count * 4, e.gen)) {
                if (e.compilable) run_compiled_list(e);
                else decode(e.words.data(), count);
                return;
            }
            const uint64_t gen = memw::now();
            e.words.resize(count);
            pm4_load_be32(e.words.data(), raw, count);
            e.addr = addr;
            e.count = count;
            e.firstRaw = firstRaw;
            e.midRaw = midRaw;
            e.lastRaw = lastRaw;
            e.gen = gen;
            e.compilable = try_compile_list(e);
            e.valid = true;
            if (e.compilable) run_compiled_list(e);
            else decode(e.words.data(), count);
            return;
        }
        const size_t base = scratch_.size();
        scratch_.resize(base + count);
        pm4_load_be32(scratch_.data() + base, mem::ptr(addr), count);
        decode(nullptr, count, true, (uint32_t)base);
    }
};
static Pm4Decoder& pm4_decoder() { static Pm4Decoder dec; return dec; }
static std::mutex g_pm4_copy_mutex;
static std::unordered_map<uint32, std::vector<uint32>> g_pm4_copies;
static uint32 g_pm4_copy_next = 1;

void pm4_execute_payload(const uint32_t* p, uint32_t n) {
    if (!n) return;
    if (n > 2 && p[2] == 3) { pm4_decoder().decode(p + 3, n - 3); return; }
    if (n > 2 && p[2] == 1) {
        uint32 count = p[1] / 4;
        if (count > kPm4MaxWords) { LOG("[gx2] PM4 display list too large (%u words), truncated", count); count = kPm4MaxWords; }
        pm4_decoder().decode_guest(p[0], count);
        return;
    }
    std::vector<uint32_t> words;
    {
        std::lock_guard<std::mutex> lk(g_pm4_copy_mutex);
        auto it = g_pm4_copies.find(p[0]);
        if (it == g_pm4_copies.end()) { static bool logged = false; if (!logged) { logged = true; LOG("[gx2] PM4 copied display list %u no longer available", p[0]); } return; }
        words = std::move(it->second);
        g_pm4_copies.erase(it);
    }
    pm4_decoder().decode(words.data(), (uint32_t)words.size());
}
void pm4_ss_save_copies(std::vector<uint32_t>& out) {
    std::lock_guard<std::mutex> lk(g_pm4_copy_mutex);
    out.push_back(g_pm4_copy_next);
    out.push_back((uint32)g_pm4_copies.size());
    for (auto& [id, words] : g_pm4_copies) {
        out.push_back(id);
        out.push_back((uint32)words.size());
        out.insert(out.end(), words.begin(), words.end());
    }
    Pm4Decoder& dec = pm4_decoder();
    out.push_back(dec.ctx_control0);
    out.insert(out.end(), dec.shadow.begin(), dec.shadow.end());
}
void pm4_ss_load_copies(const uint32_t* p, uint32_t n) {
    std::lock_guard<std::mutex> lk(g_pm4_copy_mutex);
    g_pm4_copies.clear();
    g_pm4_copy_next = 1;
    Pm4Decoder& dec = pm4_decoder();
    dec.ctx_control0 = 0;
    dec.shadow.assign(kNumRegs, 0);
    dec.clear_list_cache();
    if (!p || n < 2) return;
    uint32 next = p[0], entries = p[1], max_id = 0;
    size_t i = 2;
    std::unordered_map<uint32, std::vector<uint32>> copies;
    for (uint32 e = 0; e < entries; e++) {
        if (i + 2 > n) return;
        uint32 id = p[i], nw = p[i + 1];
        i += 2;
        if (nw > n - i) return;
        copies.emplace(id, std::vector<uint32>(p + i, p + i + nw));
        if (id > max_id) max_id = id;
        i += nw;
    }
    if (n - i != 0 && n - i != 1 + kNumRegs) return;
    g_pm4_copies = std::move(copies);
    if (n - i == 1 + kNumRegs) { dec.ctx_control0 = p[i]; dec.shadow.assign(p + i + 1, p + i + 1 + kNumRegs); }
    g_pm4_copy_next = next > max_id ? next : max_id + 1;
    if (!g_pm4_copy_next) g_pm4_copy_next = 1;
}
struct HostDlSlot {
    std::atomic<uint32_t> seq{0};
    std::atomic<uint32_t> addr{0};
    std::atomic<uint32_t> size{0};
    std::atomic<uint32_t> firstWord{0};
    std::atomic<uint32_t> lastWord{0};
    std::atomic<uint64_t> gen{0};
};
constexpr uint32_t kHostDlSlots = 2048;
static HostDlSlot g_host_dl_cache[kHostDlSlots];

static inline uint32_t host_dl_idx(uint32_t addr) {
    return ((addr >> 2) * 0x9E3779B1u) >> 21;
}

static inline uint32_t host_dl_lock(HostDlSlot& slot) {
    uint32_t s = slot.seq.load(std::memory_order_relaxed) & ~1u;
    while (!slot.seq.compare_exchange_weak(s, s + 1u, std::memory_order_acquire, std::memory_order_relaxed))
        s &= ~1u;
    std::atomic_thread_fence(std::memory_order_release);  // a reader that sees a new value also sees the odd count
    return s;
}

void note_host_dl(uint32_t addr, uint32_t size) {
    if (!addr || size < 4 || (size & 3) || (uint64_t)addr + size > 0x100000000ull) return;
    uint32_t firstW = 0, lastW = 0;
    memcpy(&firstW, mem::ptr(addr), 4);
    memcpy(&lastW, mem::ptr(addr + size - 4), 4);
    HostDlSlot& slot = g_host_dl_cache[host_dl_idx(addr)];
    const uint32_t s = host_dl_lock(slot);
    slot.addr.store(addr, std::memory_order_relaxed);
    slot.size.store(size, std::memory_order_relaxed);
    slot.firstWord.store(firstW, std::memory_order_relaxed);
    slot.lastWord.store(lastW, std::memory_order_relaxed);
    slot.gen.store(memw::now(), std::memory_order_relaxed);
    slot.seq.store(s + 2u, std::memory_order_release);
}

void forget_host_dl(uint32_t addr) {
    if (!addr) return;
    HostDlSlot& slot = g_host_dl_cache[host_dl_idx(addr)];
    const uint32_t s = host_dl_lock(slot);
    if (slot.addr.load(std::memory_order_relaxed) == addr) slot.addr.store(0, std::memory_order_relaxed);
    slot.seq.store(s + 2u, std::memory_order_release);
}

void clear_host_dl_cache() {
    for (uint32_t i = 0; i < kHostDlSlots; i++) {
        HostDlSlot& slot = g_host_dl_cache[i];
        const uint32_t s = host_dl_lock(slot);
        slot.addr.store(0, std::memory_order_relaxed);
        slot.seq.store(s + 2u, std::memory_order_release);
    }
}

static bool looks_like_host_dl(uint32 addr, uint32 size) {
    uint32 count = size / 4;
    if (!count) return true;
    if (!addr || (uint64_t)addr + size > 0x100000000ull) return false;
    uint32 w0;
    memcpy(&w0, mem::ptr(addr), 4);
    uint32 op0 = w0 & 0xFF, n0 = w0 >> 8;
    if (op0 >= OP_COUNT || (w0 >> 30) >= 2 || 1 + n0 > count) return false;
    uint32 wLast;
    memcpy(&wLast, mem::ptr(addr + size - 4), 4);
    if (track_writes_enabled()) {
        const HostDlSlot& slot = g_host_dl_cache[host_dl_idx(addr)];
        const uint32_t s0 = slot.seq.load(std::memory_order_acquire);
        if (!(s0 & 1u)) {
            const uint32_t ca = slot.addr.load(std::memory_order_relaxed);
            const uint32_t cs = slot.size.load(std::memory_order_relaxed);
            const uint32_t cf = slot.firstWord.load(std::memory_order_relaxed);
            const uint32_t cl = slot.lastWord.load(std::memory_order_relaxed);
            const uint64_t cg = slot.gen.load(std::memory_order_relaxed);
            std::atomic_thread_fence(std::memory_order_acquire);
            const uint32_t s1 = slot.seq.load(std::memory_order_relaxed);
            if (s0 == s1 && ca == addr && cs == size && cf == w0 && cl == wLast &&
                memw::unchanged_since(addr, size, cg))
                return true;
        }
    }
    uint32 i = 1 + n0;
    while (i < count) {
        uint32 w;
        memcpy(&w, mem::ptr(addr + 4 * i), 4);
        uint32 op = w & 0xFF, n = w >> 8;
        if (op >= OP_COUNT || (w >> 30) >= 2 || i + 1 + n > count) return false;
        i += 1 + n;
    }
    if (i == count) {
        note_host_dl(addr, size);
        return true;
    }
    return false;
}
}
HLE(gx2, GX2GetDisplayListWriteStatus) { ret(c, gx2::display_list_recording() ? 1 : 0); }

HLE(gx2, GX2CopyDisplayList) {
    uint32 addr = arg(c, 0), size = arg(c, 1) & ~3u;
    if (!addr || !size) return;
    uint32 count = size / 4;
    if (count > gx2::kPm4MaxWords) { LOG("[gx2] GX2CopyDisplayList of %u words truncated", count); count = gx2::kPm4MaxWords; size = count * 4; }
    if ((uint64_t)addr + size > 0x100000000ull) return;
    if (!gx2::looks_like_host_dl(addr, size)) {
        bool inline_copy = gx2::display_list_recording();
        uint32 at = inline_copy ? 3 : 0;
        std::vector<uint32_t> words(at + count);
        gx2::pm4_load_be32(words.data() + at, mem::ptr(addr), count);
        if (inline_copy) {
            words[2] = 3;
            gx2::emit(gx2::OP_CALL_PM4, words.data(), (uint32)words.size());
            return;
        }
        uint32 id;
        {
            std::lock_guard<std::mutex> lk(gx2::g_pm4_copy_mutex);
            id = gx2::g_pm4_copy_next++;
            if (!gx2::g_pm4_copy_next) {
                gx2::g_pm4_copies.clear();
                gx2::g_pm4_copy_next = 1;
                id = gx2::g_pm4_copy_next++;
            }
            gx2::g_pm4_copies.emplace(id, std::move(words));
        }
        gx2::emit(gx2::OP_CALL_PM4, {id, 0, 0});
        return;
    }
    std::vector<uint32_t> words(count);
    for (uint32 k = 0; k < count; k++) memcpy(&words[k], mem::ptr(addr + 4 * k), 4);
    uint32 i = 0;
    while (i < count) {
        uint32 hdr = words[i];
        uint32 op = hdr & 0xFF, cnt = hdr >> 8;
        if (op >= gx2::OP_COUNT || i + 1 + cnt > count) { LOG("[gx2] GX2CopyDisplayList: corrupt command %08X at %08X", hdr, addr + 4 * i); break; }
        gx2::emit((gx2::Op)op, words.data() + i + 1, cnt);
        i += 1 + cnt;
    }
}
static const release::Code kPictureHandedOver{0x02384BC0};
static void call_display_list(Cpu* c, bool direct) {
    uint32 addr = arg(c, 0), size = arg(c, 1) & ~3u;
    if (!addr || !size) return;
    const bool handedOver = direct && c->lr == kPictureHandedOver;
    if (handedOver)
        if (const auto words = shadow_blocks::at_hand_over(); !words.empty()) gx2::emit_now(gx2::OP_SHADOW_BLOCKS, words.data(), (uint32)words.size());
    bool host = gx2::looks_like_host_dl(addr, size);
    uint32 pl[3] = {addr, size, 1};
    if (direct) gx2::emit_now(host ? gx2::OP_CALL : gx2::OP_CALL_PM4, pl, host ? 2 : 3);
    else if (host) gx2::emit(gx2::OP_CALL, {addr, size});
    else gx2::emit(gx2::OP_CALL_PM4, {addr, size, 1});
    if (handedOver) gx2::emit_now(gx2::OP_SHADOW_BLOCKS, nullptr, 0);
}
HLE(gx2, GX2CallDisplayList) { call_display_list(c, false); }
HLE(gx2, GX2DirectCallDisplayList) { call_display_list(c, true); }

HLE(gx2, GX2PatchDisplayList) {
    uint32 data = arg(c, 0), type = arg(c, 1), off = arg(c, 2), obj = arg(c, 3);
    if (!data || !obj) { LOG("[gx2] GX2PatchDisplayList bad arguments display=%08X obj=%08X", data, obj); return; }
    uint32 prog = 0, size = 0;
    switch (type) {
    case 1: prog = ld32(obj + 0x0C); break;
    case 2: prog = gx2::vertex_shader_program(obj, &size); break;
    case 3: prog = ld32(obj + 0x58); if (!prog) prog = ld32(obj + 0xB0 + 0xC); break;
    case 4: prog = ld32(obj + 0x50); if (!prog) prog = ld32(obj + 0xA0 + 0xC); break;
    case 5: prog = gx2::pixel_shader_program(obj, &size); break;
    default: LOG("[gx2] GX2PatchDisplayList unsupported patch type %u", type); return;
    }
    const uint32_t patchAddr = data + (off & ~3u) + 8;
    if ((uint64_t)data + (off & ~3u) + 12 > 0x100000000ull) return;
    st32(patchAddr, prog >> 8);
    memw::mark(patchAddr, 4);
}
