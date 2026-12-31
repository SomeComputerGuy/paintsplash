// The battle card menu: the left stick never goes back, and its panels can move in faster. No crash without a card in the hand.
// The first two ideas from Color-Splash-NX and Color Splash Recolored (MPL-2.0).
#include "card_menu.h"

#include <atomic>
#include <cstdio>

#include "release.h"
#include "runtime.h"

namespace card_menu {
namespace {
const release::Data kBattlePhases{0x100B5F48}, kUi{0x100B5F44};
const release::Code kPresses{0x021924CC};
constexpr uint32_t kPhases = 0x18, kPhase = 0x64, kPicksCards = 6, kPart = 0x10, kPlayer = 3, kWindow = 0x1C, kStep = 0x2C2C, kAsks = 2, kPanel = 0x668;

std::atomic<bool> g_fast{false};

bool ok(uint32_t p) { return p >= mem::kMem2Start && p <= mem::kMem2End - 0x3000 && !(p & 3); }
}

// the presses as the card menu reads them, without the bit 0x00400000 (stick down: back, which wipes the paint); stick up goes on as on the Wii U
std::string patch() {
    char text[420];
    snprintf(text, sizeof text, "[CardMenu]\nmoduleMatches = 0x7467d6cf, 0xca6b9a52\n0x%08X = rlwinm r3, r31, 0, 10, 8\n"
             "[CardMenuUSv0]\nmoduleMatches = 0x7467d6cf\n0x021992A8 = bla import.card_menu.NamesCard\n0x0219A7B0 = bla import.card_menu.NamesCard\n"
             "[CardMenuEUv0]\nmoduleMatches = 0xca6b9a52\n0x021992BC = bla import.card_menu.NamesCard\n0x0219A7D0 = bla import.card_menu.NamesCard\n", (uint32_t)kPresses);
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

// The name of the chosen card is only written in phase 6. With an empty hand the game still takes card 0 as chosen and follows a pointer that was never set.
// The window has two forms, the second for the game's setting "Advanced Touch". The phase is wanted in r0, in the second form of the European copy in r10; the other register is free there.
HLE(card_menu, NamesCard) {
    const uint32_t panel = ld32(kUi) + kPanel;
    c->r[0] = c->r[10] = ld32(panel + 8) == ld32(panel + 4) ? 0 : ld32(ld32(kBattlePhases) + kPhase);
}
}
