#include "title_view.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

#include "gx2/gx2_cmd.h"
#include "release.h"
#include "runtime.h"
#include "vk/vk_window.h"

namespace title_view {
namespace {
std::atomic<float> g_lift{0};
std::atomic<int> g_state{0};
float g_next_lift = 0;
int g_next_state = 0, g_ready = 0;
bool g_title = false;
constexpr int kOpeningFade = 30;

bool ok(uint32_t p) { return p >= 0x10000000u && p < 0xF0000000u; }

std::vector<uint32_t> cameras(uint32_t pipeline, uint32_t target) {
    uint32_t list = ld32(ld32(pipeline + 8) + 0x54);
    std::vector<uint32_t> out;
    for (uint32_t cam = ld32(list), n = 0; ok(cam) && n < 256; cam = ld32(cam + 0x170), n++)
        if (ld32(cam + 0x180) == target && ok(ld32(cam + 0x178)) && ld8(ld32(cam + 0x178) + 0x1D)) out.push_back(cam);
    return out;
}

bool boot(uint32_t cam) {
    uint32_t name = ld32(cam + 0x17C);
    return ok(name) && !strcmp((const char*)ppc_ptr(name), "boot_tv");
}

bool map_ready() {
    static const release::Data kField{0x100B5EEC};
    uint32_t f = ld32(kField);
    return ok(f) && ld8(f + 0x68) && ld32(f + 0x38) == 11 && ld32(f + 0x3C) == 11;
}

struct Saved {
    uint32_t at;
    std::string bytes;
    Saved(uint32_t a, uint32_t n) : at(a), bytes((const char*)ppc_ptr(a), n) {}
    void restore() const { memcpy(ppc_ptr(at), bytes.data(), bytes.size()); }
};

void project(Cpu* c, uint32_t p) {
    static const release::Code kOrtho{0x0235D6C4}, kPerspective{0x0235DA20};
    guest_call(c, ld8(p + 0x28) ? kPerspective : kOrtho, {p});
}

void widen(uint32_t p, const View& v) {
    if (!ld8(p + 0x28)) {
        stf32(p + 0x08, ldf32(p + 0x08) * v.wide);
        stf32(p + 0x0C, ldf32(p + 0x0C) * v.wide);
        stf32(p + 0x10, ldf32(p + 0x10) * v.down);
        stf32(p + 0x14, ldf32(p + 0x14) * v.up);
        return;
    }
    const float tall = (v.up + v.down) / 2, zoom = ldf32(p + 0x24);
    stf32(p + 0x1C, 2 * std::atan(tall * std::tan(ldf32(p + 0x1C) * zoom / 2)) / zoom);
    stf32(p + 0x20, ldf32(p + 0x20) * v.wide / tall);
    if (v.up == v.down) return;
    stf32(p + 0x40, 0);
    stf32(p + 0x44, v.up / tall - 1);
    stf32(p + 0x48, 1);
    stf32(p + 0x4C, 1);
    st8(p + 0x50, 0);
}

void draw(Cpu* c, const std::vector<uint32_t>& cams, uint32_t target, const View& v) {
    static const release::Code kBind{0x0237CF98}, kClear{0x0237D678};
    std::vector<Saved> projections, rest;
    gx2::sync_render();
    const Saved clear(target + 0xD8, 0xC);
    st32(target + 0xD8, 0x000000FF);
    st8(target + 0xE1, 1);
    guest_call(c, kBind, {target});
    guest_call(c, kClear, {target});
    clear.restore();
    for (uint32_t cam : cams) {
        const uint32_t p = ld32(cam + 0x160), table = ld32(cam + 0x168), matrices = ld32(cam + 0x1A4);
        projections.emplace_back(p, 0xAC);
        rest.emplace_back(cam, 0x1C4);
        for (uint32_t m : {ld32(p + 0x34), ld32(p + 0x38)}) rest.emplace_back(m, 0x40);
        rest.emplace_back(matrices, 0x1B0);
        rest.emplace_back(ld32(matrices + 0x20), 0x400);
        if (ld8(p + 0x28) || boot(cam)) {
            widen(p, v);
            project(c, p);
        }
        guest_call(c, ld32(table + 0x1C), {cam});
        guest_call(c, ld32(table + 0x24), {cam});
    }
    gx2::sync_render();
    for (const Saved& s : projections) {
        s.restore();
        project(c, s.at);
        s.restore();
    }
    for (const Saved& s : rest) s.restore();
}

void show(Cpu* c, uint32_t pipeline, uint32_t tv) {
    if (gfx::drc_shape() != 2) return;
    const std::vector<uint32_t> cams = cameras(pipeline, tv);
    if (std::none_of(cams.begin(), cams.end(), boot)) return;
    g_title = true;
    g_ready = map_ready() ? std::min(g_ready + 1, kOpeningFade + 1) : 0;
    uint32_t w = 0, h = 0;
    gfx::drc_physical(w, h);
    if (!w || !h) {
        g_next_lift = g_lift;
        g_next_state = g_state;
        return;
    }
    const View v = view((float)w, (float)h);
    if (!v.on()) return;
    draw(c, cams, tv, v);
    gx2::emit(gx2::OP_DRC_FILL, {});
    g_next_lift = v.lift();
    g_next_state = g_ready > kOpeningFade ? 2 : 1;
}
}

void on_swap() {
    g_lift = g_next_lift;
    g_state = g_next_state;
    if (!g_title) g_ready = 0;
    g_next_lift = 0;
    g_next_state = 0;
    g_title = false;
}

float lift() { return g_lift; }
int state() { return g_state; }
}

HLE(paintsplash, TitleView) {
    const uint32_t tv = arg(c, 0);
    title_view::show(c, c->r[31], tv);
    ret(c, ld32(tv + 0xC) + 0x3C);
}
