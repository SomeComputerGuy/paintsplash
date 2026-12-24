#include "game_menu.h"

#include <atomic>

#include "game_state.h"
#include "input.h"
#include "real60.h"
#include "release.h"
#include "runtime.h"

namespace game_menu {
const char* const kPatch = R"ASM([ColorSplashUSv0]
moduleMatches = 0x7467d6cf
0x02323690 = bla import.paintsplash.GameMenuInLevel
0x0265D858 = bla import.paintsplash.GameMenuOnMap
[ColorSplashEUv0]
moduleMatches = 0xca6b9a52
0x0232376C = bla import.paintsplash.GameMenuInLevel
0x0265D934 = bla import.paintsplash.GameMenuOnMap
)ASM";

namespace {
constexpr int kFrames = 30;
const release::Code kTouchTest{0x024178C4};
std::atomic<uint64_t> g_until{0};

bool wanted(bool shown) {
    using namespace game_state;
    if (!g_until.load(std::memory_order_relaxed)) return false;
    if (frames() < g_until && !(now() & (kMenu | kBattle | kCutout))) return shown && (frames() & real60::pictures(2));
    g_until = 0;
    return false;
}
}

bool toggle() {
    using namespace game_state;
    if (now() & kMenuOpen) return true;
    g_until = frames() + real60::pictures(kFrames);
    return false;
}

uint32_t select() {
    using namespace game_state;
    if (!(now() & (kWorldMap | kMenuOpen))) return input::kPlus;
    return toggle() ? input::kB : 0;
}

HLE(paintsplash, GameMenuInLevel) {
    if (wanted(game_state::now() & game_state::kReady)) c->r[3] = 1;
    c->r[10] = ld32(c->r[31] + 0x58);
}

HLE(paintsplash, GameMenuOnMap) {
    const uint32_t touched = guest_call(c, kTouchTest, {arg(c, 0), arg(c, 1), arg(c, 2)});
    const uint32_t button = ld32(c->r[29] + 0x34);
    ret(c, wanted(button && ld8(button + 0x95)) ? 1 : touched);
}
}
