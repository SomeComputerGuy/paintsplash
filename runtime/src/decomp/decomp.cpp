#include "decomp/decomp.h"
#include "decomp/call_lr.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "../runtime.h"
#include "recomp_table.h"

extern "C" {
extern const uint32_t g_recomp_decomp_kept[];
extern const unsigned g_recomp_decomp_kept_count;
extern const uint32_t g_recomp_decomp_import_calls[][2];
extern const unsigned g_recomp_decomp_import_call_count;
uint8_t gmem_ld8(uint32_t ea) { return ld8(ea); }
uint16_t gmem_ld16(uint32_t ea) { return ld16(ea); }
uint32_t gmem_ld32(uint32_t ea) { return ld32(ea); }
uint64_t gmem_ld64(uint32_t ea) { return ld64(ea); }
void gmem_st8(uint32_t ea, uint8_t v) { st8(ea, v); }
void gmem_st16(uint32_t ea, uint16_t v) { st16(ea, v); }
void gmem_st32(uint32_t ea, uint32_t v) { st32(ea, v); }
void gmem_st64(uint32_t ea, uint64_t v) { st64(ea, v); }
void gmem_stf32(uint32_t ea, uint32_t v) { st32(ea, v); }
void gmem_stf64(uint32_t ea, uint64_t v) { st64(ea, v); }
void gmem_stack_fresh(uint32_t ea, uint32_t n, uint32_t) { memset(ppc_ptr(ea), 0, n); }
void gmem_stack_args(int) {}
void gmem_call_top(uint32_t) {}
void gmem_call(Cpu* c, uint32_t target, int kind, int, int) {
    if (kind == 1) c->ctr = target;
    const uint32_t f = c->decomp_running;
    if (f) c->lr = decomp::call_lr(f - 1, target, kind, c->lr);
    c->pc = target;
    ppc_dispatch(c);
}
static inline void cached_lr(Cpu* c, uint32_t f, uint32_t target, uint64_t* cache) {
    const uint64_t e = __atomic_load_n(cache, __ATOMIC_RELAXED);
    uint32_t ret;
    if (uint32_t(e >> 32) == f) {
        ret = uint32_t(e);
    } else {
        ret = decomp::call_lr(f - 1, target, 0, 1u);
        __atomic_store_n(cache, uint64_t(f) << 32 | ret, __ATOMIC_RELAXED);
    }
    if (ret != 1u) c->lr = ret;
}
uint32_t decomp_native_lr(Cpu* c, uint32_t target, uint64_t* cache) {
    c->pc = target;
    const uint32_t f = c->decomp_running;
    if (f) cached_lr(c, f, target, cache);
    return c->lr;
}
void decomp_lcall(Cpu* c, uint32_t slot, uint32_t addr, uint64_t* cache) {
    const uint32_t f = c->decomp_running;
    if (f) cached_lr(c, f, addr, cache);
    c->pc = addr;
    if (f && f <= decomp::kNumSlots && decomp::g_slots[f - 1].frame_exact) {
        ppc_dispatch(c);
        return;
    }
    if (slot >= decomp::kNumSlots || !decomp::g_slots[slot].on) {
        ppc_dispatch(c);
        return;
    }
    c->decomp_running = uint16_t(slot + 1);
    decomp::g_slots[slot].cand(c);
    c->decomp_running = uint16_t(f);
}
void decomp_register(const char* unit, uint32_t addr, const char* name, void (*fn)(Cpu*)) {
    using decomp::g_slots;
    decomp::Slot* end = g_slots + decomp::kNumSlots;
    decomp::Slot* s = std::lower_bound(g_slots, end, addr, [](const decomp::Slot& a, uint32_t v) { return a.addr < v; });
    if (s == end || s->addr != addr) return;
    if (strcmp(decomp::kUnits[s->unit], unit) != 0) return;
    (void)name;
    s->cand = fn;
}
}

extern "C" __attribute__((visibility("default"))) uint8_t* g_decomp_native_ok = nullptr;
extern "C" __attribute__((visibility("default"))) GabiNativeEntry* g_decomp_native_entry = nullptr;
extern "C" __attribute__((visibility("default"))) uint8_t g_decomp_exact = 0;

namespace decomp {
void frames_init();
LrSites* g_lr_sites = nullptr;
namespace {
std::vector<std::string> split_list(const char* e) {
    std::vector<std::string> v;
    if (!e || !*e) return v;
    std::string s = e;
    if (s[0] == '@') {
        std::ifstream f(s.substr(1));
        std::string line;
        while (std::getline(f, line)) {
            line = line.substr(0, line.find('#'));
            std::istringstream ls(line);
            std::string w;
            if (ls >> w) v.push_back(w);
        }
        return v;
    }
    std::istringstream ss(s);
    std::string w;
    while (std::getline(ss, w, ','))
        if (!w.empty()) v.push_back(w);
    return v;
}
int unit_index(const std::string& n) {
    for (unsigned i = 0; i < kNumUnits; i++)
        if (n == kUnits[i]) return (int)i;
    for (unsigned i = 0; i < kNumAliases; i++)
        if (n == kAliases[i].name) return kAliases[i].unit;
    return -1;
}
std::vector<uint32_t> g_lr_keys, g_lr_rets;
std::vector<LrSites> g_lr_table;
void lr_init() {
    const uint32_t (*imp)[2] = g_recomp_decomp_import_calls;
    unsigned nimp = g_recomp_decomp_import_call_count;
    const RecompEntry* b = g_recomp_funcs;
    const RecompEntry* e = g_recomp_funcs + g_recomp_func_count;
    std::vector<std::pair<uint32_t, uint32_t>> first(kNumSlots);
    std::vector<uint32_t> words;
    for (unsigned i = 0; i < kNumSlots; i++) {
        const uint32_t caller = g_slots[i].addr;
        first[i] = {(uint32_t)g_lr_keys.size(), 0};
        const RecompEntry* f = std::lower_bound(b, e, caller, [](const RecompEntry& r, uint32_t a) { return r.addr < a; });
        if (f == e || f->addr != caller || f + 1 == e) continue;
        const uint32_t n = (f[1].addr - caller) / 4;
        words.resize(n);
        for (uint32_t k = 0; k < n; k++) words[k] = ld32(caller + 4 * k);
        for (auto& [key, ret] : call_lr_sites(words.data(), caller, n, imp, nimp)) {
            g_lr_keys.push_back(key);
            g_lr_rets.push_back(ret);
        }
        first[i].second = (uint32_t)g_lr_keys.size() - first[i].first;
    }
    g_lr_table.resize(kNumSlots);
    for (unsigned i = 0; i < kNumSlots; i++)
        g_lr_table[i] = LrSites{g_lr_keys.data() + first[i].first, g_lr_rets.data() + first[i].first, first[i].second};
    g_lr_sites = g_lr_table.data();
}
}

void init() {
    if (kNumSlots >= 0xFFFF) {
        fprintf(stderr, "[decomp] %u slots do not fit Cpu::decomp_running\n", kNumSlots);
        abort();
    }
    std::vector<char> unit_on(kNumUnits, 1);
    if (const char* e = getenv("PAINTSPLASH_DECOMP")) {
        std::fill(unit_on.begin(), unit_on.end(), 0);
        for (const std::string& u : split_list(e)) {
            if (u == "all") std::fill(unit_on.begin(), unit_on.end(), 1);
            else if (u == "none") std::fill(unit_on.begin(), unit_on.end(), 0);
            else if (int i = unit_index(u); i >= 0) unit_on[i] = 1;
            else LOG("[decomp] PAINTSPLASH_DECOMP: unknown unit %s", u.c_str());
        }
    }
    std::set<uint32_t> only, excl;
    std::vector<char> unit_excl(kNumUnits, 0);
    auto only_list = split_list(getenv("PAINTSPLASH_DECOMP_FUNCS"));
    for (auto& w : only_list) only.insert((uint32_t)strtoul(w.c_str(), nullptr, 16));
    for (auto& w : split_list(getenv("PAINTSPLASH_DECOMP_EXCLUDE"))) {
        if (int i = unit_index(w); i >= 0) unit_excl[i] = 1;
        else excl.insert((uint32_t)strtoul(w.c_str(), nullptr, 16));
    }
    std::set<uint32_t> kept(g_recomp_decomp_kept, g_recomp_decomp_kept + g_recomp_decomp_kept_count);
    {
        std::vector<uint32_t> fx(kFrameExact, kFrameExact + kNumFrameExact);
        for (auto& w : split_list(getenv("PAINTSPLASH_DECOMP_FRAME_EXACT"))) fx.push_back((uint32_t)strtoul(w.c_str(), nullptr, 16));
        for (uint32_t a : fx) {
            Slot* s = std::lower_bound(g_slots, g_slots + kNumSlots, a, [](const Slot& x, uint32_t v) { return x.addr < v; });
            if (s != g_slots + kNumSlots && s->addr == a) s->frame_exact = 1;
        }
    }
    unsigned on = 0, missing = 0, units = 0;
    std::vector<char> unit_used(kNumUnits, 0);
    for (unsigned i = 0; i < kNumSlots; i++) {
        Slot& s = g_slots[i];
        bool want = unit_on[s.unit] && !unit_excl[s.unit] && !excl.count(s.addr) && (only_list.empty() || only.count(s.addr)) &&
                    !kept.count(s.addr);
        if (want && !s.cand) { missing++; LOG("[decomp] %08X %s: no decompiled function registered", s.addr, s.name); }
        s.on = want && s.cand;
        on += s.on;
        if (s.on && !unit_used[s.unit]) { unit_used[s.unit] = 1; units++; }
    }
    if (kNumSlots) {
        uint8_t* ok = new uint8_t[kNumSlots]();
        g_decomp_native_ok = ok;
        const char* lean = getenv("PAINTSPLASH_DECOMP_LEAN");
        if (!(lean && !strcmp(lean, "0")))
            for (unsigned i = 0; i < kNumSlots; i++)
                if (g_slots[i].on && !g_slots[i].frame_exact) ok[i] |= 2;
    }
    frames_init();
    lr_init();
    LOG("[decomp] decomp build: %u of %u decompiled functions run (%u game units); %u kept recompiled by the "
        "recompiler%s", on, kNumSlots, units, (unsigned)kept.size(),
        missing ? "; some decompiled functions missing" : "");
}
}
