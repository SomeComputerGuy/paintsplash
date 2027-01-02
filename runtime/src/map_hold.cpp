#include "map_hold.h"

#include <atomic>
#include <cstring>

#include "game_state.h"
#include "native_rate.h"
#include "release.h"
#include "runtime.h"
#include "savestate.h"

namespace map_hold {
const char* const kPatch = R"ASM([ColorSplashUSv0]
moduleMatches = 0x7467d6cf
0x022B3790 = bla import.paintsplash.CardsOrMap
0x022B43D8 = bla import.paintsplash.CardsOrMapOpen
[ColorSplashEUv0]
moduleMatches = 0xca6b9a52
0x022B381C = bla import.paintsplash.CardsOrMap
0x022B4464 = bla import.paintsplash.CardsOrMapOpen
)ASM";

namespace {
constexpr int kFrames = 30;
// The game's functions that open and close the card menu work on this empty menu: music, sounds and speech bubbles as with the
// cards, but no pages. Its first word says what goes on, also in a save state.
constexpr uint32_t kMenu = mem::kFixedStart + 0xFFC0, kMenuSize = 0x40;
enum : uint32_t { kNone = 0, kOpen = 1 };
constexpr uint32_t kOpens = 0x1D, kHeld = 0x1E, kLookAtGamePad = 8;
constexpr float kPagesTake = 28;  // in 60ths of a second of the game's timer: so long the cards need to come, and to go
const release::Code kOpenMenu{0x02417220}, kCloseMenu{0x02417428}, kMenuOpen{0x02417110}, kPlaySound{0x025A1B34}, kTvSign{0x02608E54};
const release::Data kField{0x100B5EEC}, kHud{0x100B5F78}, kTimer{0x100B5F30};
// the GamePad's cover slides away and back
const release::Data kSlideOwner{0x10043FA8}, kSlideOpen{0x10043FB8}, kSlideClose{0x10043FE0};
std::atomic<bool> g_on{true}, g_open{false}, g_close{false}, g_map{false};
std::atomic<uint64_t> g_until{0};
std::atomic<uint32_t> g_pressed{0};
std::atomic<void (*)(bool)> g_listener{nullptr};
unsigned g_loads = 0;
int g_steps = 0;
float g_time = 0;

void tell(bool open) {
    if (g_open.exchange(open) == open) return;
    if (auto changed = g_listener.load()) changed(open);
}

void slide(Cpu* c, uint32_t sound) {
    if (game_state::now() & game_state::kOffTv) return;
    c->f[1].ps0 = c->f[1].ps1 = c->f[2].ps0 = c->f[2].ps1 = 0;
    c->f[3].ps0 = c->f[3].ps1 = 1;
    guest_call(c, kPlaySound, {kSlideOwner, sound, 0, 0x21});
}

// two displays: "look at the GamePad" on the TV (the game itself leaves it out with one)
void look_down(Cpu* c) {
    c->f[1].ps0 = c->f[1].ps1 = 0;
    guest_call(c, kTvSign, {ld32(kHud) + 0x340, kLookAtGamePad, 0});
}

bool held() {
    const uint32_t field = ld32(kField), step = field >= mem::kMem2Start && field < mem::kMem2End - 0x400 ? ld32(field + 0x38) : 0;
    return (step == kOpens || step == kHeld) && ld32(kMenu) == kOpen;
}
}

uint32_t called() { return kOpenMenu; }

void enable(bool on) {
    g_on = on;
    if (!on) g_map = false;
}

bool open() {
    if (!g_on) return false;
    if (g_open) return true;
    g_map = true;
    g_until = game_state::frames() + native_rate::pictures(kFrames);
    return true;
}

void close() { g_close = true; }

bool is_open() { return g_open; }

void set_listener(void (*changed)(bool)) { g_listener = changed; }

uint32_t pressed() { return g_pressed.exchange(0); }

void press(uint32_t buttons) { g_pressed |= buttons; }

bool asks() { return g_map && game_state::frames() < g_until; }

void forget() { g_map = false; }

void update(Cpu*) {
    if (const unsigned n = ss::load_count(); n != g_loads) {
        g_loads = n;
        g_map = g_close = false;
        g_steps = 0;
        g_time = 0;
        tell(false);
    }
    if (g_open && !held()) tell(false);
}

HLE(paintsplash, CardsOrMap) {
    if (!g_map.exchange(false)) return ret(c, guest_call(c, kOpenMenu, {arg(c, 0)}));
    memset(ppc_ptr(kMenu), 0, kMenuSize);
    guest_call(c, kOpenMenu, {kMenu});
    g_close = false;
    g_pressed = 0;
    g_steps = 0;
    g_time = 0;
    tell(true);
}

HLE(paintsplash, CardsOrMapOpen) {
    const uint32_t now = ld32(kMenu);
    if (now == kNone) return ret(c, guest_call(c, kMenuOpen, {arg(c, 0)}));
    const float step = ldf32(ld32(kTimer) + 40);
    g_steps++;
    if (now == kOpen) {
        const bool there = g_time >= kPagesTake;
        g_time += step;
        if (g_open && (!there || (g_on && !g_close))) {  // closed earlier, it still opens first, as its sounds belong together
            if (!there && g_time >= kPagesTake) {
                slide(c, kSlideOpen);
                if (g_on && !g_close) look_down(c);
            }
            return ret(c, 1);
        }
        guest_call(c, kCloseMenu, {kMenu});
        g_steps = 0;
        g_time = 0;
        return tell(false), ret(c, 1);
    }
    if (g_steps == 1) slide(c, kSlideClose);
    if (g_steps > 2) g_time += step;
    const bool busy = g_time < kPagesTake;
    if (!busy) st32(kMenu, kNone);
    ret(c, busy);
}
}
