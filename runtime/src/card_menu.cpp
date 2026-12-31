// The battle card menu: the left stick only moves along the cards, and its panels can move in faster.
// Both ideas from Color-Splash-NX and Color Splash Recolored (MPL-2.0).
#include "card_menu.h"

#include <atomic>
#include <cstdio>

#include "release.h"
#include "runtime.h"

namespace card_menu {
namespace {
const release::Data kBattlePhases{0x100B5F48}, kUi{0x100B5F44};
const release::Code kPresses{0x021924CC};
constexpr uint32_t kPhases = 0x18, kPhase = 0x64, kPicksCards = 6, kPart = 0x10, kPlayer = 3, kWindow = 0x1C, kStep = 0x2C2C, kAsks = 2;

std::atomic<bool> g_fast{false};

bool ok(uint32_t p) { return p >= mem::kMem2Start && p <= mem::kMem2End - 0x3000 && !(p & 3); }
}

// the presses as the card menu reads them, without the bits 0x00800000 (stick up: confirm) and 0x00400000 (stick down: back)
std::string patch() {
    char text[128];
    snprintf(text, sizeof text, "[CardMenu]\nmoduleMatches = 0x7467d6cf, 0xca6b9a52\n0x%08X = rlwinm r3, r31, 0, 10, 7\n", (uint32_t)kPresses);
    return text;
}

void enable_fast(bool on) { g_fast = on; }

// steps without a picture before the next shown one, while the cards and panels of the menu come, change or go
int unseen_steps() {
    if (!g_fast) return 0;
    const uint32_t phases = ld32(kBattlePhases), ui = ld32(kUi), window = ok(ui) ? ld32(ui + kWindow) : 0;
    if (!ok(phases) || ld32(phases + kPhase) != kPicksCards || !ok(window)) return 0;
    const uint32_t turn = ld32(phases + kPhases + 4 * kPicksCards);
    return ok(turn) && (ld32(turn + kPart) != kPlayer || ld32(window + kStep) < kAsks) ? 2 : 0;
}
}
