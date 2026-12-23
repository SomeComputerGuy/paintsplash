#include "title_view.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "game_state.h"
#include "gx2/gx2.h"
#include "gx2/gx2_cmd.h"
#include "release.h"
#include "runtime.h"
#include "savestate.h"
#include "title_picture.h"
#include "title_texts.h"
#include "vk/reproj.h"
#include "vk/vk_window.h"

namespace title_view {
namespace {
std::atomic<float> g_lift{0}, g_icon{0};
std::atomic<int> g_state{0};
float g_next_lift = 0, g_next_icon = 0;
int g_next_state = 0;
constexpr uint32_t kPictureUp = 7;
bool g_title = false, g_opening = false, g_begun = false, g_skipped = false, g_unseen = false, g_tall = false;
View g_view, g_drawn;
int g_live = 0, g_expected = 0;
constexpr int kSettled = 90;
const int g_forced = getenv("PAINTSPLASH_TITLE_ONCE") ? atoi(getenv("PAINTSPLASH_TITLE_ONCE")) != 0 : -1;
std::atomic<bool> g_once{true};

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

struct Part {
    uint32_t at;
    uint8_t was;
    bool backdrop, logo, icon;
    uint8_t now;
};

std::vector<Part> parts() {
    static const release::Data kScenes{0x100B5ED0};
    const uint32_t scenes = ld32(kScenes), title = ok(scenes) ? ld32(scenes + 0x4C) : 0, list = ok(title) ? ld32(title + 0x150) : 0;
    std::vector<Part> out;
    for (uint32_t m = ok(list) ? ld32(list + 0x3C) : 0, n = 0; ok(m) && n < 16; m = ld32(m + 4), n++) {
        const uint32_t name = ld32(m + 0xC), count = ld16(m + 0x44), shapes = ld32(m + 0x4C), seen = ld32(m + 0x80);
        if (!ok(name) || !ok(shapes) || !ok(seen)) continue;
        const bool backdrop = !strncmp((const char*)ppc_ptr(name), "BootBg", 6), button = !strncmp((const char*)ppc_ptr(name), "IconTvDrc", 9);
        for (uint32_t i = 0; i < count; i++) {
            const uint32_t shape = ld32(shapes + i * 0x34), at = ok(shape) ? shape + 4 + ld32(shape + 4) : 0;
            out.push_back({seen + i, ld8(seen + i), backdrop, ok(at) && !strncmp((const char*)ppc_ptr(at), "Logo", 4), button || (ok(at) && !strncmp((const char*)ppc_ptr(at), "IconTvDrc", 9)), ld8(seen + i)});
        }
    }
    return out;
}

uint32_t g_moved = 0, g_moved_at = 0;

void note_moved(const std::vector<Saved>& before) {
    for (const Saved& s : before)
        for (uint32_t i = 0; i < s.bytes.size(); i++)
            if (ld8(s.at + i) != (uint8_t)s.bytes[i] && !g_moved++) g_moved_at = s.at + i;
}

struct Texts {
    int pictures = 0, ready = 0, once = 0, lines = 0;
    title_texts::Alpha alpha[3][2];
    uint32_t missing[3] = {}, block[3][2] = {}, state = 0, changed = 0, flags = 0;
    float at[3] = {};
    std::string was, found, last;
} g_texts;
int g_away = 0;
constexpr int kSecond = 30;

void read_texts(const std::vector<Part>& title, bool once) {
    static const release::Data kScenes{0x100B5ED0};
    constexpr const char* kMaterials[3] = {"MtLogo", "MtPush", "MypTxtCopyright"};
    Texts& t = g_texts;
    if (!t.pictures++) {
        g_moved = g_moved_at = 0;
        for (title_texts::Drawn& d : title_texts::g_drawn) d = {};
    }
    if (map_ready()) t.ready++;
    if (once) t.once++;
    t.was.clear();
    t.found.clear();
    for (const Part& p : title) {
        t.changed += ld8(p.at) != p.now;
        t.was += p.was ? '1' : '0';
        t.found += ld8(p.at) ? '1' : '0';
    }
    bool seen[3] = {};
    const uint32_t scenes = ld32(kScenes), scene = ok(scenes) ? ld32(scenes + 0x4C) : 0, list = ok(scene) ? ld32(scene + 0x150) : 0;
    t.state = ok(scene) ? ld32(scene + 0x40) : 0;
    for (uint32_t m = ok(list) ? ld32(list + 0x3C) : 0, n = 0; ok(m) && n < 16; m = ld32(m + 4), n++) {
        const uint32_t name = ld32(m + 0xC), materials = ld32(m + 0x50), count = ld16(m + 0x46), players = ld32(m + 0x78);
        if (!ok(name) || !ok(materials) || strcmp((const char*)ppc_ptr(name), "Title")) continue;
        t.flags |= ld8(m + 0x84);
        const uint32_t player = ok(players) ? ld32(players) : 0;
        for (int k = 0; k < 3; k++) t.at[k] = ok(player) ? ldf32(player + 0x48 + k * 0x100) : -1;
        for (uint32_t i = 0; i < count && i < 16; i++) {
            const uint32_t at = materials + i * 0x3C, resource = ld32(at), block = ld32(at + 0x14);
            const uint32_t material = ok(resource) ? resource + 4 + ld32(resource + 4) : 0;
            if (!ok(material) || !ok(block)) continue;
            for (int k = 0; k < 3; k++)
                if (!strcmp((const char*)ppc_ptr(material), kMaterials[k])) {
                    const uint32_t size = ld32(at + 0x18), other = size >= 0x60 && size <= 0x1000 && ld8(at + 7) == 2 ? block + size : 0;
                    for (int copy = 0; copy < 2; copy++) {
                        t.block[k][copy] = copy ? other : block;
                        if (t.block[k][copy]) t.alpha[k][copy].add(u32_as_f32(__builtin_bswap32(ld32(t.block[k][copy] + title_texts::kAlpha[k]))));
                    }
                    seen[k] = true;
                }
        }
    }
    for (int k = 0; k < 3; k++) t.missing[k] += !seen[k];
}

void log_texts() {
    static const release::Data kPausedOn{0x100B5F98}, kPausedOff{0x100B5F9C};
    Texts& t = g_texts;
    for (int k = 0; k < 3; k++) std::copy(t.block[k], t.block[k] + 2, title_texts::g_drawn[k].block);
    title_texts::g_watch = t.ready <= 10 * kSecond;
    const bool first = t.ready == kSecond && !t.once, switched = t.once == kSecond;
    if (!first && !switched && (t.ready < kSecond || t.ready % kSecond)) return;
    std::string game, drawing, kind = std::to_string(t.state) + ' ' + t.was + t.found + (t.changed ? 'c' : ' ') + (g_moved ? 'm' : ' ');
    char b[256];
    for (int k = 0; k < 3; k++) {
        const title_texts::Drawn& d = title_texts::g_drawn[k];
        const bool other = d.width != d.wantedWidth || d.height != d.wantedHeight;
        game += std::string(k ? ", " : "") + title_texts::kNames[k] + ' ' + t.alpha[k][0].text() + " and " + t.alpha[k][1].text();
        if (t.missing[k]) game += " missing in " + std::to_string(t.missing[k]);
        snprintf(b, sizeof b, "%s%s %u draws, alpha %s, texture %08X %ux%u format %X %s%s", k ? "; " : "", title_texts::kNames[k], d.draws, d.alpha.text().c_str(), d.address, d.width,
                 d.height, d.format, !d.width ? "NONE" : d.gpu ? "DRAWN BY THE GPU" : "from the game", other ? (" WANTED " + std::to_string(d.wantedWidth) + "x" + std::to_string(d.wantedHeight)).c_str() : "");
        drawing += b;
        kind += t.alpha[k][0].kind(k != 1) + t.alpha[k][1].kind(k != 1) + (t.missing[k] ? 'x' : ' ') + d.alpha.kind(k != 1);
        snprintf(b, sizeof b, "%d %08X %d %d ", d.draws > 0, d.address, d.gpu, other);
        kind += b;
    }
    const uint32_t paused = ld32(kPausedOn) & ~ld32(kPausedOff);
    kind += std::to_string(t.flags) + ' ' + std::to_string(paused);
    if ((!first && !switched && t.last == kind) || t.lines >= 12) return;
    t.last = kind;
    t.lines++;
    LOG("[title] picture %d, map ready for %d, drawn once for %d, state %u, alpha %s, animations at %.1f %.1f %.1f, parts %s then %s, changed meanwhile %u, camera bytes changed in the wait %u at %08X, flags %02X, paused %X",
        t.pictures, t.ready, t.once, t.state, game.c_str(), t.at[0], t.at[1], t.at[2], t.was.c_str(), t.found.c_str(), t.changed, g_moved, g_moved_at, t.flags, paused);
    LOG("[title] drawn: %s", drawing.c_str());
}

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

void shape(const View& v) {
    gx2::emit(gx2::OP_TITLE_SHAPE, {f32_as_u32(v.wide), f32_as_u32(v.up), f32_as_u32(v.down)});
    g_tall = v.on();
}

void draw(Cpu* c, const std::vector<uint32_t>& cams, uint32_t target, const View& v, uint32_t kind, bool drawn) {
    static const release::Code kBind{0x0237CF98}, kClear{0x0237D678};
    std::vector<Saved> projections, rest;
    gx2::sync_render();
    if (drawn) {
        shape(v);
        guest_call(c, kBind, {target});
    } else {
        const Saved clear(target + 0xD8, 0xC);
        st32(target + 0xD8, 0x000000FF);
        st8(target + 0xE1, 1);
        guest_call(c, kBind, {target});
        guest_call(c, kClear, {target});
        clear.restore();
    }
    std::vector<Part> title = parts();
    auto pass = [&](uint32_t cam) {
        const uint32_t table = ld32(cam + 0x168);
        guest_call(c, ld32(table + 0x1C), {cam});
        guest_call(c, ld32(table + 0x24), {cam});
    };
    auto only = [&](bool logo, bool others, bool icon) {
        for (Part& p : title)
            if (p.was) st8(p.at, p.now = !p.backdrop && (p.logo ? logo : p.icon ? icon : others) ? p.was : 0);
    };
    const View near = scene(v);
    const float seen[3] = {near.wide, near.up, near.down};
    for (uint32_t cam : cams) {
        const uint32_t p = ld32(cam + 0x160), matrices = ld32(cam + 0x1A4);
        if (drawn && ld8(p + 0x28)) continue;
        projections.emplace_back(p, 0xAC);
        rest.emplace_back(cam, 0x1C4);
        for (uint32_t m : {ld32(p + 0x34), ld32(p + 0x38)}) rest.emplace_back(m, 0x40);
        rest.emplace_back(matrices, 0x1B0);
        rest.emplace_back(ld32(matrices + 0x20), 0x400);
        if (ld8(p + 0x28) || boot(cam)) {
            widen(p, ld8(p + 0x28) ? near : v);
            project(c, p);
        }
        if (!boot(cam)) {
            pass(cam);
            continue;
        }
        const bool first = kind == title_picture::kFirst;
        if (first) {
            only(true, false, false);
            pass(cam);
        }
        gx2::title_picture(ld32(target + 0xC) + 0x3C, kind, seen);
        only(!first, true, v.up == 1);
        pass(cam);
        if (v.up == 1) continue;
        const float down = ldf32(p + 0x14) * (1 - 1 / v.up);
        stf32(p + 0x10, ldf32(p + 0x10) - down);
        stf32(p + 0x14, ldf32(p + 0x14) - down);
        project(c, p);
        only(false, false, true);
        pass(cam);
    }
    read_texts(title, drawn);
    for (const Part& p : title)
        if (p.was) st8(p.at, p.was);
    std::vector<Saved> before;
    for (const auto* saved : {&projections, &rest})
        for (const Saved& s : *saved) before.emplace_back(s.at, (uint32_t)s.bytes.size());
    gx2::sync_render();
    note_moved(before);
    log_texts();
    for (const Saved& s : projections) {
        s.restore();
        project(c, s.at);
        s.restore();
    }
    for (const Saved& s : rest) s.restore();
}

std::vector<Saved> g_kept;

void restore(Cpu* c) {
    gx2::sync_render();
    for (const Saved& s : g_kept) s.restore();
    project(c, g_kept[0].at);
    g_kept[0].restore();
    g_kept.clear();
}

void begin(Cpu* c, uint32_t pipeline, uint32_t tv) {
    if (!g_kept.empty()) return;
    if (!once() || g_live < kSettled || gfx::drc_shape() != 2 || gfx::drc_asleep() || gfx::rp::enabled() || !map_ready()) return;
    const std::vector<uint32_t> cams = cameras(pipeline, tv);
    uint32_t w = 0, h = 0;
    gfx::drc_physical(w, h);
    if (!w || !h || std::none_of(cams.begin(), cams.end(), boot)) return;
    const View v = whole_rows(view((float)w, (float)h));
    auto deep = [](uint32_t cam) { return ld8(ld32(cam + 0x160) + 0x28) != 0; };
    if (!v.on() || scene(v).wide < v.wide || !deep(cams[0]) || std::count_if(cams.begin(), cams.end(), deep) != 1) return;
    gx2::sync_render();
    const uint32_t p = ld32(cams[0] + 0x160);
    g_kept.emplace_back(p, 0xAC);
    widen(p, v);
    project(c, p);
    for (uint32_t flat : cams)
        if (flat != cams[0]) {
            g_kept.emplace_back(ld32(flat + 0x178) + 0x1C, 4);
            st8(ld32(flat + 0x178) + 0x1D, 0);
        }
    g_view = v;
    g_expected = 3;
}

void shape_scene() {
    if (!g_kept.empty()) shape(g_view);
}

void top(Cpu* c, uint32_t pipeline, uint32_t tv) {
    if (!g_kept.empty()) restore(c);
    if (!g_expected) return;
    gx2::sync_render();
    gfx::tv_shape(g_drawn.wide, g_drawn.up, g_drawn.down);
    if (!g_drawn.on()) return;
    static const release::Code kBind{0x0237CF98};
    shape({});
    guest_call(c, kBind, {tv});
    for (uint32_t cam : cameras(pipeline, tv))
        if (!ld8(ld32(cam + 0x160) + 0x28)) guest_call(c, ld32(ld32(cam + 0x168) + 0x24), {cam});
}

void show(Cpu* c, uint32_t pipeline, uint32_t tv) {
    const std::vector<uint32_t> cams = cameras(pipeline, tv);
    const View drawn = std::exchange(g_drawn, {});
    const bool whole = drawn.on();
    if (std::none_of(cams.begin(), cams.end(), boot)) return;
    g_begun = true;
    if (gfx::drc_shape() != 2) return;
    g_title = true;
    const uint32_t kind = !map_ready() ? title_picture::kOpening : g_opening ? title_picture::kFirst : title_picture::kLive;
    uint32_t w = 0, h = 0;
    gfx::drc_physical(w, h);
    g_skipped = gfx::drc_asleep();
    if (!w || !h || g_skipped) {
        g_next_lift = g_lift;
        g_next_icon = g_icon;
        g_next_state = g_state;
        return;
    }
    const View wanted = view((float)w, (float)h), v = whole ? drawn : once() ? whole_rows(wanted) : wanted;
    if (!v.on()) return;
    g_opening = kind == title_picture::kOpening;
    g_live = kind == title_picture::kLive ? std::min(g_live + 1, kSettled) : 0;
    draw(c, cams, tv, v, kind, whole);
    gx2::emit(gx2::OP_TITLE_SHOW, {});
    g_next_lift = v.lift();
    g_next_icon = (v.up - 1) / 2;
    g_next_state = 2;
}
}

void put_back(Cpu* c) {
    if (!g_kept.empty()) restore(c);
}

void on_swap() {
    static const bool ready = (gfx::title_picture_load(), true);
    (void)ready;
    g_lift = g_next_lift;
    g_icon = g_next_icon;
    g_state = g_next_state;
    if (!g_title) {
        g_opening = false;
        g_live = 0;
        title_texts::g_watch = false;
        if (++g_away == kSecond) g_texts = {};
    } else {
        g_away = 0;
    }
    static unsigned loads = 0;
    if (const unsigned n = ss::load_count(); n != loads) {
        loads = n;
        g_expected = 3;
    } else if (g_expected) {
        g_expected--;
    }
    g_drawn = {};
    if (g_tall) shape({});
    g_next_lift = 0;
    g_next_icon = 0;
    g_next_state = 0;
    g_title = false;
    g_unseen = std::exchange(g_skipped, false);
}

bool blank(char scene) {
    if (scene != 'B') g_begun = false;
    if (game_state::now() & game_state::kOffTv) return false;
    return !scene || scene == 'A' || (scene == 'B' && !g_begun);
}

bool drawn(char scene) {
    static const release::Data kScenes{0x100B5ED0};
    if (scene != 'B') return scene && scene != 'A';
    const uint32_t scenes = ld32(kScenes), title = ok(scenes) ? ld32(scenes + 0x4C) : 0;
    return ok(title) && ld32(title + 0x40) >= kPictureUp;
}

bool once() { return g_forced < 0 ? g_once.load() : g_forced != 0; }
void set_once(bool on) { g_once = on; }
float lift() { return g_lift; }
float icon_up() { return g_icon; }
int state() { return g_state; }
bool unseen() { return g_unseen; }
}

HLE(paintsplash, TitleDraw) {
    static const release::Code kBind{0x0237CF98};
    const uint32_t tv = arg(c, 0);
    title_view::shape_scene();
    guest_call(c, kBind, {tv});
}

HLE(paintsplash, TitleCameras) {
    const uint32_t tv = ld32(c->r[30] + 0x34);
    if (tv) title_view::begin(c, c->r[30], tv);
    c->r[8] = tv;
}

HLE(paintsplash, TitleTop) {
    static const release::Code kCopy{0x0237D174};
    const uint32_t tv = arg(c, 0);
    title_view::top(c, c->r[31], tv);
    guest_call(c, kCopy, {tv, 0, 0});
}

HLE(paintsplash, TitleView) {
    const uint32_t tv = arg(c, 0);
    title_view::show(c, c->r[31], tv);
    ret(c, ld32(tv + 0xC) + 0x3C);
}
