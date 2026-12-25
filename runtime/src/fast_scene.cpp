#include "fast_scene.h"

#include <algorithm>
#include <cmath>
#include <thread>
#include <utility>

#include "game_state.h"
#include "input.h"
#include "real60.h"
#include "release.h"
#include "runtime.h"
#include "savestate.h"
#include "settings_button.h"

namespace fast_scene {
const char* const kPatch = R"ASM([ColorSplashUSv0]
moduleMatches = 0x7467d6cf
0x02571878 = bla import.paintsplash.SceneAsksPad
0x025718C0 = bla import.paintsplash.SceneAsksPad
0x02571908 = bla import.paintsplash.SceneAsksPad
0x02571950 = bla import.paintsplash.SceneAsksPad
0x02571C70 = bla import.paintsplash.SceneAsksPad
0x02571CC8 = bla import.paintsplash.SceneWaitsPad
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
0x023849BC = bla import.paintsplash.SceneDraws
0x02384C10 = bla import.paintsplash.SceneShows
)ASM";

namespace {
using Clock = std::chrono::steady_clock;
const release::Data kPlayers{0x100B5EF0}, kField{0x100B5EEC}, kRoom{0x100B5EF8}, kTalk{0x100B5F7C}, kSoundOrders{0x10169804}, kGraphics{0x100B5EC8};
const release::Code kWindow{0x025E4910}, kWindowObject{0x025E4604}, kChoosing{0x025E52F0}, kCopiesPicture{0x0236BBAC};
constexpr uint32_t kFieldPlaying = 0x0B, kHolds = 0xC58, kHeld = 8, kLetGo = 0x10, kWindows = 24, kCalls = 160, kWaitsForA = 76;
constexpr uint32_t kOrdersUsed = 0x38, kOrdersLeft = 4;
constexpr int kFreePictures = 45;
constexpr auto kOrdersWait = std::chrono::milliseconds(50);
constexpr int64_t kSoundPicture = 33'367, kSoundFrame = 3'000, kSoundMost = 100'000;
constexpr uint32_t kBlankPictures = 248, kNoSwap = 309, kCameras = 84, kNextCamera = 368, kPasses = 424, kDraws = 28, kCopiesTo = 60;
constexpr auto kEach = std::chrono::milliseconds(50);
constexpr int kUnseenLeast = 4;
constexpr float kStickUsed = 0.5f;

std::atomic<bool> g_offered{false}, g_asked{false}, g_press{false};
std::atomic<int64_t> g_sound{0};
std::atomic<int> g_free{0};
std::atomic<bool> g_armed{false}, g_swallow{false}, g_started{false};
int g_loads = 0;
uint64_t g_pictures = 0;
Clock::time_point g_since, g_shown;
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

bool talk_waits(Cpu* c) {
    static const uint32_t handle = mem::runtime_alloc(16, 4);
    const uint32_t talk = ld32(kTalk), slot = ok(talk) ? ld32(talk + kWindows) : 0;
    if (!ok(slot) || !ld32(slot + 4)) return false;
    guest_call(c, kWindow, {handle, talk, 0});
    const uint32_t window = guest_call(c, kWindowObject, {handle});
    return ok(window) && guest_call(c, ld32(ld32(window + kCalls) + kWaitsForA), {window});
}

bool talk_asks(Cpu* c) {
    const uint32_t talk = ld32(kTalk);
    return ok(talk) && guest_call(c, kChoosing, {talk});
}

bool picture_copied() {
    for (uint32_t camera = ld32(ld32(ld32(kGraphics) + kCameras)); camera; camera = ld32(camera + kNextCamera))
        for (uint32_t pass = ld32(ld32(camera + kPasses)); pass; pass = ld32(pass + 4))
            if (ld32(ld32(pass + 48) + kDraws) == kCopiesPicture && ld32(pass + kCopiesTo)) return true;
    return false;
}

void run(bool on) {
    if (g_on.exchange(on) == on) return;
    g_press = false;
    if (on) {
        g_pictures = 0;
        g_since = Clock::now();
        return;
    }
    const double s = std::chrono::duration<double>(Clock::now() - g_since).count();
    LOG("[scene] fast for %llu pictures in %.2f s: %.1f a second", (unsigned long long)g_pictures, s, g_pictures / std::max(s, 0.001));
}

void end(const char* why) {
    if (!g_armed) return;
    run(false);
    g_armed = false;
    LOG("[scene] normal speed again: %s", why);
}
}

bool armed() { return g_armed.load(std::memory_order_relaxed) && g_wanted.load(std::memory_order_relaxed); }
bool offered() { return g_offered.load(std::memory_order_relaxed); }
void start() {
    g_started = true;
    g_wanted = true;
}
void stop() { g_wanted = false; }
bool stop_by_player() {
    const bool runs = !g_free;
    g_swallow = runs;
    stop();
    return runs;
}

void read(input::PadState& pad) {
    static input::PadState before, spent;
    static bool pushed_before = false;
    const bool pushed = std::hypot(pad.lx, pad.ly) > kStickUsed || std::hypot(pad.rx, pad.ry) > kStickUsed;
    const bool pressed = (pad.buttons & ~before.buttons) || (pad.touch && !before.touch) || (pushed && !pushed_before);
    before = pad;
    pushed_before = pushed;
    if (!g_started.exchange(false) && pressed && g_wanted) stop_by_player();
    if (g_wanted) {
        if (g_free) return;
        pad = {};
        if (g_press) pad.buttons = input::kA;
        return;
    }
    if (g_swallow.exchange(false)) spent = pad;
    spent.buttons &= pad.buttons;
    spent.touch &= pad.touch;
    pad.buttons &= ~spent.buttons;
    pad.touch &= !spent.touch;
}

static void after_step(Cpu* c) {
    const uint32_t state = game_state::now();
    const bool asked = g_asked.exchange(false), plays = field_plays();
    const bool elsewhere = settings_button::scene() != 'D' || state & (game_state::kTitle | game_state::kBattle | game_state::kMenu | game_state::kCutout);
    const bool held = plays && !elsewhere && mario_held();
    g_offered = held && !asked && !talk_asks(c);
    if (!g_wanted) return end("stopped by the player, the menu or the save");
    if (!g_armed) {
        if (!g_offered) return stop();
        g_armed = true;
        g_free = 0;
        g_loads = ss::load_count();
        LOG("[scene] fast forward");
    }
    const char* why = g_loads != ss::load_count() ? "a state was loaded" : elsewhere ? "the scene left the field" : asked ? "the scene asks for buttons" : talk_asks(c) ? "a choice" : nullptr;
    const bool free = plays && !held;
    g_free = free ? g_free + 1 : 0;
    if (g_free >= kFreePictures) why = "Mario is free";
    if (why) {
        stop();
        return end(why);
    }
    g_between = !plays;
    run(!free);
    g_press = !g_press && !free && talk_waits(c);
    if (!on()) return;
    g_pictures++;
    g_sound = std::min(g_sound + kSoundPicture / real60::pictures(1), kSoundMost);
    for (const auto latest = Clock::now() + kOrdersWait; ld32(kSoundOrders + kOrdersUsed) > kOrdersLeft && Clock::now() < latest;) std::this_thread::sleep_for(std::chrono::microseconds(100));
}

void on_swap(Cpu* c) {
    g_shown = Clock::now();
    g_unseen_steps = 0;
    after_step(c);
}

void wait_for_sound(Clock::time_point latest) {
    for (auto now = Clock::now(); on() && g_sound < kSoundFrame && now < latest; now = Clock::now()) std::this_thread::sleep_for(std::chrono::microseconds(250));
    if (g_sound >= kSoundFrame) g_sound -= kSoundFrame;
}

HLE(paintsplash, SceneDraws) {
    g_unseen = hurries() && (g_unseen_steps < kUnseenLeast || Clock::now() - g_shown < kEach) && !picture_copied();
    c->r[12] = g_unseen ? 0xFF : ld8(c->r[30] + kBlankPictures);
}

HLE(paintsplash, SceneShows) {
    c->r[12] = ld8(c->r[31] + kNoSwap);
    if (!std::exchange(g_unseen, false) || c->r[12]) return;
    g_unseen_steps++;
    after_step(c);
    c->r[12] = 1;
}

HLE(paintsplash, SceneAsksPad) {
    g_asked = true;
    c->r[0] = 1;
}

HLE(paintsplash, SceneWaitsPad) {
    g_asked = true;
    c->r[31] = c->r[3];
}
}
