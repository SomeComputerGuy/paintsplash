// While A or a finger stays down, a page of talk that waits for A goes on by itself; while R runs through speech, at once, also with A held. Idea from ZeldaWWHDRecomp (MPL-2.0).
// Only the talk's own question "was A pressed?" is answered: the game sees no press, so nothing else can happen.
#include "talk_on.h"

#include <atomic>
#include <chrono>

#include "fast_scene.h"
#include "input.h"
#include "release.h"
#include "runtime.h"

namespace talk_on {
const char* const kPatch = R"ASM([ColorSplashUSv0]
moduleMatches = 0x7467d6cf
0x025E99A8 = bla import.paintsplash.TalkWaits
0x025E9A4C = bla import.paintsplash.TalkWaits
0x025E9BB4 = bla import.paintsplash.TalkWaits
[ColorSplashEUv0]
moduleMatches = 0xca6b9a52
0x025E9A84 = bla import.paintsplash.TalkWaits
0x025E9B28 = bla import.paintsplash.TalkWaits
0x025E9C90 = bla import.paintsplash.TalkWaits
)ASM";

namespace {
using Clock = std::chrono::steady_clock;
const release::Code kPressed{0x025E8434};
constexpr uint32_t kPlace = 6404;
constexpr auto kHold = std::chrono::milliseconds(400), kSeen = std::chrono::milliseconds(500), kGap = std::chrono::milliseconds(100);

std::atomic<bool> g_on{false}, g_down{false};
std::atomic<Clock::time_point> g_since{};
uint32_t g_text = 0, g_place = 0;
Clock::time_point g_from, g_last;
}

void enable(bool on) { g_on = on; }

void read(const input::PadState& pad) {
    const bool down = pad.buttons & input::kA || pad.touch;
    if (down && !g_down) g_since = Clock::now();
    g_down = down;
}

HLE(paintsplash, TalkWaits) {
    const uint32_t text = c->r[3], place = ld16(text + kPlace);
    const uint32_t pressed = guest_call(c, kPressed, {text});
    const auto now = Clock::now();
    if (text != g_text || place != g_place || now - g_last > kGap) g_from = now;
    g_text = text;
    g_place = place;
    g_last = now;
    c->r[3] = pressed || fast_scene::races() || (g_on && g_down && now - g_since.load() >= kHold && now - g_from >= kSeen);
}
}
