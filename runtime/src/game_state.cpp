#include "game_state.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>

#include "cut_top.h"
#include "drc_fade.h"
#include "drc_screen.h"
#include "fast_scene.h"
#include "one_picture.h"
#include "release.h"
#include "runtime.h"
#include "settings_button.h"

namespace game_state {
namespace {
std::atomic<uint32_t> g_now{0};
std::atomic<uint64_t> g_frames{0};
std::atomic<void (*)(uint32_t)> g_listener{nullptr};

uint32_t reported(uint32_t s) { return s & (kOffTv | kMenu | kChoosing | kCutout | kSettings | kFading | kWorldMap | kLooking | kOffTvOurs | kCutLine | kCardsLeaving | kCutTop | kFastScene | kFastHint | kFilm); }

const release::Data kField{0x100B5EEC}, kPlayers{0x100B5EF0}, kScenes{0x100B5EC8}, kBattles{0x100B5F40}, kBattleUi{0x100B5F44},
    kFieldMenu{0x100B5F6C}, kCutoutOn{0x100B5F98}, kCutoutOff{0x100B5F9C}, kSystem{0x100B5F60}, kCutouts{0x100B5F20};
constexpr uint32_t kFieldPlaying = 0x0B, kCutting = 4, kCutWaits = 2, kCutRuns = 3;
constexpr uint32_t kCourses = 40, kCourse = 84, kPieceState = 28, kPieceDone = 2, kFrom = 44, kTo = 52;
constexpr float kTurns = 42, kStartsHere = 8;

bool ok(uint32_t p, uint32_t size = 0x400) { return p >= mem::kMem2Start && p <= mem::kMem2End - size && !(p & 3); }

uint32_t follow(uint32_t p) { return ok(p) ? ld32(p) : 0; }

bool player_ready() {
    uint32_t mgr = ld32(kPlayers), p = ok(mgr) ? follow(ld32(mgr + 0x0C)) : 0;
    p = ok(p) ? ld32(p + 4) : 0;
    return ok(p, 0xD00) && !(ld32(p + 0xC58) & 4) && !ld8(p + 0xCD4) && !ld8(p + 0xCD5) && !ld8(p + 0xCC4) && !ld8(p + 0xCC5);
}

bool off_tv_ours() {
    const uint32_t system = ld32(kSystem), settings = ok(system) ? ld32(system + 0x10) : 0, live = ok(settings) ? ld32(settings) : 0;
    return ok(live) && ld8(live + 4) == one_picture::kOurs;
}

uint32_t cut_step() {
    const uint32_t scene = ld32(kCutouts), steps = ok(scene) ? ld32(scene + 4) : 0;
    const uint32_t step = ok(steps) && ld32(steps + 0x4C) == kCutting ? ld32(steps + 4 + 4 * kCutting) : 0;
    if (!ok(step, 0xC50)) return 0;
    const uint32_t at = ld32(step + 0xC);
    return at == kCutWaits || at == kCutRuns ? step : 0;
}

std::array<float, 2> piece_end(uint32_t piece, bool from) {
    const uint32_t at = piece + (from ? kFrom : kTo);
    return {(float)ldf32(at) / 1280, (float)ldf32(at + 4) / 720};
}

float pixels(std::array<float, 2> a, std::array<float, 2> b) { return std::hypot((a[0] - b[0]) * 1280, (a[1] - b[1]) * 720); }

uint32_t course_waiting() {
    const uint32_t step = cut_step();
    if (!step) return 0;
    if (const uint32_t course = follow(follow(step) + kCourse); ok(course)) return course;
    const std::array<float, 2> at{(float)ldf32(step + 0xC2C) / 1280, (float)ldf32(step + 0xC30) / 720};
    uint32_t course = follow(follow(follow(ld32(kCutouts) + kCourses)));
    for (int n = 0; ok(course) && n < 32; course = ld32(course + 4), n++) {
        const uint32_t first = follow(ld32(course + 0x1C));
        if (ld8(course + 0xC) && ok(first) && pixels(piece_end(first, true), at) < kStartsHere) return course;
    }
    return 0;
}

const char* map_id() {
    uint32_t b = ld32(kBattles), m = ok(b) ? ld32(b + 0x90) : 0, id = ok(m) ? ld32(m + 0x33C) : 0;
    return id >= mem::kMem2Start && id < mem::kMem2End - 0x40 ? (const char*)ppc_ptr(id) : "";
}
}

uint32_t read() {
    uint32_t s = 0, field = ld32(kField), menu = ld32(kFieldMenu), battle = ld32(kBattles), ui = ld32(kBattleUi), scenes = ld32(kScenes);
    if (ok(field)) {
        if (ld32(field + 0x68)) s |= kTitle;
        if (ld32(field + 0x38) == kFieldPlaying && ld32(field + 0x3C) == kFieldPlaying) s |= kPlaying;
        if ((s & kPlaying) && player_ready()) s |= ld8(field + 0x60) ? kReady | kCanLeave : kReady;
    }
    if (ok(menu) && ld32(menu)) s |= ld32(menu) == 2 ? kMenu | kMenuOpen : kMenu;
    uint32_t drawing = ok(scenes) ? ld32(scenes + 0x108) : 0;
    if (ok(drawing) && !memcmp(ppc_ptr(drawing + 0x10), "drc", 4)) s |= off_tv_ours() ? kOffTv | kOffTvOurs : kOffTv;
    if (ok(battle) && ld8(battle + 0x15)) {
        s |= kBattle;
        if (ok(ui, 0x2000) && !ld8(ui + 0x1F44) && !ld8(ui + 0x1F45)) s |= kChoosing;
        else if (ok(ui, 0x2000) && ld8(ui + 0x1F45) && ld8(ui + 0x8DB) && ld32(ui + 0x6D0) && !(ld32(ui + 0x1F34) & 0x10000)) s |= kLooking;
        else if ((s & kOffTv) && ok(ui, 0x2000) && (ld32(ui + 0x1F34) & 0x10000) && drc_screen::cards_now()) s |= kCardsLeaving;
    }
    if (ld32(kCutoutOn) & ~ld32(kCutoutOff) & 0x100) s |= kCutout;
    if ((s & kCutout) && cut_step()) s |= kCutLine;
    return s;
}

void on_swap() {
    g_frames.fetch_add(1, std::memory_order_relaxed);
    uint32_t s = read();
    if (settings_button::on_swap(s)) s |= kSettings;
    if (cut_top::next().parts & cut_top::kTop) s |= kCutTop;
    if (drc_fade::next()) s |= kFading;
    if (settings_button::scene() == 'C') s |= kWorldMap;
    if (settings_button::scene() == 'F') s |= kFilm;
    if (fast_scene::runs()) s |= kFastScene;
    else if (s & kFilm ? fast_scene::film_hints() : fast_scene::hints()) s |= kFastHint;
    uint32_t before = g_now.exchange(s, std::memory_order_relaxed);
    if (auto changed = g_listener.load(std::memory_order_relaxed); changed && reported(s) != reported(before)) changed(s);
    static const bool log = getenv("PAINTSPLASH_TRACE_GAME_STATE") != nullptr;
    if (!log) return;
    static uint32_t step = 0;
    uint32_t field = ld32(kField), at = ok(field) ? ld32(field + 0x38) : 0;
    if (s == before && at == step) return;
    step = at;
    LOG("[state]%s%s%s%s%s%s%s%s%s%s%s step %02X map %.40s", s & kTitle ? " title" : "", s & kPlaying ? " playing" : "", s & kMenuOpen ? " menu" : s & kMenu ? " menu-moving" : "",
        s & kBattle ? " battle" : "", s & kChoosing ? " choosing" : "", s & kLooking ? " looking" : s & kCardsLeaving ? " cards-leaving" : "", s & kCutout ? " cutout" : "", s & kOffTv ? " off-tv" : "",
        s & kCanLeave ? " can-leave" : s & kReady ? " ready" : "", s & kSettings ? " settings" : "", s & kFading ? " fading" : "", at, map_id());
}

void set_listener(void (*changed)(uint32_t)) { g_listener = changed; }

uint64_t frames() { return g_frames.load(std::memory_order_relaxed); }

uint32_t now() { return g_now.load(std::memory_order_relaxed); }

bool cut_start(float& x, float& y) {
    const uint32_t step = now() & kCutLine ? cut_step() : 0, xy[] = {step ? ld32(step + 0xC2C) : 0, step ? ld32(step + 0xC30) : 0};
    std::memcpy(&x, &xy[0], 4);
    std::memcpy(&y, &xy[1], 4);
    x /= 1280;
    y /= 720;
    if (!step || !(std::fabs(x - 0.5f) < 0.7f && std::fabs(y - 0.5f) < 0.7f)) return false;
    x = std::clamp(x, 0.01f, 0.99f);
    y = std::clamp(y, 0.01f, 0.99f);
    return true;
}

std::vector<float> cut_line(bool back) {
    std::vector<float> line(2);
    if (!cut_start(line[0], line[1])) return {};
    const uint32_t course = course_waiting();
    if (!course) return {};
    const uint32_t first = follow(ld32(course + 0x1C)), last = follow(ld32(course + 0x20));
    if (!ok(first) || !ok(last)) return {};
    uint32_t piece = ld32(course + 0x38);
    bool turned = piece && ld32(course + 0x3C);
    if (!piece) piece = first;
    if (back) {
        const auto start = piece_end(first, true);
        if (start != piece_end(last, false) || piece != (turned ? last : first)) return {};
        if (pixels({line[0], line[1]}, start) > kTurns) return {};
        line.insert(line.end(), start.begin(), start.end());
        turned = !turned;
        piece = turned ? last : first;
    }
    for (int n = 0; ok(piece) && n < 256; n++) {
        if (ld32(piece + kPieceState) >= kPieceDone && line.size() > 2) break;
        const auto to = piece_end(piece, turned);
        line.insert(line.end(), to.begin(), to.end());
        piece = ld32(piece + (turned ? 0 : 4));
    }
    return line;
}
}
