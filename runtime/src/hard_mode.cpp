#include "hard_mode.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>
#include <utility>

#include "cheats.h"
#include "game_state.h"
#include "real60.h"
#include "release.h"
#include "runtime.h"
#include "savestate.h"
#include "script_name.h"

namespace hard_mode {
namespace {
constexpr uint32_t kUnits = 0x84, kFirstPlace = 0x18, kPlaces = 27, kResultLost = 2, kPhases = 0x90, kTurn = 0x930, kEvent = 0x354, kScreen = 0x7C, kCamera = 0x24;
constexpr uint32_t kClock = 0x164, kAttack = 0x3B0, kHp = 0x1EC, kMostHp = 0x1E4, kFlags = 0x204, kDead = 1, kActor = 0x2D44, kTeam = 0x3408, kEnemies = 2;
constexpr uint32_t kX = 0xD4, kY = 0xD8, kZ = 0xDC, kTall = 0x118;
constexpr uint32_t kTargets = 0x128, kTargetSize = 0x98, kTargetUnit = 0x10;
constexpr uint32_t kPouchHp = 244, kPouchMostHp = 248, kPouchCoins = 252, kPouchSize = 2520, kCourse = 4, kPortPrisma = 0x544E /* TN */;
constexpr uint32_t kTouched = 0, kAmbushed = 3;
constexpr uint32_t kLayout = mem::kFixedStart + 0xF000, kLayoutSize = 0x100, kModel = kLayout + 0x10, kNames = kLayout + kLayoutSize, kHeldScript = kNames + 0x100, kTvLayer = 0x188, kTvLayout = 0x190;
constexpr uint32_t kRunning = 0x10, kHolders = 0x38;  // of a script
constexpr uint32_t kFieldPlaying = 0x0B, kHolds = 0xC58, kHeld = 8, kLetGo = 0x10;

constexpr double kFaster = 1.4, kStill = 0.06;
constexpr int kSwing = 4, kWaitLeast = 15, kWaitMost = 27, kAttackBegins = 6;  // steps of a thirtieth of a second
constexpr int kFeintOneIn = 3, kUnblockableOneIn = 5, kAmbushOneIn = 3, kLosesOneIn = 4;
constexpr double kEnoughHp = 0.2, kDrainSeconds = 500, kDrainPerTurn = 0.04;

const release::Data kBattles{0x100B5F40}, kUi{0x100B5F44}, kPouch{0x100B5F54}, kField{0x100B5EEC}, kPlayers{0x100B5EF0}, kScripts{0x100B5F3C}, kAlign{0x10092A74};
const release::Code kObject{0x02414A40}, kUnitOf{0x021348B0}, kAttacks{0x021B362C}, kNowRunning{0x0211CF98}, kOnScreen{0x02362354};
const release::Code kConstruct{0x0262F7E8}, kSetFile{0x0262FC28}, kBegin{0x026300E0}, kReady{0x02630134}, kFinish{0x026303B4}, kFree{0x0262F958}, kShow{0x0263198C}, kHide{0x02631A74}, kPlace{0x02630AE4}, kSetText{0x02633A30}, kSetMaterial{0x025303A0};

std::atomic<bool> g_challenges{false}, g_cheats{false}, g_faster{false}, g_feints{false}, g_unblockable{false}, g_ambushes{false}, g_defeat{false}, g_drain{false}, g_one_hit{false};

enum class Kind { Plain, Feint, Unblockable };
struct Strike {
    uint32_t unit = 0;
    Kind kind = Kind::Plain;
    int steps = 0, waits_from = 0, waits_until = 0;
    uint32_t script = 0;
};
Strike g_strike;
bool g_lost = false, g_shown = false;
unsigned g_loads = 0;
int g_drained = 0;
uint32_t g_turn = 0, g_text = 0;

bool challenge(const std::atomic<bool>& flag) { return g_challenges.load(std::memory_order_relaxed) && flag.load(std::memory_order_relaxed); }
bool ok(uint32_t p, uint32_t size = 4) { return p >= mem::kMem2Start && p <= mem::kMem2End - size && !(p & 3); }
bool ok_unit(uint32_t unit) { return ok(unit, 0x3500); }
bool enemy(uint32_t unit) { return ok_unit(unit) && ld32(unit + kTeam) == kEnemies; }

int one_of(int from, int to) {
    static std::minstd_rand numbers{std::random_device{}()};
    return std::uniform_int_distribution(from, to)(numbers);
}
bool one_in(int n) { return one_of(1, n) == 1; }

// Huey's lessons count on the enemy they describe, and the ships of Larry and Ludwig strike in time with their own scripts
bool keeps_its_time(uint32_t unit) {
    const uint32_t battle = ld32(kBattles), phases = ok(battle, 0x100) ? ld32(battle + kPhases) : 0, event = ok(phases, 0x1000) ? ld32(phases + kEvent) : 0;
    if (event && mem::read_cstr(event).starts_with("btl/event/as_btl_event_tn_")) return true;
    const uint32_t actor = ld32(unit + kActor);
    const std::string name = actor ? mem::read_cstr(actor) : "";
    return name.starts_with("LAR") || name.starts_with("LDW");
}

bool strikes_on() { return challenge(g_faster) || challenge(g_feints) || challenge(g_unblockable); }

// The way the game itself holds a script; the address lies in the game's memory because a save state may be made meanwhile
void let_go() {
    const uint32_t script = ld32(kHeldScript);
    st32(kHeldScript, 0);
    if (ok(script, 0x80) && ld32(script + kRunning) == 1 && ld32(script + kHolders)) st32(script + kHolders, ld32(script + kHolders) - 1);
}

void hold(uint32_t script) {
    if (ld32(kHeldScript) || !ok(script, 0x80) || ld32(script + kRunning) != 1) return;
    st32(script + kHolders, ld32(script + kHolders) + 1);
    st32(kHeldScript, script);
}

void forget_old_states() {
    if (const unsigned n = ss::load_count(); n != g_loads) {
        g_loads = n, g_strike = {}, g_shown = true, g_lost = false;
        let_go();
    }
}

double pace(Cpu* c, uint32_t unit) {
    Strike& s = g_strike;
    if (unit == s.unit) {
        GuestVolatileGuard guard(c);
        s.steps++;
        const bool waits = s.waits_from && s.steps >= s.waits_from && s.steps < s.waits_until;
        if (waits) {
            hold(s.script);
            return kStill;
        }
        let_go();
        if (s.steps > real60::pictures(kAttackBegins) && !guest_call(c, kAttacks, {unit})) s = {};
    }
    return s.unit && challenge(g_faster) && enemy(unit) ? kFaster : 1;
}

bool loaded() { return ld32(kLayout + 8); }
bool ready() { return ld32(kModel); }
uint32_t name(uint32_t i) { return kNames + 48 * i; }

void load_mark(Cpu* c, uint32_t ui) {
    mem::write_cstr(name(0), "Graphics/UI/Btl/TxtPnlSet.bfres", 48);
    mem::write_cstr(name(1), "pTxtSdw", 48);
    mem::write_cstr(name(2), "pTxt", 48);
    mem::write_cstr(name(3), "btlBtn_04", 48);
    memset(ppc_ptr(kLayout), 0, kLayoutSize);
    guest_call(c, kConstruct, {kLayout});
    guest_call(c, kSetFile, {kLayout, ld32(ui + kTvLayer), ld32(ui + kTvLayout + 4), name(0)});
    guest_call(c, kBegin, {kLayout});
}

void write_mark(Cpu* c) {
    static const uint32_t text = mem::host_alloc(8);
    st16(text, u'!');
    st16(text + 2, 0);
    g_text = text;
    for (uint32_t part : {1, 2}) {
        c->f[1].ps0 = c->f[1].ps1 = 0;
        guest_call(c, kSetText, {kLayout, 0, name(part), name(3), ld32(kAlign), 1, 0, ~0u});
    }
    const uint32_t model = guest_call(c, kObject, {kModel}), methods = ok(model, 0x100) ? ld32(model + 0x24) : 0, shape = ok(methods, 0x100) ? guest_call(c, ld32(methods + 0x84), {model}) : 0;
    if (!ok(shape, 0x40) || !ld16(shape + 0x16)) return;
    mem::write_cstr(name(4), "diffuse", 48);
    const uint32_t red = name(4) + 16;
    stf32(red, 0.85), stf32(red + 4, 0), stf32(red + 8, 0.01);
    guest_call(c, kSetMaterial, {ld32(shape + 0x20), name(4), red});  // the first material is the letters, the second their rim
}

void show_mark(Cpu* c) {
    const uint32_t ui = ld32(kUi), battle = ld32(kBattles);
    const bool wanted = g_strike.unit && g_strike.kind == Kind::Unblockable;
    if (!ok(ui, 0x2000) || !ok(battle, 0x100)) return;
    if (!loaded()) {
        if (challenge(g_unblockable) && ok(ld32(ui + kTvLayer)) && ok(ld32(ui + kTvLayout + 4))) load_mark(c, ui);
        return;
    }
    if (!ready()) {
        if (!guest_call(c, kReady, {kLayout})) return;
        guest_call(c, kFinish, {kLayout});
        g_shown = true;
    }
    if (!wanted) {
        if (std::exchange(g_shown, false)) guest_call(c, kHide, {kLayout});
    } else {
        static const uint32_t from = mem::host_alloc(16), to = mem::host_alloc(16);
        const uint32_t unit = g_strike.unit, screen = ld32(battle + kScreen), camera = ok(screen, 0x40) ? ld32(screen + kCamera) : 0, model = guest_call(c, kObject, {kModel});
        if (!ok(camera) || !ok(model, 0x100)) return;
        if (!g_shown) write_mark(c);
        stf32(from, ldf32(unit + kX));
        stf32(from + 4, ldf32(unit + kY) + std::max(ldf32(unit + kTall), 1.0));
        stf32(from + 8, ldf32(unit + kZ));
        guest_call(c, kOnScreen, {camera, to, from});
        const double grows = 3 + 1.5 * std::max(0.0, 1 - g_strike.steps / (double)real60::pictures(8));
        stf32(model + 0xA8, std::clamp(ldf32(to), -0.95, 0.95) * 640);
        stf32(model + 0xAC, std::clamp(ldf32(to + 4), -0.8, 0.75) * 360 + 20 + 14 * grows);
        stf32(model + 0xB0, 0);
        for (uint32_t at : {0xC0, 0xC4, 0xC8}) stf32(model + at, grows);
        if (!std::exchange(g_shown, true)) guest_call(c, kShow, {kLayout});
    }
    guest_call(c, kPlace, {kLayout});
}

void lose_hp(uint32_t pouch, int amount) {
    const int hp = (int)ld32(pouch + kPouchHp);
    if (hp > 1) st32(pouch + kPouchHp, std::max(1, hp - amount));
}

bool walks_in_level(uint32_t pouch) {
    using namespace game_state;
    const uint32_t state = now(), field = ld32(kField);
    if (!(state & kPlaying) || state & (kTitle | kMenu | kMenuOpen | kBattle | kCutout | kSettings | kFading | kWorldMap | kFilm)) return false;
    if (ld16(pouch + kCourse) == kPortPrisma || !ok(field, 0x40) || ld32(field + 0x38) != kFieldPlaying || ld32(field + 0x3C) != kFieldPlaying) return false;
    const uint32_t players = ld32(kPlayers), list = ok(players, 0x10) ? ld32(players + 0xC) : 0, first = ok(list) ? ld32(list) : 0, mario = ok(first, 8) ? ld32(first + 4) : 0;
    return ok(mario, kHolds + 4) && (ld32(mario + kHolds) & (kHeld | kLetGo)) != kHeld;
}

void drain_in_battle(uint32_t pouch) {
    const uint32_t battle = ld32(kBattles), phases = ok(battle, 0x100) ? ld32(battle + kPhases) : 0, unit = cheats::mario_unit();
    if (!ok(phases, 0x1000) || !ok_unit(unit)) return;
    const uint32_t turn = ld32(phases + kTurn), before = std::exchange(g_turn, turn);
    if (turn != before + 1 || turn < 2 || keeps_its_time(unit)) return;
    const int amount = std::max(1, (int)std::lround(kDrainPerTurn * ld32(pouch + kPouchMostHp)));
    if (const double hp = ldf32(unit + kHp); hp > 1) stf32(unit + kHp, std::max(1.0, hp - amount));
    lose_hp(pouch, amount);
}
}

std::string patch() {
    static constexpr struct {
        uint32_t at;
        const char* to;
    } kHooks[] = {{0x021AE4E0, "UnitClock"}, {0x024F97B4, "EnemyAims"}, {0x0213F974, "EnemyStrikes"}, {0x02567C90, "EnemyMeets"}, {0x022B4138, "BattleLost"}, {0x0245719C, "SaveKept"}};
    std::string text = "[HardMode]\nmoduleMatches = 0x7467d6cf, 0xca6b9a52\n.origin = codecave\n_SaveKept:\nmflr r9\nbl import.hard_mode.SaveKept\nmtlr r9\nmflr r0\n";
    char line[96];
    snprintf(line, sizeof line, "b 0x%08X\n", release::code(0x024571A0));
    text += line;
    for (const auto& h : kHooks) {
        if (h.at == 0x0245719C) snprintf(line, sizeof line, "0x%08X = b _SaveKept\n", release::code(h.at));
        else snprintf(line, sizeof line, "0x%08X = bla import.hard_mode.%s\n", release::code(h.at), h.to);
        text += line;
    }
    return text;
}

bool set_option(std::string_view name, int value) {
    static constexpr struct {
        std::string_view name;
        std::atomic<bool>* flag;
    } kOptions[] = {{"challenge_faster", &g_faster}, {"challenge_feints", &g_feints}, {"challenge_unblockable", &g_unblockable}, {"challenge_ambushes", &g_ambushes},
                    {"challenge_defeat_coins", &g_defeat}, {"challenge_hp_drain", &g_drain}, {"cheat_one_hit", &g_one_hit}};
    if (name == "challenges") g_challenges = value != 0;
    if (name == "cheats") g_cheats = value != 0;
    for (const auto& o : kOptions)
        if (o.name == name) {
            *o.flag = value != 0;
            return true;
        }
    return false;
}

void on_swap() {
    forget_old_states();
    const uint32_t pouch = ld32(kPouch);
    if (!challenge(g_drain) || cheats::keeps_hp() || !ok(pouch, kPouchSize)) return;
    if (game_state::now() & game_state::kBattle) return drain_in_battle(pouch);
    g_turn = 0;
    if (!walks_in_level(pouch)) return;
    const int most = std::max(1, (int)ld32(pouch + kPouchMostHp));
    if (++g_drained < real60::pictures((int)(30 * kDrainSeconds / most))) return;
    g_drained = 0;
    lose_hp(pouch, 1);
}

bool cannot_be_blocked(uint32_t target) { return g_strike.unit && g_strike.kind == Kind::Unblockable && target == cheats::mario_unit(); }

double damage(uint32_t attacker, uint32_t target, double amount) {
    if (!ok_unit(attacker) || !ok_unit(target) || amount <= 0) return amount;
    const double hp = ldf32(target + kHp);
    if (g_cheats.load(std::memory_order_relaxed) && g_one_hit.load(std::memory_order_relaxed) && !enemy(attacker) && enemy(target)) return std::max(amount, std::ceil(hp));
    if (enemy(attacker) && cannot_be_blocked(target) && amount >= hp) return std::max(hp - 1, 0.0);
    return amount;
}

uint32_t text(uint32_t layout) { return layout == kLayout ? g_text : 0; }

void battle_ends(Cpu* c) {
    if (loaded()) guest_call(c, kFree, {kLayout});
    memset(ppc_ptr(kLayout), 0, kLayoutSize);
    g_strike = {};
    let_go();
}

HLE(hard_mode, UnitClock) {
    const uint32_t unit = c->r[30];
    double speed = c->f[0].ps0;
    if (g_strike.unit || loaded() || challenge(g_unblockable)) {
        speed *= pace(c, unit);
        if (unit == cheats::mario_unit()) {
            GuestVolatileGuard guard(c);
            show_mark(c);
        }
    }
    stf32(unit + kClock, speed);
}

// An enemy looks for its target at the start of its attack, before it walks up
HLE(hard_mode, EnemyAims) {
    const uint32_t attack = c->r[3], unit = attack - kAttack, target = attack + kTargets + c->r[31] * kTargetSize + kTargetUnit;
    c->r[11] = attack + kTargets;
    if (g_strike.unit || !strikes_on() || !enemy(unit) || !(ld32(target) | ld32(target + 4)) || keeps_its_time(unit)) return;
    GuestVolatileGuard guard(c);
    const uint32_t object = guest_call(c, kObject, {target}), mario = cheats::mario_unit();
    if (!object || guest_call(c, kUnitOf, {object}) != mario) return;
    static bool unblockable_before = false;
    g_strike = {unit};
    if (challenge(g_unblockable) && ready() && !unblockable_before && ldf32(mario + kHp) > kEnoughHp * ldf32(mario + kMostHp) && one_in(kUnblockableOneIn)) g_strike.kind = Kind::Unblockable;
    else if (challenge(g_feints) && one_in(kFeintOneIn)) g_strike.kind = Kind::Feint;
    unblockable_before = g_strike.kind == Kind::Unblockable;
}

HLE(hard_mode, EnemyStrikes) {
    c->r[31] = c->r[3];
    Strike& s = g_strike;
    if (s.kind != Kind::Feint || s.waits_from || c->r[3] != s.unit + kAttack) return;
    GuestVolatileGuard guard(c);
    s.script = guest_call(c, kNowRunning, {ld32(kScripts)});
    s.waits_from = s.steps + real60::pictures(kSwing);
    s.waits_until = s.waits_from + real60::pictures(one_of(kWaitLeast, kWaitMost));
}

// The script of every ordinary enemy that Mario touches without a hit of his own
HLE(hard_mode, EnemyMeets) {
    uint32_t& kind = c->r[30];
    if (kind == kTouched && challenge(g_ambushes) && running_script_function(c) == "enemy_action_encount" && one_in(kAmbushOneIn)) kind = kAmbushed;
    c->r[6] = kind;
}

HLE(hard_mode, BattleLost) {
    const int32_t result = (int32_t)c->r[8];
    if (result == (int32_t)kResultLost) g_lost = true;
    c->cr[0] = result < (int32_t)kResultLost;
    c->cr[1] = result > (int32_t)kResultLost;
    c->cr[2] = result == (int32_t)kResultLost;
}

// After a defeat the game goes back to its last save and saves again: only here does the price of the defeat last
HLE(hard_mode, SaveKept) {
    if (!g_lost || running_script_function(c) != "save_internal") return;
    g_lost = false;
    const uint32_t pouch = ld32(kPouch);
    if (!challenge(g_defeat) || cheats::keeps_coins() || !ok(pouch, kPouchSize)) return;
    const int coins = std::max(0, (int)ld32(pouch + kPouchCoins));
    st32(pouch + kPouchCoins, coins - (coins + kLosesOneIn - 1) / kLosesOneIn);
}
}
