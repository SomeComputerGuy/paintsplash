// A small bar under each enemy in battle: how much HP it has left. The bar is the game's own paint meter, laid on its side.
#include "hp_bars.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "game_state.h"
#include "native_rate.h"
#include "release.h"
#include "runtime.h"
#include "savestate.h"

namespace hp_bars {
namespace {
constexpr uint32_t kUnits = 0x84, kScreen = 0x7C, kCamera = 0x24, kFirstEnemy = 0x18 + 4 * 3, kEnemyPlaces = 24;
constexpr uint32_t kX = 0xD4, kY = 0xD8, kZ = 0xDC, kMostHp = 0x1E4, kHp = 0x1EC, kFlags = 0x204, kGone = 0x4009, kHidden = 0x80, kParts = 0x2BB4, kPartCount = 0x3414, kMostParts = 64, kPartData = 0x2BCC, kPaint = 0x309C, kPainted = 0x30B0, kBlackPaint = 0x28D0 + 3 * 0x12, kNotAnEnemy = 0x10000000, kNamed = 0x2B6B, kTeam = 0x3408, kEnemies = 2, kUnitSize = 0x3500;
constexpr uint32_t kTvLayer = 0x188, kTvLayout = 0x190, kFirstWindow = 0x18;
constexpr uint32_t kLayoutSize = 0x100, kFile = 8, kModel = 0x10, kBars = 12;
constexpr uint32_t kLayouts = mem::kFixedStart + 0xF300, kNames = kLayouts + kBars * kLayoutSize, kFull = kNames + 0x40, kSpent = kNames + 0x60;
constexpr uint32_t kPlayer = 0x78, kSlots = 0x100, kMove = 0xE8, kFrames = 8, kMoveName = 8, kPosition = 0xA8, kTurned = 0xB4, kScale = 0xC0;
constexpr double kLong = 0.8, kThick = 0.42, kBelow = 16, kQuarter = -1.57079632679;
constexpr int kStepsToAppear = 8;  // of a thirtieth of a second: some enemies are there for a moment only, their bar would flash
constexpr int kStepsToFollow = 8;  // of a thirtieth of a second, for a whole bar

const release::Data kUi{0x100B5F44}, kBattles{0x100B5F40}, kTalk{0x100B5F7C};
const release::Code kObject{0x02414A40}, kOnScreen{0x02362354}, kTalkBusy{0x025E6508}, kWindow{0x025E4910}, kWindowBusy{0x025E60D8};
const release::Code kConstruct{0x0262F7E8}, kSetFile{0x0262FC28}, kBegin{0x026300E0}, kReady{0x02630134}, kFinish{0x026303B4}, kFree{0x0262F958}, kShow{0x0263198C}, kHide{0x02631A74}, kPlace{0x02630AE4};
const release::Code kHasMove{0x023584C0}, kStartMove{0x0235846C}, kSetSpeed{0x02358538}, kSetFrame{0x02353C40};

struct Bar {
    uint32_t unit = 0;
    double shown = 0;
    int waited = 0;
    bool visible = false;
};

std::atomic<bool> g_on{false};
std::array<Bar, kBars> g_bars;
unsigned g_loads = 0;

bool ok(uint32_t p, uint32_t size = 4) { return p >= mem::kMem2Start && p <= mem::kMem2End - size && !(p & 3); }
uint32_t layout(uint32_t i) { return kLayouts + i * kLayoutSize; }
bool loaded(uint32_t i) { return ld32(layout(i) + kFile); }
bool ready(uint32_t i) { return ld32(layout(i) + kModel); }

uint32_t part(uint32_t unit, uint32_t i) {
    const uint32_t place = ld32(unit + kParts + 4 * i), at = ok(place) ? ld32(place) : 0;
    return ok(at, kUnitSize) ? at : 0;
}

// The game hides an enemy whole or part by part
bool hidden(uint32_t unit) {
    if (ld32(unit + kFlags) & kHidden) return true;
    const uint32_t count = std::min(ld32(unit + kPartCount), kMostParts);
    for (uint32_t i = 0; i < count; i++)
        if (const uint32_t p = part(unit, i); p && !(ld32(p + kFlags) & kHidden)) return false;
    return count;
}

// Roy in his black paint: to find him is what that part of the fight is about. He is painted some seconds before that part begins.
bool in_the_dark(uint32_t unit) {
    if (ld8(unit + kBlackPaint)) return true;
    const uint32_t body = part(unit, 0), data = body ? ld32(body + kPartData) : 0, name = ok(data) ? ld32(data) : 0;
    if (name < mem::kMem2Start || name >= mem::kMem2End - 16 || strncmp((const char*)ppc_ptr(name), "PD_ROY", 6)) return false;
    return ld8(body + kPainted) && ldf32(body + kPaint) + ldf32(body + kPaint + 4) + ldf32(body + kPaint + 8) == 0 && ldf32(body + kPaint + 12) > 0.9;
}

bool wants_bar(uint32_t unit) {
    return ok(unit, kUnitSize) && ld32(unit + kTeam) == kEnemies && !(ld32(unit + kFlags) & (kGone | kNotAnEnemy)) && !hidden(unit) && !in_the_dark(unit) && ld8(unit + kNamed) && ldf32(unit + kHp) > 0 && ldf32(unit + kMostHp) > 0;
}

void load(Cpu* c, uint32_t ui, uint32_t at) {
    mem::write_cstr(kNames, "Graphics/UI/Cmn/PaintMeter.bfres", kFull - kNames);
    mem::write_cstr(kFull, "BarOnReduce", kSpent - kFull);
    mem::write_cstr(kSpent, "BarOffReduce", 32);
    memset(ppc_ptr(at), 0, kLayoutSize);
    guest_call(c, kConstruct, {at});
    guest_call(c, kSetFile, {at, ld32(ui + kTvLayer), ld32(ui + kTvLayout + 4), kNames});
    guest_call(c, kBegin, {at});
}

// Both moves run from a full to an empty meter: their picture is chosen by hand
void set_level(Cpu* c, uint32_t player, uint32_t slot, double level) {
    const uint32_t place = ld32(player) + slot * kSlots, move = ld32(place + kMove);
    if (!ok(move, 16)) return;
    c->f[1].ps0 = c->f[1].ps1 = (1 - level) * ldf32(move + kFrames);
    guest_call(c, kSetFrame, {place});
}

bool finish(Cpu* c, uint32_t at) {
    if (!guest_call(c, kReady, {at})) return false;
    guest_call(c, kFinish, {at});
    const uint32_t model = guest_call(c, kObject, {at + kModel}), player = ok(model, 0x100) ? ld32(model + kPlayer) : 0;
    if (!ok(player)) return false;
    uint32_t slot = 0;
    for (const uint32_t name : {kFull, kSpent}) {
        if (guest_call(c, kHasMove, {player, 0, name, 0})) guest_call(c, kStartMove, {player, 0, name, slot});
        c->f[1].ps0 = c->f[1].ps1 = 0;
        guest_call(c, kSetSpeed, {player, slot++});
    }
    guest_call(c, kHide, {at});
    return true;
}

// false: the enemy is not on the picture
bool draw(Cpu* c, uint32_t at, uint32_t camera, Bar& bar) {
    static const uint32_t from = mem::host_alloc(16), to = mem::host_alloc(16);
    const uint32_t unit = bar.unit, model = guest_call(c, kObject, {at + kModel}), player = ok(model, 0x100) ? ld32(model + kPlayer) : 0;
    if (!ok(player) || !ok(ld32(player), 2 * kSlots)) return false;
    for (const uint32_t axis : {kX, kY, kZ}) stf32(from + axis - kX, ldf32(unit + axis));
    const double edge = bar.visible ? 1 : 0.95;  // apart, so that a bar never blinks
    if (!guest_call(c, kOnScreen, {camera, to, from}) || std::abs(ldf32(to)) > edge || std::abs(ldf32(to + 4)) > edge) return false;
    const double level = std::clamp(ldf32(unit + kHp) / ldf32(unit + kMostHp), 0.0, 1.0), step = 1.0 / native_rate::pictures(kStepsToFollow);
    bar.shown = bar.shown < level ? std::min(level, bar.shown + step) : std::max(level, bar.shown - step);
    set_level(c, player, 0, bar.shown);
    set_level(c, player, 1, 0);
    stf32(model + kPosition, ldf32(to) * 640);
    stf32(model + kPosition + 4, std::max(ldf32(to + 4) * 360 - kBelow, -290.0));
    stf32(model + kPosition + 8, 0);
    stf32(model + kTurned, 0), stf32(model + kTurned + 4, 0), stf32(model + kTurned + 8, kQuarter);
    stf32(model + kScale, kThick), stf32(model + kScale + 4, kLong), stf32(model + kScale + 8, 1);
    return true;
}

// As the game's own scripts ask: the windows in the list (bosses open such), or window 0, which is not in it (Huey)
bool talks(Cpu* c) {
    static const uint32_t handle = mem::host_alloc(16, 4);
    const uint32_t talk = ld32(kTalk), first = ok(talk, 0x100) ? ld32(talk + kFirstWindow) : 0;
    if (!ok(talk, 0x100)) return false;
    if (guest_call(c, kTalkBusy, {talk})) return true;
    if (!ok(first, 8) || !ld32(first + 4)) return false;
    guest_call(c, kWindow, {handle, talk, 0});
    return guest_call(c, kObject, {handle}) && guest_call(c, kWindowBusy, {talk, handle});
}

// Scripts put the game's own battle display away for scenes, such as those of the big Things
bool put_away(Cpu* c, uint32_t ui) {
    const uint32_t model = guest_call(c, kObject, {ui + kTvLayout + kModel}), player = ok(model, 0x100) ? ld32(model + kPlayer) : 0, slot = ok(player) ? ld32(player) : 0;
    return ok(slot, kSlots) && !strcmp((const char*)ppc_ptr(slot + kMoveName), "RobjOut");
}
}

std::string patch() {
    char text[160];
    snprintf(text, sizeof text, "[HpBars]\nmoduleMatches = 0x7467d6cf, 0xca6b9a52\n0x%08X = bla import.hp_bars.TvLaidOut\n", release::code(0x02184CD4));
    return text;
}

void enable(bool on) { g_on = on; }

namespace {
void update(Cpu* c) {
    using namespace game_state;
    if (const unsigned n = ss::load_count(); n != g_loads) {
        g_loads = n;
        for (uint32_t i = 0; i < kBars; i++)
            if (loaded(i) && ready(i)) guest_call(c, kHide, {layout(i)});
        g_bars = {};
    }
    const uint32_t state = now(), ui = ld32(kUi), battle = ld32(kBattles);
    const bool on = g_on.load(std::memory_order_relaxed);
    if (!(state & kBattle) || !ok(ui, 0x2000) || !ok(battle, 0x100) || (!on && !loaded(0))) return;
    const uint32_t units = ld32(battle + kUnits), screen = ld32(battle + kScreen), camera = ok(screen, 0x40) ? ld32(screen + kCamera) : 0;
    const bool seen = on && ok(camera) && !(state & (kFading | kMenu)) && !put_away(c, ui) && !talks(c);
    std::array<uint32_t, kBars> wanted{};
    uint32_t count = 0;
    for (uint32_t i = 0; i < kEnemyPlaces && count < kBars && on && ok(units, 0x100); i++) {
        const uint32_t place = ld32(units + kFirstEnemy + 4 * i), unit = ok(place) ? ld32(place) : 0;
        if (wants_bar(unit)) wanted[count++] = unit;
    }
    const std::array<Bar, kBars> before = g_bars;
    for (uint32_t i = 0; i < kBars; i++) {
        Bar& bar = g_bars[i];
        const uint32_t at = layout(i), unit = wanted[i];
        if (!loaded(i)) {
            bar = {};
            if (unit && ok(ld32(ui + kTvLayer)) && ok(ld32(ui + kTvLayout + 4))) load(c, ui, at);
            continue;
        }
        if (!ready(i) && !finish(c, at)) continue;
        if (unit != bar.unit) {
            const auto was = std::find_if(before.begin(), before.end(), [&](const Bar& b) { return b.unit == unit; });
            const bool known = unit && was != before.end();
            bar.unit = unit;
            bar.shown = known ? was->shown : unit ? std::clamp(ldf32(unit + kHp) / ldf32(unit + kMostHp), 0.0, 1.0) : 0;
            bar.waited = known ? was->waited : 0;
        }
        bar.waited = unit && seen ? std::min(bar.waited + 1, native_rate::pictures(kStepsToAppear)) : 0;
        const bool visible = bar.waited == native_rate::pictures(kStepsToAppear) && draw(c, at, camera, bar);
        if (visible != bar.visible) guest_call(c, visible ? kShow : kHide, {at});
        bar.visible = visible;
        if (visible) guest_call(c, kPlace, {at});
    }
}
}

void battle_ends(Cpu* c) {
    for (uint32_t i = 0; i < kBars; i++)
        if (loaded(i)) guest_call(c, kFree, {layout(i)});
    memset(ppc_ptr(kLayouts), 0, kBars * kLayoutSize);
    g_bars = {};
}

HLE(hp_bars, TvLaidOut) {
    guest_call(c, kPlace, {c->r[3]});
    update(c);
}
}
