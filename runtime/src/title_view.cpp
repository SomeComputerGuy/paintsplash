#include "title_view.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#include "drc_cards.h"
#include "drc_shapes.h"
#include "game_state.h"
#include "gx2/gx2.h"
#include "gx2/gx2_cmd.h"
#include "level.h"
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
float g_sides = 0, g_next_lift = 0, g_next_icon = 0;
int g_next_state = 0;
constexpr uint32_t kPictureUp = 7;
bool g_title = false, g_opening = false, g_begun = false, g_skipped = false, g_unseen = false, g_tall = false;
View g_view, g_drawn, g_taller;
int g_live = 0, g_expected = 0;
constexpr int kSettled = 90;
constexpr uint32_t kProjection = 0xAC;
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

const char* name_of(uint32_t cam) {
    const uint32_t name = ld32(cam + 0x17C);
    return ok(name) ? (const char*)ppc_ptr(name) : "";
}

bool boot(uint32_t cam) { return !strcmp(name_of(cam), "boot_tv"); }

std::vector<uint32_t> models(uint32_t scene) {
    std::vector<uint32_t> out;
    for (uint32_t m = ok(scene) ? ld32(scene + 0x3C) : 0; ok(m) && out.size() < 256; m = ld32(m + 4)) out.push_back(m);
    return out;
}

const char* model_name(uint32_t model) {
    const uint32_t name = ld32(model + 0xC);
    return ok(name) ? (const char*)ppc_ptr(name) : "";
}

// the walls of these rooms end beside the 16:9 picture, with daylight behind them
bool walls_end() {
    constexpr const char* kRooms[] = {"Fld_B3_LinenRoom", "Fld_B3_Room", "Fld_B4_BaseHall", "Fld_BB_ShuffleFence", "Fld_R4_HotSpa", "Fld_RB_TowerTop", "Fld_TN_ArtGallery", "Fld_TN_CardGallery",
                                      "Fld_TN_GalleryHall", "Fld_TN_GuestHouse", "Fld_TN_Shop", "Fld_TN_SoundGallery", "Fld_TN_StoreRoom", "Fld_V3_KinopioRoom"};
    const char* const map = level::map_name();
    return map && std::any_of(std::begin(kRooms), std::end(kRooms), [&](const char* r) { return !strncmp(map, r, strlen(r)); });
}

// a camera that keeps showing just its 16:9 picture, enlarged over the whole one
View cover() { return {1 / g_taller.up, 1 / g_taller.wide, 1 / g_taller.wide}; }

// how much of the scene a camera takes in when the picture is taller: a fade still covers all of it, its circle and its pages keep their form
View taller_view(uint32_t cam) {
    if (!strcmp(name_of(cam), "paperyze_camera_tv_eft")) return cover();  // one of its effects covers just the 16:9 picture
    if (!strstr(name_of(cam), "fade") && !strstr(name_of(cam), "Fade")) return g_taller;
    View v;
    for (uint32_t m : models(ld32(cam + 0x184))) {
        const std::string name = model_name(m);
        if (name.starts_with("FadeBtl") || name.starts_with("FadeGameOver") || (name.ends_with("_Bg") && g_taller.wide == 1)) return cover();
        if (name.ends_with("_Bg")) return g_taller;
        if (name.starts_with("FadeCircle")) v = g_taller;
    }
    return v;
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

void shape(const View& v, bool lasting = false) {
    gx2::emit(gx2::OP_TITLE_SHAPE, {f32_as_u32(v.wide), f32_as_u32(v.up), f32_as_u32(v.down), lasting});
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
        projections.emplace_back(p, kProjection);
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
            gx2::sync_render();  // a camera has room for the matrices of two passes, and a third one may follow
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
uint32_t g_tv = 0;

void restore(Cpu* c) {
    if (!g_taller.on()) gx2::sync_render();
    const std::vector<Saved> kept = std::exchange(g_kept, {});
    for (const Saved& s : kept) s.restore();
    for (const Saved& s : kept)
        if (s.bytes.size() == kProjection) {
            project(c, s.at);
            s.restore();
        }
}

std::vector<uint32_t> g_flat;
uint32_t g_one_picture = 0;

// a whole page's shade in the corners of the 16:9 picture would end in a hard line
void hide_corners(uint32_t scene) {
    for (uint32_t m : models(scene)) {
        const uint32_t count = ld16(m + 0x44), shapes = ld32(m + 0x4C), seen = ld32(m + 0x80);
        if (!strstr(model_name(m), "LayoutDrc") || !ok(shapes) || !ok(seen)) continue;
        for (uint32_t i = 0; i < count; i++) {
            const uint32_t shape = ld32(shapes + i * 0x34), at = ok(shape) ? shape + 4 + ld32(shape + 4) : 0;
            const char* name = ok(at) ? (const char*)ppc_ptr(at) : "";
            if (strncmp(name, "SdwL0", 5) && strncmp(name, "SdwL1", 5) && strncmp(name, "SdwR0", 5) && strncmp(name, "SdwR1", 5)) continue;
            g_kept.emplace_back(seen + i, 1);
            st8(seen + i, 0);
        }
    }
}

void taller(Cpu* c, const std::vector<uint32_t>& cams) {
    g_flat.clear();
    for (uint32_t cam : cams) {
        const uint32_t p = ld32(cam + 0x160);
        const View v = taller_view(cam);
        if (v.wide == 1 && v.up == 1) continue;
        if (v.on() && !ld8(p + 0x28)) g_flat.push_back(ld32(cam + 0x184));
        g_kept.emplace_back(p, kProjection);
        widen(p, v);
        project(c, p);
    }
}

void begin(Cpu* c, uint32_t pipeline, uint32_t tv) {
    if (!g_kept.empty()) return;
    g_tv = tv;
    if (g_taller.on()) return taller(c, cameras(pipeline, tv));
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
    g_kept.emplace_back(p, kProjection);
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

// Off-TV Play draws the cameras of both pictures into the TV's
void begin_one(Cpu* c, uint32_t pipeline) {
    if (!g_kept.empty()) return;
    std::vector<uint32_t> cams = cameras(pipeline, ld32(pipeline + 0x34));
    const std::vector<uint32_t> pad = cameras(pipeline, ld32(pipeline + 0x38));
    std::copy_if(pad.begin(), pad.end(), std::back_inserter(cams), [](uint32_t cam) { return !drc_cards::one_picture() || strstr(name_of(cam), "fade"); });
    g_tv = g_one_picture = ld32(pipeline + 0x34);
    taller(c, cams);
    for (uint32_t scene : g_flat) hide_corners(scene);
}

void shape_scene() {
    if (!g_kept.empty() && !g_taller.on()) shape(g_view);
}

void top(Cpu* c, uint32_t pipeline, uint32_t tv) {
    if (!g_kept.empty()) restore(c);
    if (!g_expected) return;
    gx2::sync_render();
    if (gfx::tv_shape_lasts()) return;  // else a title picture recorded before the taller one was chosen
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
    if (gfx::drc_shape() != 2 || g_taller.on()) return;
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
    const bool expected = g_expected;
    if (const unsigned n = ss::load_count(); n != loads) {
        loads = n;
        g_expected = 3;
    } else if (g_expected) {
        g_expected--;
    }
    g_drawn = {};
    const bool film = game_state::now() & game_state::kFilm;  // it has no more than its 16:9 picture
    const float tall = film ? 1 : gfx::tv_taller();
    const View taller = whole_rows({film ? 1 : gfx::tv_wider(), tall, tall});
    // a title picture recorded before the change still comes after it, with a shape of its own
    if (g_tall || (expected && taller.on()) || taller.up != g_taller.up || taller.wide != g_taller.wide) shape(g_taller = taller, taller.on());
    const bool dark = taller.wide > 1 && walls_end() && !(game_state::now() & (game_state::kMenu | game_state::kBattle | game_state::kWorldMap));
    gfx::set_dark_sides(g_sides = std::clamp(g_sides + (dark ? .1f : -.1f), 0.0f, 1.0f));
    g_tall = false;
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
float taller() { return g_taller.up; }
float wider() { return g_taller.wide; }
bool shaped() { return g_taller.on(); }

bool flat(uint32_t layout) {
    return std::find(g_flat.begin(), g_flat.end(), ld32(layout + 4)) != g_flat.end();
}

// the game lets boxes, barrels and items outside a camera's region rest, also between two pictures: the region has to be the one that is shown
View region(uint32_t p, uint32_t at) {
    if (!g_taller.on() || !g_kept.empty() || !ok(at)) return {};
    const uint32_t cam = at - 0xE0;
    return ld32(cam + 0x160) == p && ld32(cam + 0x180) == g_tv ? taller_view(cam) : View{};
}

bool cut_in_picture(uint32_t cam) { return cam && ld32(cam + 0x180) == g_one_picture; }

// a part that waits outside the 16:9 picture waits outside the taller one
bool place(uint32_t matrix, float middle = 0) {
    constexpr float kEdge = 380, kOut = 400;
    const float y = ldf32(matrix + 0x1C), seen = y + middle, away = std::clamp((std::abs(seen) - kEdge) / (kOut - kEdge), 0.0f, 1.0f);
    if (away > 0) stf32(matrix + 0x1C, y + std::copysign(away * (g_taller.up - 1) * 360, seen));
    const float x = ldf32(matrix + 0x0C), aside = std::clamp((std::abs(x) - 660) / 20, 0.0f, 1.0f);
    if (aside > 0) stf32(matrix + 0x0C, x + std::copysign(aside * (g_taller.wide - 1) * 640, x));
    return away > 0 || aside > 0;
}

uint32_t g_root = 0;

void place_root(uint32_t model, uint32_t matrix) {
    const bool moved = place(matrix, strcmp(model_name(model), "BtnMenuDrc") ? 0 : -326);
    g_root = moved ? 0 : ld32(model + 0x48);
}

// the blue paper strips of a battle and the sheet under its cards reach the edge of the picture and keep their inner edge
void strip(uint32_t part, uint32_t matrix) {
    struct Strip { const char* name; float inner, height; };
    constexpr Strip kStrips[] = {{"TvTapeU", -22, 79}, {"TvTapeD", 44, 104}, {"PnlSpace", 233, 482}};
    if (!strcmp(model_name(part), "Bg"))
        for (uint32_t at = 0x00; at < 0x10; at += 4) stf32(matrix + at, ldf32(matrix + at) * g_taller.wide);
    for (const Strip& s : kStrips) {
        if (strcmp(model_name(part), s.name)) continue;
        const float more = (g_taller.up - 1) * 360 / s.height;
        for (uint32_t at = 0x10; at < 0x1C; at += 4) stf32(matrix + at, ldf32(matrix + at) * (1 + more));
        stf32(matrix + 0x1C, ldf32(matrix + 0x1C) - more * s.inner);
        for (uint32_t at = 0x00; at < 0x10; at += 4) stf32(matrix + at, ldf32(matrix + at) * g_taller.wide);
    }
}

// the coloured sheet of a level's name and the pictures on it go on to both edges, and it leaves as far as it is wide
void widen_level_card(uint32_t model) {
    constexpr const char* kLayers[] = {"Bg", "D_B", "D_M", "D_F", "U_B", "U_M", "U_F"};
    constexpr int kFirst = 18, kUnit = 10, kPicture = 255, kMiddle = 128;
    constexpr float kSlide = 1500;
    const char* const name = model_name(model);
    const auto layer = strlen(name) > 3 && name[2] == '_' ? std::find_if(std::begin(kLayers), std::end(kLayers), [&](const char* l) { return !strcmp(name + 3, l); }) : std::end(kLayers);
    if (layer == std::end(kLayers)) return;
    static constexpr auto steps = [](float wide) { return (int)std::ceil((wide - 1) * card_layout::kHalfWidth / kUnit); };
    constexpr drc_shapes::Drawing kSheet[] = {{"Frm_", [](card_layout::Scale part) {
        const int more = steps(1 / part.x);
        std::vector<card_layout::Piece> pieces;
        auto add = [&](float x, int from, int to) {
            const float right = x + (to - from) * kUnit;
            pieces.push_back({{{{x, -card_layout::kHalfHeight}, (uint8_t)from, 255}, {{right, -card_layout::kHalfHeight}, (uint8_t)to, 255}, {{right, card_layout::kHalfHeight}, (uint8_t)to, 0}, {{x, card_layout::kHalfHeight}, (uint8_t)from, 0}}});
        };
        add(-card_layout::kHalfWidth, 0, kMiddle);
        if (more) add(-card_layout::kHalfWidth - more * kUnit, kPicture - more, kPicture), add(card_layout::kHalfWidth, kMiddle, kMiddle + more);
        return pieces;
    }}};
    constexpr drc_shapes::Quad kTear[] = {{"End_", -90, 90, 1, 1}};
    const float side = (float)steps(g_taller.wide) * kUnit;
    drc_shapes::draw(model, kFirst + (int)(layer - std::begin(kLayers)), kSheet, {1 / g_taller.wide, 1});
    drc_shapes::spread(model, kTear, side);
    if (!side) return;
    const uint32_t count = ld16(model + 0x44);
    auto x = [&](uint32_t shape) { return ppc_ptr(ld32(ld32(model + 0x4C) + shape * 0x34 + 0x30) + ld8(model + 0x86) * 0x100 + 0xC); };
    float slid = 0;
    for (uint32_t i = 0; i < count; i++) {
        float at;
        memcpy(&at, x(i), 4);
        slid = std::min(slid, at);
    }
    for (uint32_t i = 0; slid < 0 && i < count; i++) {
        float at;
        memcpy(&at, x(i), 4);
        at += slid * 2 * side / kSlide;
        memcpy(x(i), &at, 4);
    }
}

// The two belts of lights of the Battle Spin go on to both edges. Every third light is dark, and the ends of a belt lie in shadow:
// so the ends move out by groups of three lights and the middle of the belt fills the room. It is cut between two lights, where its edge fits.
std::vector<card_layout::Piece> belt(card_layout::Scale part) {
    constexpr int kPicture = 255, kThree = 40, kLeft = 82, kRight = 160;
    constexpr float kUnit = 2 * card_layout::kHalfWidth / kPicture, kHalf = 40;
    const int groups = (int)std::ceil(card_layout::extra_side(part) / (kThree * kUnit));
    std::vector<card_layout::Piece> pieces;
    auto add = [&](int from, int to, int moved) {
        const float left = (from + moved * kThree) * kUnit - card_layout::kHalfWidth, right = left + (to - from) * kUnit;
        pieces.push_back({{{{left, -kHalf}, (uint8_t)from, kPicture}, {{right, -kHalf}, (uint8_t)to, kPicture}, {{right, kHalf}, (uint8_t)to, 0}, {{left, kHalf}, (uint8_t)from, 0}}});
    };
    if (!groups) {
        add(0, kPicture, 0);
        return pieces;
    }
    add(0, kLeft + kThree, -groups);
    for (int i = groups - 1; i > 0; i--) add(kLeft, kLeft + kThree, -i);
    add(kLeft, kRight + kThree, 0);
    for (int i = 1; i < groups; i++) add(kRight, kRight + kThree, i);
    add(kRight, kPicture, groups);
    return pieces;
}

void widen_belts(uint32_t model) {
    constexpr int kSlot = 25;
    constexpr drc_shapes::Drawing kBelts[] = {{"SlotFrmU__MtSlotFrmU", belt}, {"SlotFrmD__MtSlotFrmD", belt}};
    if (strcmp(drc_shapes::name(model), "SlotFrm")) return;
    const bool one_display = game_state::now() & game_state::kOffTv;
    drc_shapes::draw(model, kSlot, kBelts, {one_display ? 1 / g_taller.wide : 1, 1});
}

// The banner of a character (Mario, Princess Peach) is drawn in units of the 16:9 picture over the whole one, only its figure stands in the scene.
// Its name gets its form back, its paper and what flies over it are enlarged to cover the picture.
void shape_banner(uint32_t model) {
    constexpr const char* kCovers[] = {"Bg", "Tape", "Confett", "FlowPaper"};
    if (!g_taller.on() || strncmp(drc_shapes::name(model), "Eyecatch", 8)) return;
    const float cover = std::max(g_taller.wide, g_taller.up);
    const uint32_t count = ld16(model + 0x44), shapes = ld32(model + 0x4C);
    for (uint32_t i = 0; i < count; i++) {
        const uint32_t at = shapes + i * 0x34, shape = ld32(at), matrix = ld32(at + 0x30);
        if (!ok(shape) || !ok(matrix)) continue;
        const char* const name = (const char*)ppc_ptr(shape + 4 + ld32(shape + 4));
        const float size = std::any_of(std::begin(kCovers), std::end(kCovers), [&](const char* c) { return !strncmp(name, c, strlen(c)); }) ? cover : 1;
        float rows[8];
        void* const to = ppc_ptr(matrix + ld8(model + 0x86) * 0x100);
        memcpy(rows, to, sizeof rows);
        for (int k = 0; k < 8; k++) rows[k] *= size / (k < 4 ? g_taller.wide : g_taller.up);
        memcpy(to, rows, sizeof rows);
    }
}

// The picture of the title that stands until its scene is there has the logo in it and is the middle of that scene point for point:
// so it keeps its size, and its outermost strips, sky at the sides, are mirrored and stretched to the edges.
// The cloud that the left edge cuts ends a little beyond it: there its other end is mirrored too, but squeezed, and clear sky follows.
std::vector<card_layout::Piece> boot_picture(card_layout::Scale part) {
    constexpr int kPicture = 255, kLeft = 17, kRight = 7, kTop = 6, kBottom = 4;  // up to the grass, a cloud, the logo and the pipe
    constexpr int kCloud = 36, kClear = 39, kClouds = 85, kNoClouds = 120, kShort = 5;
    constexpr float kCloudEnd = 45;
    constexpr float kX = card_layout::kHalfWidth, kY = card_layout::kHalfHeight, kPast = 1;
    const float side = part.x < 1 ? card_layout::extra_side(part) + kPast : 0, more = part.y < 1 ? kY * (1 / part.y - 1) + kPast : 0;
    std::vector<card_layout::Piece> pieces;
    auto add = [&](float x0, float x1, float y0, float y1, int u0, int u1, int v0, int v1) {
        pieces.push_back({{{{x0, y0}, (uint8_t)u0, (uint8_t)v0}, {{x1, y0}, (uint8_t)u1, (uint8_t)v0}, {{x1, y1}, (uint8_t)u1, (uint8_t)v1}, {{x0, y1}, (uint8_t)u0, (uint8_t)v1}}});
    };
    // where two pieces meet, the last step is left out: at the very edge the texture's filter takes in the opposite one
    const int u = side > 0, v = more > 0;
    const float x = kX - u * 2 * kX / kPicture, y = kY - v * 2 * kY / kPicture;
    add(-x, x, -y, y, u, kPicture - u, kPicture - v, v);
    if (u) {
        add(x, kX + side, -kY, kY, kPicture - u, kPicture - kRight, kPicture, 0);
        const struct { int v, end, edge; } rows[] = {{0, kCloud, kClear}, {kClouds, kCloud, kClear}, {kNoClouds, kShort, kLeft}, {kPicture, kShort, kLeft}};
        const float end = -kX - std::min(kCloudEnd, side / 2), edge = -kX - side;
        for (int i = 0; i < 3; i++) {
            const auto &above = rows[i], &below = rows[i + 1];
            auto corner = [&](float at, int picture, int row) { return card_layout::Corner{{at, kY - row * 2 * kY / kPicture}, (uint8_t)picture, (uint8_t)row}; };
            pieces.push_back({corner(end, below.end, below.v), corner(-x, u, below.v), corner(-x, u, above.v), corner(end, above.end, above.v)});
            pieces.push_back({corner(edge, below.edge, below.v), corner(end, below.end, below.v), corner(end, above.end, above.v), corner(edge, above.edge, above.v)});
        }
    }
    if (v) add(-kX, kX, -kY - more, -y, 0, kPicture, kPicture - kBottom, kPicture - v), add(-kX, kX, y, kY + more, 0, kPicture, v, kTop);
    return pieces;
}

void widen_boot_picture(uint32_t model) {
    constexpr int kSlot = 27;
    constexpr drc_shapes::Drawing kPictures[] = {{"Bg__MtBg", boot_picture, true}, {"Bg_color__Mt_BgColor", boot_picture, true}};
    if (!strcmp(drc_shapes::name(model), "BootBg")) drc_shapes::draw(model, kSlot, kPictures, {1 / g_taller.wide, 1 / g_taller.up});
}

void place_part(uint32_t part, uint32_t matrix) {
    if (g_root && ld32(ld32(part + 0xC) + 0x74) == g_root) place(matrix);
    strip(ld32(part + 0x10), matrix);
}
}

// the hooks below do only what the game does unless the picture is taller

HLE(paintsplash, CameraRegion) {
    c->f[2].ps0 = c->f[2].ps1 = ldf32(c->r[1] + 0xC);
    const title_view::View v = title_view::region(c->r[31], c->r[3]);
    if (!v.on()) return;
    c->f[1].ps0 *= v.up;
    c->f[2].ps0 *= v.down;
    c->f[3].ps0 *= v.wide;
    c->f[4].ps0 *= v.wide;
}

// the line of a cutout is drawn in points of the 16:9 picture
HLE(paintsplash, CutLineBegin) {
    const uint32_t line = c->r[3] = c->r[31];
    if (!title_view::shaped()) return;
    const uint32_t size = ld32(line + 0x28);
    if (!size || !title_view::cut_in_picture(c->r[30])) return;
    const float w = ldf32(size + 0xB0), h = ldf32(size + 0xB4), part = h / title_view::taller(), middle = w / title_view::wider();
    gx2::set_viewport((w - middle) / 2, (h - part) / 2, middle, part, 0, 1);
}

HLE(paintsplash, CutLineEnd) {
    const uint32_t line = c->r[3] = c->r[31];
    if (!title_view::shaped()) return;
    const uint32_t size = ld32(line + 0x28);
    if (size && title_view::cut_in_picture(c->r[30])) gx2::set_viewport(0, 0, ldf32(size + 0xB0), ldf32(size + 0xB4), 0, 1);
}

// the sheets with the picture of the scene are as tall as that picture
static void cut_sheet(uint32_t part, float size) {
    stf32(part + 0x238, size);
    if (!title_view::shaped()) return;
    static const release::Data kCutout{0x100B5F20};
    const uint32_t cutout = ld32(kCutout);
    if (title_view::ok(cutout) && (part == ld32(cutout + 0x50) || part == ld32(cutout + 0x54) || part == ld32(cutout + 0x58))) {
        stf32(part + 0x234, size * title_view::wider());
        stf32(part + 0x238, size * title_view::taller());
    }
}

HLE(paintsplash, CutSheet) { cut_sheet(c->r[31], (float)c->f[0].ps0); }
HLE(paintsplash, CutSheetFit) { cut_sheet(c->r[30], (float)c->f[9].ps0); }

HLE(paintsplash, SheetPlace) {
    c->r[4] = ld8(c->r[31] + 0x86);
    title_view::widen_level_card(c->r[31]);
    title_view::shape_banner(c->r[31]);
    title_view::widen_boot_picture(c->r[31]);
    title_view::widen_belts(c->r[31]);
}

HLE(paintsplash, LayoutPlace) {
    c->r[8] = ld32(c->r[3] + 0x74);
    if (title_view::shaped() && title_view::flat(c->r[29])) title_view::place_root(c->r[3], c->r[1] + 0x40);
}

HLE(paintsplash, LayoutPartPlace) {
    c->r[7] = 3;
    if (title_view::shaped() && title_view::flat(c->r[29])) title_view::place_part(c->r[30], c->r[1] + 0x10);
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

HLE(paintsplash, OnePictureCameras) {
    const uint32_t pipeline = c->r[29], mode = ld32(pipeline + 0x60);
    if (title_view::shaped() && mode == 2) title_view::begin_one(c, pipeline);
    c->r[0] = mode;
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
