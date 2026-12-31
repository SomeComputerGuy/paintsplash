#include "fast_scene.h"

#include <algorithm>
#include <thread>
#include <utility>
#include "card_menu.h"

#include "drc_fade.h"
#include "game_state.h"
#include "gx2/gx2_cmd.h"
#include "input.h"
#include "level_entry.h"
#include "native_rate.h"
#include "release.h"
#include "runtime.h"
#include "savestate.h"
#include "settings_button.h"
#include "title_view.h"

namespace fast_scene {
const char* const kPatch = R"ASM([ColorSplashUSv0]
moduleMatches = 0x7467d6cf
0x02571878 = bla import.paintsplash.SceneAsksPad
0x025718C0 = bla import.paintsplash.SceneAsksPad
0x02571908 = bla import.paintsplash.SceneAsksPad
0x02571950 = bla import.paintsplash.SceneAsksPad
0x02571C70 = bla import.paintsplash.SceneAsksPad
0x02571CC8 = bla import.paintsplash.SceneWaitsPad
0x0253FD64 = bla import.paintsplash.SceneOpensMenu
0x0253FDF0 = bla import.paintsplash.SceneOpensMenu
0x0254F438 = bla import.paintsplash.SceneOpensMenu
0x02582B68 = bla import.paintsplash.SceneOpensMenu
0x0258D884 = bla import.paintsplash.SceneOpensMenu
0x0258D6A4 = bla import.paintsplash.SceneShops
0x023848E0 = bla import.paintsplash.SceneDraws
0x02384B34 = bla import.paintsplash.SceneShows
[ColorSplashEUv0]
moduleMatches = 0xca6b9a52
0x02571954 = bla import.paintsplash.SceneAsksPad
0x0257199C = bla import.paintsplash.SceneAsksPad
0x025719E4 = bla import.paintsplash.SceneAsksPad
0x02571A2C = bla import.paintsplash.SceneAsksPad
0x02571D4C = bla import.paintsplash.SceneAsksPad
0x02571DA4 = bla import.paintsplash.SceneWaitsPad
0x0253FE40 = bla import.paintsplash.SceneOpensMenu
0x0253FECC = bla import.paintsplash.SceneOpensMenu
0x0254F514 = bla import.paintsplash.SceneOpensMenu
0x02582C44 = bla import.paintsplash.SceneOpensMenu
0x0258D960 = bla import.paintsplash.SceneOpensMenu
0x0258D780 = bla import.paintsplash.SceneShops
0x023849BC = bla import.paintsplash.SceneDraws
0x02384C10 = bla import.paintsplash.SceneShows
)ASM";

namespace {
using Clock = std::chrono::steady_clock;
const release::Data kPlayers{0x100B5EF0}, kField{0x100B5EEC}, kBattles{0x100B5F40}, kBattlePhases{0x100B5F48}, kTalk{0x100B5F7C}, kSoundOrders{0x10169804}, kGraphics{0x100B5EC8};
const release::Code kWindow{0x025E4910}, kWindowObject{0x025E4604}, kChoosing{0x025E52F0}, kCopiesPicture{0x0236BBAC}, kAttacks{0x021B362C};
constexpr uint32_t kFieldPlaying = 0x0B, kHolds = 0xC58, kHeld = 8, kLetGo = 0x10, kWindows = 24, kCalls = 160, kBusy = 52, kWaitsForA = 76;
constexpr uint32_t kPhases = 0x18, kPhase = 0x64, kPicksCards = 6, kPart = 0x10, kCardsCome = 1, kCardsGo = 4, kCommands = 0x88, kOpenCommand = 0x40, kGuard = 1, kUnits = 0x84, kUnit = 0x18, kFirstEnemy = 3, kUnitPlaces = 27;
constexpr uint32_t kOrdersUsed = 0x38, kOrdersLeft = 4;
constexpr auto kOrdersWait = std::chrono::milliseconds(50);
constexpr int64_t kSoundPicture = 33'367, kSoundFrame = 3'000, kSoundMost = 100'000;
constexpr uint32_t kBlankPictures = 248, kNoSwap = 309, kSkips = 272, kCameras = 84, kNextCamera = 368, kPasses = 424, kDraws = 28, kCopiesTo = 60, kFirstCall = 104;
constexpr auto kEach = std::chrono::milliseconds(50);
constexpr int kUnseenLeast = 4, kAskedSteps = 4;
constexpr auto kGap = std::chrono::milliseconds(500), kHintAfter = std::chrono::milliseconds(2000), kHintUntil = std::chrono::milliseconds(5000), kFilmHold = std::chrono::milliseconds(500);

std::atomic<bool> g_offered{false}, g_press{false}, g_held{false}, g_down{false};
std::atomic<Clock::time_point> g_pressed{};
std::atomic<int64_t> g_sound{0};
std::atomic<int> g_battle_speed{1};
std::atomic<float> g_asked{0};  // in whole steps
uint64_t g_pictures = 0;
Clock::time_point g_since, g_shown, g_ran, g_scene, g_scene_from, g_film, g_film_from;
bool g_unseen = false;
int g_unseen_steps = 0;

bool ok(uint32_t p) { return p >= mem::kMem2Start && p <= mem::kMem2End - 0x400 && !(p & 3); }

uint32_t player() {
    const uint32_t players = ld32(kPlayers), list = ok(players) ? ld32(players + 0xC) : 0, first = ok(list) ? ld32(list) : 0;
    return ok(first) ? ld32(first + 4) : 0;
}

bool field_plays() {
    const uint32_t field = ld32(kField);
    return ok(field) && ld32(field + 0x38) == kFieldPlaying && ld32(field + 0x3C) == kFieldPlaying;
}

bool mario_held() {
    const uint32_t mario = player();
    return ok(mario) && (ld32(mario + kHolds) & (kHeld | kLetGo)) == kHeld;
}

bool talk_is(Cpu* c, uint32_t what) {
    static const uint32_t handle = mem::host_alloc(16, 4);
    const uint32_t talk = ld32(kTalk), slot = ok(talk) ? ld32(talk + kWindows) : 0;
    if (!ok(slot) || !ld32(slot + 4)) return false;
    guest_call(c, kWindow, {handle, talk, 0});
    const uint32_t window = guest_call(c, kWindowObject, {handle});
    return ok(window) && guest_call(c, ld32(ld32(window + kCalls) + what), {window});
}

bool talk_asks(Cpu* c) {
    const uint32_t talk = ld32(kTalk);
    return ok(talk) && guest_call(c, kChoosing, {talk});
}

bool enemy_attacks(Cpu* c, uint32_t battle) {
    const uint32_t units = ld32(battle + kUnits);
    for (uint32_t n = kFirstEnemy; ok(units) && n < kUnitPlaces; n++) {
        const uint32_t place = ld32(units + kUnit + 4 * n), unit = ok(place) ? ld32(place) : 0;
        if (ok(unit) && guest_call(c, kAttacks, {unit})) return true;
    }
    return false;
}

// a battle in which no press of the player counts now: no cards are picked, no attack of Mario's is timed, no enemy strikes
bool battle_runs(Cpu* c, uint32_t state) {
    const uint32_t battle = ld32(kBattles), phases = ld32(kBattlePhases), commands = ok(battle) ? ld32(battle + kCommands) : 0;
    if (!(state & game_state::kBattle) || state & (game_state::kMenu | game_state::kChoosing | game_state::kLooking) || !ok(phases) || !ok(commands)) return false;
    const uint32_t turn = ld32(phases + kPhases + 4 * kPicksCards), part = ok(turn) ? ld32(turn + kPart) : 0;
    const bool picks = ld32(phases + kPhase) == kPicksCards && part != kCardsCome && part != kCardsGo;
    return !picks && ld32(commands + kOpenCommand) <= kGuard && !enemy_attacks(c, battle);
}

bool picture_copied() {
    for (uint32_t camera = ld32(ld32(ld32(kGraphics) + kCameras)); camera; camera = ld32(camera + kNextCamera))
        for (uint32_t pass = ld32(ld32(camera + kPasses)); pass; pass = ld32(pass + 4))
            if (ld32(ld32(pass + 48) + kDraws) == kCopiesPicture && ld32(pass + kCopiesTo)) return true;
    return false;
}

void run(bool on) {
    if (g_races.exchange(on) == on) return;
    if (on) {
        g_pictures = 0;
        g_since = Clock::now();
        return;
    }
    const double s = std::chrono::duration<double>(Clock::now() - g_since).count();
    LOG("[scene] fast for %llu pictures in %.2f s: %.1f a second", (unsigned long long)g_pictures, s, g_pictures / std::max(s, 0.001));
}

void after_step(Cpu* c) {
    static unsigned loads = 0;
    if (const unsigned n = ss::load_count(); std::exchange(loads, n) != n) stop();
    const auto now = Clock::now();
    const bool plays = field_plays();
    const uint32_t state = game_state::read();
    const bool battle = state & game_state::kBattle, runs = battle_runs(c, state), speech = battle && !(state & game_state::kMenu) && talk_is(c, kBusy);
    const bool elsewhere = settings_button::scene() != 'D' || state & (game_state::kTitle | game_state::kBattle | game_state::kMenu | game_state::kCutout);
    const bool scene = plays && !elsewhere && mario_held();
    const bool asked = g_asked > 0 || ((scene || speech || races()) && talk_asks(c));
    if (g_asked > 0) g_asked = g_asked - std::min(native_rate::share(), 1.0f);
    g_offered = (scene || speech) && !asked;
    const bool fast = g_held && !g_stopped && !asked && (battle ? speech || (runs && races()) : !elsewhere && (scene || (races() && !plays)));
    g_unshown = runs && !asked && !speech && !fast ? g_battle_speed - 1 : 0;
    if (battle && !asked && !fast && !speech) g_unshown = std::max(g_unshown.load(), card_menu::unseen_steps());
    if (now - g_scene > kGap) g_scene_from = now;
    if (scene || speech) g_scene = now;
    if (drc_fade::next() || level_entry::next().level || (elsewhere && !speech) || asked) g_scene_from = now - g_scene_from < kHintAfter ? now : Clock::time_point{};
    g_between = !plays && !battle;
    run(fast);
    g_press = fast && !g_press && talk_is(c, kWaitsForA);
    if (fast) {
        g_ran = now;
        g_pictures++;
        g_sound = std::min(g_sound + (int64_t)(kSoundPicture * native_rate::share()), kSoundMost);
    }
    if (!on()) return;
    for (const auto latest = Clock::now() + kOrdersWait; ld32(kSoundOrders + kOrdersUsed) > kOrdersLeft && Clock::now() < latest;) std::this_thread::sleep_for(std::chrono::microseconds(100));
}
}

bool offered() { return g_offered; }

bool runs() { return g_held && Clock::now() - g_ran < kGap; }

bool hints() {
    const auto now = Clock::now(), since = g_scene_from;
    return now - g_scene < kGap && g_scene - since > kHintAfter && now - since < kHintUntil;
}

bool film_hints() {
    const auto now = Clock::now(), since = g_film_from;
    return !g_held && now - g_film < kGap && now - since > kHintAfter && now - since < kHintUntil;
}

bool ends_film() {
    const auto now = Clock::now();
    if (now - g_film > kGap) g_film_from = now;
    g_film = now;
    if (!g_down || g_stopped || now - g_pressed.load() < kFilmHold) return false;
    g_held = true;
    return true;
}

void stop() { g_stopped = true; }

void read(input::PadState& pad) {
    const bool down = pad.buttons & (input::kR | input::kFast);
    pad.buttons &= ~input::kFast;
    if (!g_down) g_pressed = Clock::now();
    g_down = down;
    g_held = down && (g_held || g_offered);
    if (!down) g_stopped = false;
    if (g_held) pad.buttons &= ~input::kR;
    if (g_held && races() && g_press) pad.buttons |= input::kA;
}

void set_battle_speed(int times) { g_battle_speed = std::clamp(times, 1, 3); }

void on_swap(Cpu* c) {
    g_shown = Clock::now();
    g_unseen_steps = 0;
    after_step(c);
}

void wait_for_sound(Clock::time_point latest) {
    for (auto now = Clock::now(); races() && g_sound < kSoundFrame && now < latest; now = Clock::now()) std::this_thread::sleep_for(std::chrono::microseconds(250));
    if (g_sound >= kSoundFrame) g_sound -= kSoundFrame;
}

HLE(paintsplash, SceneDraws) {
    const bool more = races() ? hurries() && (g_unseen_steps < kUnseenLeast || Clock::now() - g_shown < kEach) : g_unshown && native_rate::behind();
    g_unseen = more && !picture_copied();
    c->r[12] = g_unseen ? 0xFF : ld8(c->r[30] + kBlankPictures);
}

HLE(paintsplash, SceneShows) {
    const uint32_t object = c->r[31], no_swap = ld8(object + kNoSwap);
    const bool skipped = no_swap || (int32_t)ld32(object + kSkips) > 0, unseen = std::exchange(g_unseen, false) && !skipped;
    if (skipped || unseen) title_view::put_back(c);  // the step has widened its cameras, and no swap follows that puts them back
    if (unseen) {
        gx2::draw_done(c);  // the step after next writes over the display lists of this one
        g_unseen_steps++;
        after_step(c);
    }
    c->r[12] = unseen ? 1 : no_swap;
}

HLE(paintsplash, SceneAsksPad) {
    g_asked = kAskedSteps;
    c->r[0] = 1;
}

HLE(paintsplash, SceneWaitsPad) {
    g_asked = kAskedSteps;
    c->r[31] = c->r[3];
}

HLE(paintsplash, SceneOpensMenu) {
    g_asked = kAskedSteps;
    c->r[0] = c->r[8] = c->r[12] = ld32(c->r[3] + kFirstCall);
}

HLE(paintsplash, SceneShops) {
    g_asked = kAskedSteps;
    c->r[31] = 1;
}
}
