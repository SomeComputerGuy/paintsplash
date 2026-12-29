/* This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not distributed with this file, You can obtain one at https://mozilla.org/MPL-2.0/. */
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <vector>
#include "../runtime.h"
#include "../savestate.h"
uint32_t mem_default_alloc(uint32_t size, int32_t align);
void mem_default_free(uint32_t p);
namespace {
uint32_t g_axfx_alloc_hook = 0, g_axfx_free_hook = 0;
bool g_axfx_hooks_set = false;
std::recursive_mutex g_axfx_mutex;
struct ShadowLine {
    bool is_float = false;
    std::vector<float> f32;
    std::vector<int32_t> s32;
};
std::unordered_map<uint32_t, ShadowLine> g_shadows;
float* shadow_f32(uint32_t addr, uint32_t count) {
    if (!addr || !count) return nullptr;
    auto it = g_shadows.find(addr);
    if (it != g_shadows.end() && it->second.is_float) {
        if (it->second.f32.size() < count) {
            size_t old = it->second.f32.size();
            it->second.f32.resize(count);
            for (size_t i = old; i < count; i++) it->second.f32[i] = (float)ldf32(addr + (uint32_t)(i * 4));
        }
        return it->second.f32.data();
    }
    ShadowLine& sl = g_shadows[addr];
    sl.is_float = true;
    sl.s32.clear();
    sl.f32.resize(count);
    for (uint32_t i = 0; i < count; i++) sl.f32[i] = (float)ldf32(addr + i * 4);
    return sl.f32.data();
}
int32_t* shadow_s32(uint32_t addr, uint32_t count) {
    if (!addr || !count) return nullptr;
    auto it = g_shadows.find(addr);
    if (it != g_shadows.end() && !it->second.is_float && !it->second.s32.empty()) {
        if (it->second.s32.size() < count) {
            size_t old = it->second.s32.size();
            it->second.s32.resize(count);
            for (size_t i = old; i < count; i++) it->second.s32[i] = (int32_t)ld32(addr + (uint32_t)(i * 4));
        }
        return it->second.s32.data();
    }
    ShadowLine& sl = g_shadows[addr];
    sl.is_float = false;
    sl.f32.clear();
    sl.s32.resize(count);
    for (uint32_t i = 0; i < count; i++) sl.s32[i] = (int32_t)ld32(addr + i * 4);
    return sl.s32.data();
}
void zero_line(uint32_t addr, uint32_t count) {
    if (!addr || !count) return;
    memset(mem::ptr(addr), 0, (size_t)count * 4);
    g_shadows.erase(addr);
}
void flush_shadows_to_guest() {
    for (const auto& [addr, sl] : g_shadows) {
        if (sl.is_float)
            for (size_t i = 0; i < sl.f32.size(); i++) stf32(addr + (uint32_t)(i * 4), sl.f32[i]);
        else
            for (size_t i = 0; i < sl.s32.size(); i++) st32(addr + (uint32_t)(i * 4), (uint32_t)sl.s32[i]);
    }
}
float ap_stage_p(float* line, uint32_t pos, float sum, float coef) {
    if (!line) return -sum * coef;
    float ao = line[pos], v = sum + ao * coef;
    line[pos] = v;
    return ao - v * coef;
}
int32_t s32rd(uint32_t ea) { return (int32_t)ld32(ea); }
bool in_range(float v, float lo, float hi) { return !(v < lo || v > hi); }
int32_t sat_s32(float v) { if (!std::isfinite(v)) return INT32_MIN; if (v >= 2147483648.0f) return INT32_MAX; if (v <= -2147483648.0f) return INT32_MIN; return (int32_t)v; }
struct AxfxUnlocked {
    AxfxUnlocked() { g_axfx_mutex.unlock(); }
    ~AxfxUnlocked() { g_axfx_mutex.lock(); }
};
uint32_t axfx_alloc(Cpu* c, uint32_t size) {
    const uint32_t hook = g_axfx_alloc_hook;
    AxfxUnlocked unlocked;
    return hook ? guest_call(c, hook, {size}) : mem_default_alloc(size, 0x40);
}
void axfx_free(Cpu* c, uint32_t p) {
    if (!p) return;
    const uint32_t hook = g_axfx_free_hook;
    AxfxUnlocked unlocked;
    if (hook) { guest_call(c, hook, {p}); return; }
    if (p < mem::kRuntimeStart) mem_default_free(p);
}
void axfx_default_alloc_fn(Cpu* c) { ret(c, mem_default_alloc(arg(c, 0), 0x40)); }
void axfx_default_free_fn(Cpu* c) { uint32_t p = arg(c, 0); if (p && p < mem::kRuntimeStart) mem_default_free(p); }
const dispatch::HostName kAxfxAlloc("AXFXDefaultAlloc", axfx_default_alloc_fn), kAxfxFree("AXFXDefaultFree", axfx_default_free_fn);
void ensure_default_hooks() {
    if (g_axfx_hooks_set) return;
    if (!g_axfx_alloc_hook) g_axfx_alloc_hook = dispatch::register_host(axfx_default_alloc_fn, kAxfxAlloc.name);
    if (!g_axfx_free_hook) g_axfx_free_hook = dispatch::register_host(axfx_default_free_fn, kAxfxFree.name);
    g_axfx_hooks_set = true;
}
void bus_ptrs(uint32_t ea, uint32_t out[3]) {
    out[0] = out[1] = out[2] = 0;
    if (!ea) return;
    out[0] = ld32(ea); out[1] = ld32(ea + 4); out[2] = ld32(ea + 8);
}
int32_t bus_sample(const uint32_t ptrs[3], int ch, uint32_t i) { return ptrs[ch] ? s32rd(ptrs[ch] + 4 * i) : 0; }
void bus_store(const uint32_t ptrs[3], int ch, uint32_t i, int32_t v) { if (ptrs[ch]) st32(ptrs[ch] + 4 * i, (uint32_t)v); }
float in_samp(const uint32_t bus[3], const uint32_t bin[3], int ch, uint32_t i) { return (float)(int32_t)((uint32_t)bus_sample(bus, ch, i) + (uint32_t)bus_sample(bin, ch, i)); }
void out_pair(const uint32_t bus[3], const uint32_t bout[3], int ch, uint32_t i, float v, float og, float sg) { bus_store(bus, ch, i, sat_s32(v * og)); bus_store(bout, ch, i, sat_s32(v * sg)); }
bool cb_begin(Cpu* c, uint32_t fx, uint32_t ao, uint32_t bio, uint32_t boo, uint32_t bus[3], uint32_t bin[3], uint32_t bout[3]) {
    if (!fx) return false;
    uint32_t a = ld32(fx + ao);
    if (a) { st32(fx + ao, a & ~2u); return false; }
    bus_ptrs(arg(c, 0), bus); bus_ptrs(ld32(fx + bio), bin); bus_ptrs(ld32(fx + boo), bout); return true; }
uint32_t adv(uint32_t p, uint32_t len) { return p + 1 >= len ? 0 : p + 1; }
uint32_t clamp_len(float want, uint32_t mx) { return want <= 0.0f ? 0 : want >= (float)mx ? mx : (uint32_t)want; }
float rev_lpf(float v) { float c = 1.0f - v; return c > 0.95f ? 0.95f : c; }
bool alloc_slot(Cpu* c, uint32_t fx, uint32_t slot, uint32_t size) {
    uint32_t p = axfx_alloc(c, size);
    st32(fx + slot, p);
    if (p) g_shadows.erase(p);
    return p != 0;
}
void free_slot(Cpu* c, uint32_t fx, uint32_t slot) {
    uint32_t p = ld32(fx + slot);
    if (p) g_shadows.erase(p);
    axfx_free(c, p);
    st32(fx + slot, 0);
}
void zero_slot(uint32_t fx, uint32_t slot, uint32_t n) { zero_line(ld32(fx + slot), n); }
struct Bank { uint32_t line, mx; int stride, count, mode; bool pre; };
uint32_t bank_mxi(const Bank& b, int ch, int s) { return b.mode == 2 ? (uint32_t)ch : b.mode == 1 ? (uint32_t)s : 0; }
bool rev_alloc_banks(Cpu* c, uint32_t fx, const Bank* bs, int nb, void (*shut)(Cpu*, uint32_t)) {
    for (int ch = 0; ch < 3; ch++) for (int g = 0; g < nb; g++) {
        const Bank& b = bs[g];
        if (b.pre && !ld32(fx + b.mx)) { st32(fx + b.line + 4 * ch, 0); continue; }
        for (int s = 0; s < b.count; s++) if (!alloc_slot(c, fx, b.line + 4 * (ch * b.stride + s), ld32(fx + b.mx + 4 * bank_mxi(b, ch, s)) * 4)) { shut(c, fx); return false; }
    }
    return true; }
void rev_free_banks(Cpu* c, uint32_t fx, const Bank* bs, int nb) { for (int ch = 0; ch < 3; ch++) for (int g = 0; g < nb; g++) for (int s = 0; s < bs[g].count; s++) free_slot(c, fx, bs[g].line + 4 * (ch * bs[g].stride + s)); }
void rev_zero_banks(uint32_t fx, const Bank* bs, int nb) { for (int ch = 0; ch < 3; ch++) for (int g = 0; g < nb; g++) for (int s = 0; s < bs[g].count; s++) zero_slot(fx, bs[g].line + 4 * (ch * bs[g].stride + s), ld32(fx + bs[g].mx + 4 * bank_mxi(bs[g], ch, s))); }
void rev_comb(uint32_t fx, uint32_t po, uint32_t lo, uint32_t co, int n, const uint32_t* row, float ft) { for (int k = 0; k < n; k++) { uint32_t len = row[k]; st32(fx + po + 4 * k, 0); st32(fx + lo + 4 * k, len); stf32(fx + co + 4 * k, std::pow(10.0f, ((float)len * -3.0f) / (ft * 32000.0f))); } }
void do_shutdown(Cpu* c, uint32_t fx, uint32_t ao, void (*fr)(Cpu*, uint32_t)) { if (!fx) return; st32(fx + ao, ld32(fx + ao) | 1); fr(c, fx); }
bool do_settings(Cpu* c, uint32_t fx, uint32_t ao, bool (*init)(Cpu*, uint32_t), void (*shut)(Cpu*, uint32_t)) {
    std::lock_guard<std::recursive_mutex> lk(g_axfx_mutex);
    if (!fx) return false;
    st32(fx + ao, ld32(fx + ao) | 1); shut(c, fx);
    if (!init(c, fx)) return false;
    st32(fx + ao, (ld32(fx + ao) | 2) & ~1u); return true; }
bool do_update(Cpu* c, uint32_t fx, uint32_t ao, bool (*params)(uint32_t), void (*bz)(uint32_t), void (*shut)(Cpu*, uint32_t)) {
    std::lock_guard<std::recursive_mutex> lk(g_axfx_mutex);
    if (!fx) return false;
    st32(fx + ao, ld32(fx + ao) | 1);
    if (bz) bz(fx);
    if (!params(fx)) { shut(c, fx); return false; }
    st32(fx + ao, (ld32(fx + ao) | 2) & ~1u); return true; }
constexpr uint32_t kChLine = 0x00, kChInPos = 0x0C, kChOutPos = 0x10, kChLastPos = 0x14, kChSizeFP = 0x18, kChSize = 0x1C, kChLfoTable = 0x20, kChLfoPhaseAdd = 0x24, kChLfoStepSamp = 0x28, kChLfoDepthSamp = 0x2C, kChLfoPhase = 0x30, kChLfoSign = 0x34, kChLfoLastNum = 0x38, kChLfoLastValue = 0x3C, kChLfoGrad = 0x40, kChLfoGradFactor = 0x44, kChHistory = 0x48, kChHistIndex = 0x78, kChActive = 0x7C;
constexpr uint32_t kChDelayTime = 0x80, kChDepth = 0x84, kChRate = 0x88, kChFeedback = 0x8C, kChBusIn = 0x90, kChBusOut = 0x94, kChOutGain = 0x98, kChSendGain = 0x9C, kChorusLineSamples = 0xC80;
const int32_t* lfo_table() {
    static int32_t table[128];
    static bool ready = false;
    if (!ready) { ready = true; const float step = 2.0f * 3.14159265358979323846f / 256.0f; for (int i = 0; i < 128; i++) table[i] = (int32_t)((float)std::sin((double)(step * (float)i)) * 16777216.0f); }
    return table;
}
uint32_t guest_lfo_table() {
    static uint32_t ea = 0;
    if (!ea) ea = mem::runtime_alloc(128 * 4, 16);
    const int32_t* t = lfo_table(); for (int i = 0; i < 128; i++) st32(ea + 4 * i, (uint32_t)t[i]);
    return ea;
}
const int32_t kSrcNum[512] = {6390, 52574, 6658, -64, 6128, 52562, 6934, -68, 5872, 52540, 7216, -76, 5622, 52506, 7502, -84, 5376, 52460, 7794, -92, 5136, 52404, 8092, -100,
4902, 52338, 8398, -108, 4676, 52260, 8708, -116, 4454, 52170, 9024, -126, 4240, 52070, 9346, -134, 4030, 51960, 9674, -144, 3824, 51838, 10008, -152,
3626, 51704, 10348, -162, 3432, 51560, 10694, -174, 3244, 51408, 11044, -184, 3062, 51242, 11402, -196, 2884, 51066, 11764, -206, 2714, 50880, 12132, -218,
2548, 50684, 12506, -230, 2386, 50478, 12884, -242, 2230, 50262, 13270, -254, 2080, 50036, 13660, -266, 1934, 49798, 14054, -280, 1794, 49552, 14454, -292,
1658, 49296, 14860, -306, 1528, 49032, 15270, -318, 1402, 48758, 15684, -332, 1282, 48474, 16104, -348, 1166, 48182, 16528, -362, 1052, 47880, 16956, -374,
944, 47570, 17390, -388, 840, 47252, 17828, -404, 742, 46924, 18270, -418, 648, 46590, 18716, -430, 558, 46246, 19166, -444, 472, 45896, 19618, -460,
388, 45538, 20076, -474, 308, 45172, 20538, -486, 234, 44798, 21002, -500, 162, 44416, 21470, -516, 94, 44030, 21940, -530, 30, 43636, 22412, -542,
-32, 43236, 22888, -554, -88, 42830, 23368, -566, -142, 42416, 23848, -580, -194, 41998, 24332, -592, -242, 41572, 24818, -604, -286, 41142, 25306, -612,
-326, 40708, 25796, -622, -366, 40268, 26286, -632, -402, 39822, 26778, -642, -436, 39372, 27270, -650, -468, 38918, 27764, -656, -496, 38460, 28260, -664,
-522, 37996, 28754, -670, -546, 37530, 29250, -674, -568, 37062, 29746, -678, -588, 36590, 30242, -682, -604, 36114, 30738, -682, -620, 35634, 31234, -682,
-634, 35154, 31728, -680, -646, 34670, 32222, -680, -656, 34184, 32714, -676, -664, 33696, 33206, -672, -672, 33206, 33696, -664, -676, 32714, 34184, -656,
-680, 32222, 34670, -646, -680, 31728, 35154, -634, -682, 31234, 35634, -620, -682, 30738, 36114, -604, -682, 30242, 36590, -588, -678, 29746, 37062, -568,
-674, 29250, 37530, -546, -670, 28754, 37996, -522, -664, 28260, 38460, -496, -656, 27764, 38918, -468, -650, 27270, 39372, -436, -642, 26778, 39822, -402,
-632, 26286, 40268, -366, -622, 25796, 40708, -326, -612, 25306, 41142, -286, -604, 24818, 41572, -242, -592, 24332, 41998, -194, -580, 23848, 42416, -142,
-566, 23368, 42830, -88, -554, 22888, 43236, -32, -542, 22412, 43636, 30, -530, 21940, 44030, 94, -516, 21470, 44416, 162, -500, 21002, 44798, 234,
-486, 20538, 45172, 308, -474, 20076, 45538, 388, -460, 19618, 45896, 472, -444, 19166, 46246, 558, -430, 18716, 46590, 648, -418, 18270, 46924, 742,
-404, 17828, 47252, 840, -388, 17390, 47570, 944, -374, 16956, 47880, 1052, -362, 16528, 48182, 1166, -348, 16104, 48474, 1282, -332, 15684, 48758, 1402,
-318, 15270, 49032, 1528, -306, 14860, 49296, 1658, -292, 14454, 49552, 1794, -280, 14054, 49798, 1934, -266, 13660, 50036, 2080, -254, 13270, 50262, 2230,
-242, 12884, 50478, 2386, -230, 12506, 50684, 2548, -218, 12132, 50880, 2714, -206, 11764, 51066, 2884, -196, 11402, 51242, 3062, -184, 11044, 51408, 3244,
-174, 10694, 51560, 3432, -162, 10348, 51704, 3626, -152, 10008, 51838, 3824, -144, 9674, 51960, 4030, -134, 9346, 52070, 4240, -126, 9024, 52170, 4454,
-116, 8708, 52260, 4676, -108, 8398, 52338, 4902, -100, 8092, 52404, 5136, -92, 7794, 52460, 5376, -84, 7502, 52506, 5622, -76, 7216, 52540, 5872,
-68, 6934, 52562, 6128, -64, 6658, 52574, 6390};
const float* src_coef_table() {
    static float table[128 * 4];
    static bool ready = false;
    if (!ready) { ready = true; for (int i = 0; i < 512; i++) table[i] = (float)kSrcNum[i] * (1.0f / 65536.0f); }
    return table;
}
int32_t chorus_lfo_next(uint32_t fx) {
    uint32_t phase = ld32(fx + kChLfoPhase), hi = phase & 0xFFFF0000u;
    int64_t value;
    if (hi != ld32(fx + kChLfoLastNum)) {
        st32(fx + kChLfoLastNum, hi);
        uint32_t idx = (hi >> 16) & 0x7F, idx2 = (idx + 1) & 0x7F;
        int64_t grad = ((int64_t)(lfo_table()[idx2] - lfo_table()[idx]) * (int64_t)(int32_t)ld32(fx + kChLfoGradFactor)) >> 24; st32(fx + kChLfoGrad, (uint32_t)(int32_t)grad);
        value = ((int64_t)lfo_table()[idx] * (int64_t)(int32_t)ld32(fx + kChLfoDepthSamp)) >> 24;
    } else value = (int64_t)(int32_t)ld32(fx + kChLfoLastValue) + (int64_t)(int32_t)ld32(fx + kChLfoGrad);
    st32(fx + kChLfoLastValue, (uint32_t)(int32_t)value);
    if (ld32(fx + kChLfoSign) >= 1) value = -value;
    phase += ld32(fx + kChLfoPhaseAdd);
    if ((phase & 0xFF800000u) != 0) { phase &= 0x7FFFFFu; st32(fx + kChLfoSign, ld32(fx + kChLfoSign) ^ 1); }
    st32(fx + kChLfoPhase, phase);
    return (int32_t)value;
}
bool chorus_alloc_delay(Cpu* c, uint32_t fx) { st32(fx + kChSize, kChorusLineSamples);
    for (int ch = 0; ch < 3; ch++) if (!alloc_slot(c, fx, kChLine + 4 * ch, kChorusLineSamples * 4)) return false; return true; }
void chorus_free_delay(Cpu* c, uint32_t fx) { for (int ch = 0; ch < 3; ch++) free_slot(c, fx, kChLine + 4 * ch); }
bool chorus_init_delay(uint32_t fx) {
    uint32_t sz = ld32(fx + kChSize);
    for (int ch = 0; ch < 3; ch++) { uint32_t line = ld32(fx + kChLine + 4 * ch); if (!line) return false; zero_line(line, sz); }
    st32(fx + kChInPos, 0);
    uint32_t out_pos = ld32(fx + kChSize) - (uint32_t)(int32_t)(32.0f * (float)ldf32(fx + kChDelayTime));
    out_pos <<= 16;
    st32(fx + kChOutPos, out_pos); st32(fx + kChLastPos, out_pos); st32(fx + kChSizeFP, ld32(fx + kChSize) << 16); return true; }
bool chorus_init_params(uint32_t fx) {
    float delay_time = (float)ldf32(fx + kChDelayTime), depth = (float)ldf32(fx + kChDepth), rate = (float)ldf32(fx + kChRate);
    float feedback = (float)ldf32(fx + kChFeedback), out_gain = (float)ldf32(fx + kChOutGain), send_gain = (float)ldf32(fx + kChSendGain);
    if (!in_range(delay_time, 0.1f, 50.0f) || !in_range(depth, 0.0f, 1.0f) || !in_range(rate, 0.1f, 2.0f)) return false;
    if (!in_range(feedback, 0.0f, 1.0f) || feedback >= 1.0f || !in_range(out_gain, 0.0f, 1.0f) || !in_range(send_gain, 0.0f, 1.0f)) return false;
    st32(fx + kChLfoTable, guest_lfo_table());
    float base = 32.0f * delay_time, depth_samp = base * depth;
    if (depth_samp >= base) { depth_samp -= 1.0f; if (depth_samp < 0.0f) depth_samp = 0.0f; }
    st32(fx + kChLfoDepthSamp, (uint32_t)(int32_t)(65536.0f * depth_samp)); st32(fx + kChLfoPhaseAdd, (uint32_t)(int32_t)(65536.0f * ((256.0f * rate) / 32000.0f)));
    float step = (32000.0f / rate) * 0.00390625f;
    st32(fx + kChLfoStepSamp, (uint32_t)(int32_t)(65536.0f * step)); st32(fx + kChLfoGradFactor, (uint32_t)(int32_t)(65536.0f * (depth_samp / step)));
    st32(fx + kChLfoLastNum, 0xFFFFFFFFu);
    const uint32_t zero_offs[4] = {kChLfoPhase, kChLfoSign, kChLfoLastValue, kChLfoGrad};
    for (int k = 0; k < 4; k++) st32(fx + zero_offs[k], 0);
    for (int ch = 0; ch < 3; ch++) for (int k = 0; k < 4; k++) stf32(fx + kChHistory + 16 * ch + 4 * k, 0.0f);
    st32(fx + kChHistIndex, 0); return true; }
bool chorus_update_params(uint32_t fx) { return chorus_init_delay(fx) && chorus_init_params(fx); }
void chorus_shutdown(Cpu* c, uint32_t fx) { do_shutdown(c, fx, kChActive, chorus_free_delay); }
bool chorus_init(Cpu* c, uint32_t fx) {
    if (!fx) return false;
    st32(fx + kChActive, 1);
    if (!chorus_alloc_delay(c, fx)) { chorus_shutdown(c, fx); return false; }
    if (!chorus_init_delay(fx)) { chorus_shutdown(c, fx); return false; }
    if (!chorus_init_params(fx)) { chorus_shutdown(c, fx); return false; }
    st32(fx + kChActive, ld32(fx + kChActive) & ~1u); return true; }
void chorus_callback(Cpu* c, uint32_t fx) { std::lock_guard<std::recursive_mutex> lk(g_axfx_mutex);
    uint32_t bus[3], bin[3], bout[3];
    if (!cb_begin(c, fx, kChActive, kChBusIn, kChBusOut, bus, bin, bout)) return;
    float feedback = (float)ldf32(fx + kChFeedback), out_gain = (float)ldf32(fx + kChOutGain), send_gain = (float)ldf32(fx + kChSendGain);
    uint32_t line_size = ld32(fx + kChSize);
    float* lines[3];
    float hist[3][4];
    for (int ch = 0; ch < 3; ch++) {
        lines[ch] = shadow_f32(ld32(fx + kChLine + 4 * ch), line_size);
        for (int k = 0; k < 4; k++) hist[ch][k] = (float)ldf32(fx + kChHistory + 16 * ch + 4 * k);
    }
    int32_t size_fp = (int32_t)ld32(fx + kChSizeFP);
    uint32_t in_pos = ld32(fx + kChInPos), hist_index = ld32(fx + kChHistIndex);
    int32_t out_pos_cur = (int32_t)ld32(fx + kChOutPos), last_pos_cur = (int32_t)ld32(fx + kChLastPos);
    for (uint32_t i = 0; i < 96; i++) {
        int32_t lfo_val = chorus_lfo_next(fx);
        int32_t out_pos = out_pos_cur + lfo_val;
        if (out_pos >= size_fp) out_pos -= size_fp; else if (out_pos < 0) out_pos += size_fp;
        int32_t last_pos = out_pos - last_pos_cur; if (last_pos < 0) last_pos += size_fp;
        uint32_t steps = (uint32_t)(last_pos & 0xFFFF0000) >> 16, read_pos = (uint32_t)last_pos_cur >> 16;
        int32_t frac = last_pos & 0xFFFF;
        while (steps-- > 0) {
            for (int ch = 0; ch < 3; ch++) {
                hist[ch][hist_index] = (lines[ch] && read_pos < line_size) ? lines[ch][read_pos] : 0.0f;
                if (ch == 2) hist_index++;
            }
            read_pos++; hist_index &= 3; if (read_pos >= line_size) read_pos = 0;
        }
        uint32_t src_index = (uint32_t)(frac & 0xFE00) >> 9;
        last_pos_cur = (int32_t)((uint32_t)out_pos & 0xFFFF0000u);
        const float* coef = &src_coef_table()[src_index * 4];
        for (int ch = 0; ch < 3; ch++) {
            float acc = 0.0f;
            for (int k = 0; k < 4; k++) { acc += coef[k] * hist[ch][hist_index]; hist_index = (hist_index + 1) & 3; }
            float in = in_samp(bus, bin, ch, i);
            if (lines[ch] && in_pos < line_size) lines[ch][in_pos] = in + acc * feedback;
            out_pair(bus, bout, ch, i, acc, out_gain, send_gain);
        }
        in_pos++; if (in_pos >= line_size) in_pos = 0;
        out_pos_cur += 0x10000; if (out_pos_cur >= size_fp) out_pos_cur = 0;
    }
    for (int ch = 0; ch < 3; ch++)
        for (int k = 0; k < 4; k++) stf32(fx + kChHistory + 16 * ch + 4 * k, hist[ch][k]);
    st32(fx + kChHistIndex, hist_index);
    st32(fx + kChInPos, in_pos);
    st32(fx + kChLastPos, (uint32_t)last_pos_cur);
    st32(fx + kChOutPos, (uint32_t)out_pos_cur);
}
constexpr uint32_t kDlLineL = 0x00, kDlCurPos = 0x0C, kDlLength = 0x10, kDlMaxLength = 0x14, kDlFeedbackGain = 0x18, kDlLastLpf = 0x1C, kDlLpfCoef = 0x28, kDlOutGainCalc = 0x2C, kDlSendGainCalc = 0x30, kDlActive = 0x34, kDlMaxDelay = 0x38, kDlDelay = 0x3C, kDlFeedback = 0x40, kDlLpf = 0x44, kDlBusIn = 0x48, kDlBusOut = 0x4C, kDlOutGain = 0x50, kDlSendGain = 0x54;
bool delay_init_params(uint32_t fx) {
    float max_delay = (float)ldf32(fx + kDlMaxDelay), delay = (float)ldf32(fx + kDlDelay);
    float feedback = (float)ldf32(fx + kDlFeedback), lpf = (float)ldf32(fx + kDlLpf);
    float out_gain = (float)ldf32(fx + kDlOutGain), send_gain = (float)ldf32(fx + kDlSendGain);
    if (delay > max_delay) return false;
    if (!in_range(feedback, 0.0f, 1.0f) || feedback >= 1.0f || !in_range(lpf, 0.0f, 1.0f) || !in_range(out_gain, 0.0f, 1.0f) || !in_range(send_gain, 0.0f, 1.0f)) return false;
    uint32_t max_len = ld32(fx + kDlMaxLength);
    for (int ch = 0; ch < 3; ch++) { uint32_t line = ld32(fx + kDlLineL + 4 * ch); if (!line) return false; zero_line(line, max_len); }
    uint32_t len = clamp_len(32.0f * delay, max_len);
    if (len == 0) len = 1;
    st32(fx + kDlLength, len); st32(fx + kDlCurPos, 0); st32(fx + kDlFeedbackGain, (uint32_t)(int32_t)(128.0f * feedback));
    st32(fx + kDlLpfCoef, (uint32_t)(int32_t)(128.0f * rev_lpf(lpf)));
    for (int ch = 0; ch < 3; ch++) st32(fx + kDlLastLpf + 4 * ch, 0);
    st32(fx + kDlOutGainCalc, (uint32_t)(int32_t)(128.0f * out_gain)); st32(fx + kDlSendGainCalc, (uint32_t)(int32_t)(128.0f * send_gain)); return true; }
void delay_free_lines(Cpu* c, uint32_t fx) { for (int ch = 0; ch < 3; ch++) free_slot(c, fx, kDlLineL + 4 * ch); }
void delay_shutdown(Cpu* c, uint32_t fx) { do_shutdown(c, fx, kDlActive, delay_free_lines); }
bool delay_init(Cpu* c, uint32_t fx) {
    if (!fx) return false;
    st32(fx + kDlActive, 1);
    float max_delay = (float)ldf32(fx + kDlMaxDelay);
    if (!std::isfinite(max_delay) || max_delay <= 0.0f) { delay_shutdown(c, fx); return false; }
    uint32_t max_len = (uint32_t)(32.0f * max_delay);
    if (max_len == 0) max_len = 1;
    st32(fx + kDlMaxLength, max_len);
    for (int ch = 0; ch < 3; ch++) if (!alloc_slot(c, fx, kDlLineL + 4 * ch, max_len * 4)) { delay_shutdown(c, fx); return false; }
    if (!delay_init_params(fx)) { delay_shutdown(c, fx); return false; }
    st32(fx + kDlActive, (ld32(fx + kDlActive) | 2) & ~1u); return true; }
void delay_callback(Cpu* c, uint32_t fx) { std::lock_guard<std::recursive_mutex> lk(g_axfx_mutex);
    uint32_t bus[3], bin[3], bout[3];
    if (!cb_begin(c, fx, kDlActive, kDlBusIn, kDlBusOut, bus, bin, bout)) return;
    int32_t lpf_coef = (int32_t)ld32(fx + kDlLpfCoef), inverse = 128 - lpf_coef;
    int32_t fb = (int32_t)ld32(fx + kDlFeedbackGain), og = (int32_t)ld32(fx + kDlOutGainCalc), sg = (int32_t)ld32(fx + kDlSendGainCalc);
    uint32_t len = ld32(fx + kDlLength), max_len = std::max(ld32(fx + kDlMaxLength), len), pos = ld32(fx + kDlCurPos);
    int32_t* line[3];
    for (int ch = 0; ch < 3; ch++) line[ch] = shadow_s32(ld32(fx + kDlLineL + 4 * ch), max_len);
    int32_t last_lpf[3];
    for (int ch = 0; ch < 3; ch++) last_lpf[ch] = (int32_t)ld32(fx + kDlLastLpf + 4 * ch);
    for (uint32_t i = 0; i < 96; i++) {
        for (int ch = 0; ch < 3; ch++) {
            int32_t delayed = (line[ch] && pos < max_len) ? line[ch][pos] : 0;
            uint32_t in = (uint32_t)bus_sample(bus, ch, i) + (uint32_t)bus_sample(bin, ch, i);
            int32_t filtered = (int32_t)((uint32_t)inverse * in + (uint32_t)lpf_coef * (uint32_t)last_lpf[ch]) >> 7;
            last_lpf[ch] = filtered;
            if (line[ch] && pos < max_len) { int32_t t = (int32_t)((uint32_t)delayed * (uint32_t)fb) >> 7; line[ch][pos] = (int32_t)((uint32_t)filtered + (uint32_t)t); }
            bus_store(bus, ch, i, (int32_t)((uint32_t)delayed * (uint32_t)og) >> 7); bus_store(bout, ch, i, (int32_t)((uint32_t)delayed * (uint32_t)sg) >> 7);
        }
        pos++; if (pos >= len) pos = 0;
    }
    st32(fx + kDlCurPos, pos);
    for (int ch = 0; ch < 3; ch++) st32(fx + kDlLastLpf + 4 * ch, (uint32_t)last_lpf[ch]);
}
const uint32_t kStdEarlySize[8] = {163, 317, 479, 641, 797, 967, 1123, 1283};
const uint32_t kStdFilterSize[7][4] = {{1789, 1999, 433, 149}, {149, 293, 251, 103}, {947, 1361, 433, 137}, {1279, 1531, 509, 149}, {1531, 1847, 563, 179}, {1823, 2357, 571, 137}, {1823, 2357, 571, 179}};
constexpr uint32_t kStdEarlyLine = 0x00, kRsEarlyPos = 0x0C, kRsEarlyLen = 0x10, kRsEarlyMax = 0x14, kRsEarlyCoef = 0x18, kRsPreLine = 0x1C, kRsPrePos = 0x28, kRsPreLen = 0x2C, kRsPreMax = 0x30, kRsCombLine = 0x34, kRsCombPos = 0x4C, kRsCombLen = 0x54, kRsCombMax = 0x5C, kRsCombCoef = 0x64, kRsAllLine = 0x6C, kRsAllPos = 0x84, kRsAllLen = 0x8C, kRsAllMax = 0x94, kRsAllCoef = 0x9C;
constexpr uint32_t kRsLastLpf = 0xA0, kRsLpfCoef = 0xAC, kRsActive = 0xB0, kRsEarlyMode = 0xB4, kRsPreMaxTime = 0xB8, kRsPreTime = 0xBC, kRsFusedMode = 0xC0, kRsFusedTime = 0xC4, kRsColoration = 0xC8, kRsDamping = 0xCC, kRsEarlyGain = 0xD0, kRsFusedGain = 0xD4, kRsBusIn = 0xD8, kRsBusOut = 0xDC, kRsOutGain = 0xE0, kRsSendGain = 0xE4;
bool reverb_std_init_params(uint32_t fx) {
    uint32_t early_mode = ld32(fx + kRsEarlyMode), fused_mode = ld32(fx + kRsFusedMode);
    if (early_mode >= 8 || fused_mode >= 6) return false;
    float pre_max = (float)ldf32(fx + kRsPreMaxTime), pre_time = (float)ldf32(fx + kRsPreTime), fused_time = (float)ldf32(fx + kRsFusedTime);
    float coloration = (float)ldf32(fx + kRsColoration), damping = (float)ldf32(fx + kRsDamping);
    if (!std::isfinite(pre_max) || pre_max < 0.0f || !std::isfinite(pre_time) || pre_time < 0.0f || pre_time > pre_max) return false;
    if (!std::isfinite(fused_time) || fused_time < 0.0f) return false;
    if (!in_range(coloration, 0.0f, 1.0f) || !in_range(damping, 0.0f, 1.0f)) return false;
    if (!in_range((float)ldf32(fx + kRsEarlyGain), 0.0f, 1.0f) || !in_range((float)ldf32(fx + kRsFusedGain), 0.0f, 1.0f)) return false;
    if (!in_range((float)ldf32(fx + kRsOutGain), 0.0f, 1.0f) || !in_range((float)ldf32(fx + kRsSendGain), 0.0f, 1.0f)) return false;
    st32(fx + kRsEarlyPos, 0); st32(fx + kRsEarlyLen, kStdEarlySize[early_mode]);
    stf32(fx + kRsEarlyCoef, early_mode <= 3 ? -0.33f : 0.33f);
    st32(fx + kRsPrePos, 0); st32(fx + kRsPreLen, clamp_len(32000.0f * pre_time, ld32(fx + kRsPreMax)));
    rev_comb(fx, kRsCombPos, kRsCombLen, kRsCombCoef, 2, kStdFilterSize[fused_mode], fused_time);
    for (int k = 0; k < 2; k++) { st32(fx + kRsAllPos + 4 * k, 0); st32(fx + kRsAllLen + 4 * k, kStdFilterSize[fused_mode][k + 2]); }
    stf32(fx + kRsAllCoef, coloration); stf32(fx + kRsLpfCoef, rev_lpf(damping));
    for (int ch = 0; ch < 3; ch++) stf32(fx + kRsLastLpf + 4 * ch, 0.0f); return true; }
const Bank kStdBanks[4] = {{kStdEarlyLine, kRsEarlyMax, 1, 1, 0, false}, {kRsPreLine, kRsPreMax, 1, 1, 0, true}, {kRsCombLine, kRsCombMax, 2, 2, 1, false}, {kRsAllLine, kRsAllMax, 2, 2, 1, false}};
void reverb_std_bzero(uint32_t fx) { rev_zero_banks(fx, kStdBanks, 4); }
void reverb_std_free(Cpu* c, uint32_t fx) { rev_free_banks(c, fx, kStdBanks, 4); }
void reverb_std_shutdown(Cpu* c, uint32_t fx) { do_shutdown(c, fx, kRsActive, reverb_std_free); }
bool reverb_std_init(Cpu* c, uint32_t fx) {
    if (!fx) return false;
    st32(fx + kRsActive, 1);
    float pre_max = (float)ldf32(fx + kRsPreMaxTime);
    if (!std::isfinite(pre_max) || pre_max < 0.0f) { reverb_std_shutdown(c, fx); return false; }
    st32(fx + kRsEarlyMax, kStdEarlySize[7]); st32(fx + kRsPreMax, (uint32_t)(32000.0f * pre_max));
    for (int k = 0; k < 2; k++) st32(fx + kRsCombMax + 4 * k, kStdFilterSize[6][k]);
    for (int k = 0; k < 2; k++) st32(fx + kRsAllMax + 4 * k, kStdFilterSize[6][k + 2]);
    if (!rev_alloc_banks(c, fx, kStdBanks, 4, reverb_std_shutdown)) return false;
    reverb_std_bzero(fx);
    if (!reverb_std_init_params(fx)) { reverb_std_shutdown(c, fx); return false; }
    st32(fx + kRsActive, ld32(fx + kRsActive) & ~1u); return true; }
void reverb_std_callback(Cpu* c, uint32_t fx) { std::lock_guard<std::recursive_mutex> lk(g_axfx_mutex);
    uint32_t bus[3], bin[3], bout[3];
    if (!cb_begin(c, fx, kRsActive, kRsBusIn, kRsBusOut, bus, bin, bout)) return;
    float lpf_coef = (float)ldf32(fx + kRsLpfCoef), lpf_inv = 1.0f - lpf_coef;
    float early_coef = (float)ldf32(fx + kRsEarlyCoef), comb_coef0 = (float)ldf32(fx + kRsCombCoef), comb_coef1 = (float)ldf32(fx + kRsCombCoef + 4);
    float allpass_coef = (float)ldf32(fx + kRsAllCoef), early_gain = 0.6f * (float)ldf32(fx + kRsEarlyGain), fused_gain = 0.6f * (float)ldf32(fx + kRsFusedGain);
    float out_gain = (float)ldf32(fx + kRsOutGain), send_gain = (float)ldf32(fx + kRsSendGain);
    uint32_t early_len = ld32(fx + kRsEarlyLen), pre_len = ld32(fx + kRsPreLen);
    uint32_t comb_len0 = ld32(fx + kRsCombLen), comb_len1 = ld32(fx + kRsCombLen + 4);
    uint32_t all_len0 = ld32(fx + kRsAllLen), all_len1 = ld32(fx + kRsAllLen + 4);
    uint32_t early_max = std::max(ld32(fx + kRsEarlyMax), early_len), pre_max = std::max(ld32(fx + kRsPreMax), pre_len);
    uint32_t comb_max0 = std::max(ld32(fx + kRsCombMax), comb_len0), comb_max1 = std::max(ld32(fx + kRsCombMax + 4), comb_len1);
    uint32_t all_max0 = std::max(ld32(fx + kRsAllMax), all_len0), all_max1 = std::max(ld32(fx + kRsAllMax + 4), all_len1);
    float* early_line[3]; float* pre_line[3]; float* comb_line[3][2]; float* all_line[3][2];
    float last_lpf[3];
    for (int ch = 0; ch < 3; ch++) {
        early_line[ch] = shadow_f32(ld32(fx + kStdEarlyLine + 4 * ch), early_max);
        pre_line[ch] = pre_len ? shadow_f32(ld32(fx + kRsPreLine + 4 * ch), pre_max) : nullptr;
        comb_line[ch][0] = shadow_f32(ld32(fx + kRsCombLine + 4 * (ch * 2)), comb_max0);
        comb_line[ch][1] = shadow_f32(ld32(fx + kRsCombLine + 4 * (ch * 2 + 1)), comb_max1);
        all_line[ch][0] = shadow_f32(ld32(fx + kRsAllLine + 4 * (ch * 2)), all_max0);
        all_line[ch][1] = shadow_f32(ld32(fx + kRsAllLine + 4 * (ch * 2 + 1)), all_max1);
        last_lpf[ch] = (float)ldf32(fx + kRsLastLpf + 4 * ch);
    }
    uint32_t early_pos = ld32(fx + kRsEarlyPos), pre_pos = ld32(fx + kRsPrePos);
    uint32_t comb_pos0 = ld32(fx + kRsCombPos), comb_pos1 = ld32(fx + kRsCombPos + 4);
    uint32_t all_pos0 = ld32(fx + kRsAllPos), all_pos1 = ld32(fx + kRsAllPos + 4);
    for (uint32_t i = 0; i < 96; i++) {
        for (int ch = 0; ch < 3; ch++) {
            float in = in_samp(bus, bin, ch, i);
            float* line = early_line[ch];
            float early_out = (line && early_pos < early_max) ? line[early_pos] : 0.0f;
            if (line && early_pos < early_max) line[early_pos] = in + early_out * early_coef;
            float pre_out = in;
            if (pre_len != 0) {
                float* pl = pre_line[ch];
                if (pl && pre_pos < pre_max) { pre_out = pl[pre_pos]; pl[pre_pos] = in; }
            }
            float* comb0 = comb_line[ch][0]; float* comb1 = comb_line[ch][1];
            float co0 = (comb0 && comb_pos0 < comb_max0) ? comb0[comb_pos0] : 0.0f;
            float co1 = (comb1 && comb_pos1 < comb_max1) ? comb1[comb_pos1] : 0.0f;
            if (comb0 && comb_pos0 < comb_max0) comb0[comb_pos0] = pre_out + co0 * comb_coef0;
            if (comb1 && comb_pos1 < comb_max1) comb1[comb_pos1] = pre_out + co1 * comb_coef1;
            float filtered = ap_stage_p(all_pos0 < all_max0 ? all_line[ch][0] : nullptr, all_pos0, co0 + co1, allpass_coef);
            float lpf_out = lpf_inv * filtered + lpf_coef * last_lpf[ch];
            last_lpf[ch] = lpf_out;
            out_pair(bus, bout, ch, i, early_out * early_gain + ap_stage_p(all_pos1 < all_max1 ? all_line[ch][1] : nullptr, all_pos1, lpf_out, allpass_coef) * fused_gain, out_gain, send_gain);
        }
        early_pos = adv(early_pos, early_len);
        if (pre_len != 0) pre_pos = adv(pre_pos, pre_len);
        comb_pos0 = adv(comb_pos0, comb_len0); comb_pos1 = adv(comb_pos1, comb_len1);
        all_pos0 = adv(all_pos0, all_len0); all_pos1 = adv(all_pos1, all_len1);
    }
    st32(fx + kRsEarlyPos, early_pos);
    if (pre_len != 0) st32(fx + kRsPrePos, pre_pos);
    st32(fx + kRsCombPos, comb_pos0); st32(fx + kRsCombPos + 4, comb_pos1);
    st32(fx + kRsAllPos, all_pos0); st32(fx + kRsAllPos + 4, all_pos1);
    for (int ch = 0; ch < 3; ch++) stf32(fx + kRsLastLpf + 4 * ch, last_lpf[ch]);
}
const uint32_t kHiEarlySize[8][3] = {{157, 479, 829}, {317, 809, 1117}, {479, 941, 1487}, {641, 1259, 1949}, {797, 1667, 2579}, {967, 1901, 2903}, {1123, 2179, 3413}, {1279, 2477, 3889}};
const float kHiEarlyCoef[8][3] = {{0.4f, -1.0f, 0.3f}, {0.5f, -0.95f, 0.3f}, {0.6f, -0.9f, 0.3f}, {0.75f, -0.85f, 0.3f}, {-0.9f, 0.8f, 0.3f}, {-1.0f, 0.7f, 0.3f}, {-1.0f, 0.7f, 0.3f}, {-1.0f, 0.7f, 0.3f}};
const uint32_t kHiFilterSize[7][8] = {{1789, 1999, 2333, 433, 149, 47, 73, 67}, {149, 293, 449, 251, 103, 47, 73, 67}, {947, 1361, 1531, 433, 137, 47, 73, 67}, {1279, 1531, 1973, 509, 149, 47, 73, 67}, {1531, 1847, 2297, 563, 179, 47, 73, 67}, {1823, 2357, 2693, 571, 137, 47, 73, 67}, {1823, 2357, 2693, 571, 179, 47, 73, 67}};
constexpr uint32_t kHiEarlyLine = 0x00, kHiEarlyPos = 0x0C, kHiEarlyLen = 0x18, kHiEarlyMax = 0x1C, kHiEarlyCoefEa = 0x20, kHiPreLine = 0x2C, kHiPrePos = 0x38, kHiPreLen = 0x3C, kHiPreMax = 0x40, kHiCombLine = 0x44, kHiCombPos = 0x68, kHiCombLen = 0x74, kHiCombMax = 0x80, kHiCombCoef = 0x8C, kHiAllLine = 0x98, kHiAllPos = 0xB0, kHiAllLen = 0xB8, kHiAllMax = 0xC0;
constexpr uint32_t kHiLastLine = 0xC8, kHiLastPos = 0xD4, kHiLastLen = 0xE0, kHiLastMax = 0xEC, kHiAllCoef = 0xF8, kHiLastLpf = 0xFC, kHiLpfCoef = 0x108, kHiActive = 0x10C, kHiEarlyMode = 0x110, kHiPreMaxTime = 0x114, kHiPreTime = 0x118, kHiFusedMode = 0x11C, kHiFusedTime = 0x120, kHiColoration = 0x124, kHiDamping = 0x128, kHiCrosstalk = 0x12C, kHiEarlyGain = 0x130;
constexpr uint32_t kHiFusedGain = 0x134, kHiBusIn = 0x138, kHiBusOut = 0x13C, kHiOutGain = 0x140, kHiSendGain = 0x144;
bool reverb_hi_init_params(uint32_t fx) {
    uint32_t early_mode = ld32(fx + kHiEarlyMode), fused_mode = ld32(fx + kHiFusedMode);
    if (early_mode >= 8 || fused_mode >= 6) return false;
    float pre_max = (float)ldf32(fx + kHiPreMaxTime), pre_time = (float)ldf32(fx + kHiPreTime), fused_time = (float)ldf32(fx + kHiFusedTime);
    float coloration = (float)ldf32(fx + kHiColoration), damping = (float)ldf32(fx + kHiDamping);
    if (!std::isfinite(pre_max) || pre_max < 0.0f || !std::isfinite(pre_time) || pre_time < 0.0f || pre_time > pre_max) return false;
    if (!std::isfinite(fused_time) || fused_time < 0.0f) return false;
    if (!in_range(coloration, 0.0f, 1.0f) || !in_range(damping, 0.0f, 1.0f) || !in_range((float)ldf32(fx + kHiCrosstalk), 0.0f, 1.0f)) return false;
    if (!in_range((float)ldf32(fx + kHiEarlyGain), 0.0f, 1.0f) || !in_range((float)ldf32(fx + kHiFusedGain), 0.0f, 1.0f)) return false;
    if (!in_range((float)ldf32(fx + kHiOutGain), 0.0f, 1.0f) || !in_range((float)ldf32(fx + kHiSendGain), 0.0f, 1.0f)) return false;
    uint32_t early_len = kHiEarlySize[early_mode][2];
    st32(fx + kHiEarlyLen, early_len);
    float early_gain = (float)ldf32(fx + kHiEarlyGain);
    for (int k = 0; k < 3; k++) { st32(fx + kHiEarlyPos + 4 * k, early_len - kHiEarlySize[early_mode][k]); stf32(fx + kHiEarlyCoefEa + 4 * k, early_gain * kHiEarlyCoef[early_mode][k] * 0.6f); }
    st32(fx + kHiPrePos, 0); st32(fx + kHiPreLen, clamp_len(32000.0f * pre_time, ld32(fx + kHiPreMax)));
    rev_comb(fx, kHiCombPos, kHiCombLen, kHiCombCoef, 3, kHiFilterSize[fused_mode], fused_time);
    for (int k = 0; k < 2; k++) { st32(fx + kHiAllPos + 4 * k, 0); st32(fx + kHiAllLen + 4 * k, kHiFilterSize[fused_mode][k + 3]); }
    for (int ch = 0; ch < 3; ch++) { st32(fx + kHiLastPos + 4 * ch, 0); st32(fx + kHiLastLen + 4 * ch, kHiFilterSize[fused_mode][ch + 5]); }
    stf32(fx + kHiAllCoef, coloration); stf32(fx + kHiLpfCoef, rev_lpf(damping));
    for (int ch = 0; ch < 3; ch++) stf32(fx + kHiLastLpf + 4 * ch, 0.0f); return true; }
const Bank kHiBanks[5] = {{kHiEarlyLine, kHiEarlyMax, 1, 1, 0, false}, {kHiPreLine, kHiPreMax, 1, 1, 0, true}, {kHiCombLine, kHiCombMax, 3, 3, 1, false}, {kHiAllLine, kHiAllMax, 2, 2, 1, false}, {kHiLastLine, kHiLastMax, 1, 1, 2, false}};
void reverb_hi_bzero(uint32_t fx) { rev_zero_banks(fx, kHiBanks, 5); }
void reverb_hi_free(Cpu* c, uint32_t fx) { rev_free_banks(c, fx, kHiBanks, 5); }
void reverb_hi_shutdown(Cpu* c, uint32_t fx) { do_shutdown(c, fx, kHiActive, reverb_hi_free); }
bool reverb_hi_init(Cpu* c, uint32_t fx) {
    if (!fx) return false;
    st32(fx + kHiActive, 1);
    float pre_max = (float)ldf32(fx + kHiPreMaxTime);
    if (!std::isfinite(pre_max) || pre_max < 0.0f) { reverb_hi_shutdown(c, fx); return false; }
    st32(fx + kHiEarlyMax, kHiEarlySize[7][2]); st32(fx + kHiPreMax, (uint32_t)(32000.0f * pre_max));
    for (int k = 0; k < 3; k++) st32(fx + kHiCombMax + 4 * k, kHiFilterSize[6][k]);
    for (int k = 0; k < 2; k++) st32(fx + kHiAllMax + 4 * k, kHiFilterSize[6][k + 3]);
    for (int ch = 0; ch < 3; ch++) st32(fx + kHiLastMax + 4 * ch, kHiFilterSize[6][ch + 5]);
    if (!rev_alloc_banks(c, fx, kHiBanks, 5, reverb_hi_shutdown)) return false;
    reverb_hi_bzero(fx);
    if (!reverb_hi_init_params(fx)) { reverb_hi_shutdown(c, fx); return false; }
    st32(fx + kHiActive, ld32(fx + kHiActive) & ~1u); return true; }
void reverb_hi_callback(Cpu* c, uint32_t fx) { std::lock_guard<std::recursive_mutex> lk(g_axfx_mutex);
    uint32_t bus[3], bin[3], bout[3];
    if (!cb_begin(c, fx, kHiActive, kHiBusIn, kHiBusOut, bus, bin, bout)) return;
    float lpf_coef = (float)ldf32(fx + kHiLpfCoef), lpf_inv = 1.0f - lpf_coef, allpass_coef = (float)ldf32(fx + kHiAllCoef);
    float fused_gain = 0.6f * (float)ldf32(fx + kHiFusedGain), crosstalk = 0.5f * (float)ldf32(fx + kHiCrosstalk);
    float early_coef[3], comb_coef[3];
    for (int k = 0; k < 3; k++) early_coef[k] = (float)ldf32(fx + kHiEarlyCoefEa + 4 * k);
    for (int k = 0; k < 3; k++) comb_coef[k] = (float)ldf32(fx + kHiCombCoef + 4 * k);
    float out_gain = (float)ldf32(fx + kHiOutGain), send_gain = (float)ldf32(fx + kHiSendGain);
    float* early_line[3]; float* pre_line[3]; float* comb_line[3][3]; float* all_line[3][2]; float* last_line[3];
    uint32_t early_pos[3], comb_pos[3], comb_len[3], comb_max[3], all_pos[2], all_len[2], all_max[2], last_pos[3], last_len[3], last_max[3];
    float last_lpf[3];
    uint32_t early_len = ld32(fx + kHiEarlyLen), pre_pos = ld32(fx + kHiPrePos), pre_len = ld32(fx + kHiPreLen);
    uint32_t early_max = std::max(ld32(fx + kHiEarlyMax), early_len), pre_max = std::max(ld32(fx + kHiPreMax), pre_len);
    for (int k = 0; k < 3; k++) {
        early_pos[k] = ld32(fx + kHiEarlyPos + 4 * k);
        comb_pos[k] = ld32(fx + kHiCombPos + 4 * k);
        comb_len[k] = ld32(fx + kHiCombLen + 4 * k);
        comb_max[k] = std::max(ld32(fx + kHiCombMax + 4 * k), comb_len[k]);
    }
    for (int k = 0; k < 2; k++) {
        all_pos[k] = ld32(fx + kHiAllPos + 4 * k);
        all_len[k] = ld32(fx + kHiAllLen + 4 * k);
        all_max[k] = std::max(ld32(fx + kHiAllMax + 4 * k), all_len[k]);
    }
    for (int ch = 0; ch < 3; ch++) {
        last_pos[ch] = ld32(fx + kHiLastPos + 4 * ch);
        last_len[ch] = ld32(fx + kHiLastLen + 4 * ch);
        last_max[ch] = std::max(ld32(fx + kHiLastMax + 4 * ch), last_len[ch]);
        early_line[ch] = shadow_f32(ld32(fx + kHiEarlyLine + 4 * ch), early_max);
        pre_line[ch] = pre_len ? shadow_f32(ld32(fx + kHiPreLine + 4 * ch), pre_max) : nullptr;
        for (int k = 0; k < 3; k++) comb_line[ch][k] = shadow_f32(ld32(fx + kHiCombLine + 4 * (ch * 3 + k)), comb_max[k]);
        for (int k = 0; k < 2; k++) all_line[ch][k] = shadow_f32(ld32(fx + kHiAllLine + 4 * (ch * 2 + k)), all_max[k]);
        last_line[ch] = shadow_f32(ld32(fx + kHiLastLine + 4 * ch), last_max[ch]);
        last_lpf[ch] = (float)ldf32(fx + kHiLastLpf + 4 * ch);
    }
    for (uint32_t i = 0; i < 96; i++) {
        float mixed[3];
        for (int ch = 0; ch < 3; ch++) {
            float in = in_samp(bus, bin, ch, i);
            float* el = early_line[ch];
            float early_out = 0.0f;
            if (el) {
                for (int k = 0; k < 3; k++) if (early_pos[k] < early_max) early_out += early_coef[k] * el[early_pos[k]];
                if (early_pos[2] < early_max) el[early_pos[2]] = in;
            }
            float pre_out = in;
            if (pre_len != 0) {
                float* pl = pre_line[ch];
                if (pl && pre_pos < pre_max) { pre_out = pl[pre_pos]; pl[pre_pos] = in; }
            }
            float sum = 0.0f;
            for (int k = 0; k < 3; k++) {
                float* cl = comb_line[ch][k]; uint32_t pos = comb_pos[k];
                float co = (cl && pos < comb_max[k]) ? cl[pos] : 0.0f;
                if (cl && pos < comb_max[k]) cl[pos] = pre_out + co * comb_coef[k];
                sum += co;
            }
            for (int k = 0; k < 2; k++) sum = ap_stage_p(all_pos[k] < all_max[k] ? all_line[ch][k] : nullptr, all_pos[k], sum, allpass_coef);
            float lpf_out = lpf_inv * sum + lpf_coef * last_lpf[ch];
            last_lpf[ch] = lpf_out;
            uint32_t lp = last_pos[ch];
            mixed[ch] = ap_stage_p(lp < last_max[ch] ? last_line[ch] : nullptr, lp, lpf_out, allpass_coef) * fused_gain + early_out;
            last_pos[ch] = adv(lp, last_len[ch]);
        }
        float sums[3] = {mixed[1] + mixed[2], mixed[0] + mixed[2], mixed[0] + mixed[1]};
        for (int ch = 0; ch < 3; ch++) out_pair(bus, bout, ch, i, mixed[ch] + sums[ch] * crosstalk, out_gain, send_gain);
        for (int k = 0; k < 3; k++) early_pos[k] = adv(early_pos[k], early_len);
        if (pre_len != 0) pre_pos = adv(pre_pos, pre_len);
        for (int k = 0; k < 3; k++) comb_pos[k] = adv(comb_pos[k], comb_len[k]);
        for (int k = 0; k < 2; k++) all_pos[k] = adv(all_pos[k], all_len[k]);
    }
    for (int k = 0; k < 3; k++) {
        st32(fx + kHiEarlyPos + 4 * k, early_pos[k]);
        st32(fx + kHiCombPos + 4 * k, comb_pos[k]);
    }
    if (pre_len != 0) st32(fx + kHiPrePos, pre_pos);
    for (int k = 0; k < 2; k++) st32(fx + kHiAllPos + 4 * k, all_pos[k]);
    for (int ch = 0; ch < 3; ch++) {
        st32(fx + kHiLastPos + 4 * ch, last_pos[ch]);
        stf32(fx + kHiLastLpf + 4 * ch, last_lpf[ch]);
    }
}
}
HLE(snduser2, AXFXSetHooks) {
    std::lock_guard<std::recursive_mutex> lk(g_axfx_mutex);
    g_axfx_hooks_set = true; g_axfx_alloc_hook = arg(c, 0); g_axfx_free_hook = arg(c, 1);
}
void axfx_ss_save(ss::Writer& w) {
    std::lock_guard<std::recursive_mutex> lk(g_axfx_mutex);
    flush_shadows_to_guest();
    w.u8(g_axfx_hooks_set); w.u32(g_axfx_alloc_hook); w.u32(g_axfx_free_hook);
}
void axfx_ss_load(ss::Reader r) {
    std::lock_guard<std::recursive_mutex> lk(g_axfx_mutex);
    g_shadows.clear();
    bool set = r.u8() != 0; uint32_t alloc = r.u32(), free_ = r.u32();
    if (r.ok) { g_axfx_hooks_set = set; g_axfx_alloc_hook = alloc; g_axfx_free_hook = free_; }
}
HLE(snduser2, AXFXGetHooks) {
    std::lock_guard<std::recursive_mutex> lk(g_axfx_mutex);
    ensure_default_hooks();
    if (arg(c, 0)) st32(arg(c, 0), g_axfx_alloc_hook);
    if (arg(c, 1)) st32(arg(c, 1), g_axfx_free_hook);
}
HLE(snduser2, AXFXChorusExpGetMemSize) { ret(c, 0x3200 * 3); }
HLE(snduser2, AXFXChorusExpInit) { std::lock_guard<std::recursive_mutex> lk(g_axfx_mutex); ret(c, chorus_init(c, arg(c, 0)) ? 1 : 0); }
HLE(snduser2, AXFXChorusExpShutdown) { std::lock_guard<std::recursive_mutex> lk(g_axfx_mutex); chorus_shutdown(c, arg(c, 0)); }
HLE(snduser2, AXFXChorusExpCallback) { chorus_callback(c, arg(c, 1)); }
HLE(snduser2, AXFXChorusExpSettingsUpdate) { ret(c, do_update(c, arg(c, 0), kChActive, chorus_update_params, nullptr, chorus_shutdown) ? 1 : 0); }
HLE(snduser2, AXFXDelayExpGetMemSize) {
    uint32_t fx = arg(c, 0);
    float m = fx ? (float)ldf32(fx + kDlMaxDelay) : 0.0f;
    if (!fx) { ret(c, 0); return; }
    ret(c, (uint32_t)((int64_t)(int32_t)(32.0f * m) * 12));
}
HLE(snduser2, AXFXDelayExpInit) { std::lock_guard<std::recursive_mutex> lk(g_axfx_mutex); ret(c, delay_init(c, arg(c, 0)) ? 1 : 0); }
HLE(snduser2, AXFXDelayExpShutdown) { std::lock_guard<std::recursive_mutex> lk(g_axfx_mutex); delay_shutdown(c, arg(c, 0)); }
HLE(snduser2, AXFXDelayExpCallback) { delay_callback(c, arg(c, 1)); }
HLE(snduser2, AXFXDelayExpSettings) { ret(c, do_settings(c, arg(c, 0), kDlActive, delay_init, delay_shutdown) ? 1 : 0); }
HLE(snduser2, AXFXDelayExpSettingsUpdate) { ret(c, do_update(c, arg(c, 0), kDlActive, delay_init_params, nullptr, delay_shutdown) ? 1 : 0); }
HLE(snduser2, AXFXReverbStdExpGetMemSize) {
    uint32_t fx = arg(c, 0);
    float pm = fx ? (float)ldf32(fx + kRsPreMaxTime) : 0.0f;
    if (!fx) { ret(c, 0); return; }
    int64_t samples = (int64_t)kStdEarlySize[7] + (int64_t)(32000.0f * pm);
    for (int k = 0; k < 2; k++) samples += (int64_t)kStdFilterSize[6][k]; for (int k = 0; k < 2; k++) samples += (int64_t)kStdFilterSize[6][k + 2];
    ret(c, (uint32_t)(samples * 4 * 3));
}
HLE(snduser2, AXFXReverbStdExpInit) { std::lock_guard<std::recursive_mutex> lk(g_axfx_mutex); ret(c, reverb_std_init(c, arg(c, 0)) ? 1 : 0); }
HLE(snduser2, AXFXReverbStdExpShutdown) { std::lock_guard<std::recursive_mutex> lk(g_axfx_mutex); reverb_std_shutdown(c, arg(c, 0)); }
HLE(snduser2, AXFXReverbStdExpCallback) { reverb_std_callback(c, arg(c, 1)); }
HLE(snduser2, AXFXReverbStdExpSettings) { ret(c, do_settings(c, arg(c, 0), kRsActive, reverb_std_init, reverb_std_shutdown) ? 1 : 0); }
HLE(snduser2, AXFXReverbStdExpSettingsUpdate) { ret(c, do_update(c, arg(c, 0), kRsActive, reverb_std_init_params, reverb_std_bzero, reverb_std_shutdown) ? 1 : 0); }
HLE(snduser2, AXFXReverbHiExpGetMemSize) {
    uint32_t fx = arg(c, 0);
    float pm = fx ? (float)ldf32(fx + kHiPreMaxTime) : 0.0f;
    if (!fx) { ret(c, 0); return; }
    int64_t samples = (int64_t)kHiEarlySize[7][2] + (int64_t)(32000.0f * pm);
    for (int k = 0; k < 3; k++) samples += (int64_t)kHiFilterSize[6][k]; for (int k = 0; k < 2; k++) samples += (int64_t)kHiFilterSize[6][k + 3];
    samples *= 3; for (int ch = 0; ch < 3; ch++) samples += (int64_t)kHiFilterSize[6][ch + 5];
    ret(c, (uint32_t)(samples * 4));
}
HLE(snduser2, AXFXReverbHiExpInit) { std::lock_guard<std::recursive_mutex> lk(g_axfx_mutex); ret(c, reverb_hi_init(c, arg(c, 0)) ? 1 : 0); }
HLE(snduser2, AXFXReverbHiExpShutdown) { std::lock_guard<std::recursive_mutex> lk(g_axfx_mutex); reverb_hi_shutdown(c, arg(c, 0)); }
HLE(snduser2, AXFXReverbHiExpCallback) { reverb_hi_callback(c, arg(c, 1)); }
HLE(snduser2, AXFXReverbHiExpSettings) { ret(c, do_settings(c, arg(c, 0), kHiActive, reverb_hi_init, reverb_hi_shutdown) ? 1 : 0); }
HLE(snduser2, AXFXReverbHiExpSettingsUpdate) { ret(c, do_update(c, arg(c, 0), kHiActive, reverb_hi_init_params, reverb_hi_bzero, reverb_hi_shutdown) ? 1 : 0); }
