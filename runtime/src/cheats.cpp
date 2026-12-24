#include "cheats.h"

#include <atomic>
#include <cstdio>

#include "game_state.h"
#include "release.h"
#include "runtime.h"

namespace cheats {
namespace {
constexpr uint32_t kCoins = 252, kCollected = 1032, kPouchSize = 2520;
constexpr uint32_t kMostCoins = 9999, kMostCollected = 10000;
const release::Data kPouch{0x100B5F54};
std::atomic<bool> g_on{false}, g_coins{false};

bool coins() { return g_on.load(std::memory_order_relaxed) && g_coins.load(std::memory_order_relaxed); }

void raise(uint32_t at, uint32_t most) {
    if (ld32(at) != most) st32(at, most);
}
}

std::string patch() {
    char text[512];
    snprintf(text, sizeof text, R"ASM([CheatCode]
moduleMatches = 0x7467d6cf, 0xca6b9a52
.origin = codecave
_CoinsAdded:
mflr r9
bl import.paintsplash.CoinsKept
mtlr r9
stw r11, 0xFC(r3)
b 0x%08X
_CoinsSet:
mflr r9
bl import.paintsplash.CoinsKept
mtlr r9
stw r8, 0xFC(r3)
b 0x%08X
0x%08X = b _CoinsAdded
0x%08X = b _CoinsSet
)ASM", release::code(0x02212230), release::code(0x02212294), release::code(0x0221222C), release::code(0x02212290));
    return text;
}

void enable(bool on) { g_on = on; }
void keep_coins(bool on) { g_coins = on; }

void on_swap() {
    using namespace game_state;
    if (!coins() || now() & kTitle || !(now() & (kPlaying | kBattle | kWorldMap))) return;
    const uint32_t pouch = ld32(kPouch);
    if (pouch < mem::kMem2Start || pouch > mem::kMem2End - kPouchSize || pouch & 3) return;
    raise(pouch + kCoins, kMostCoins);
    raise(pouch + kCollected, kMostCollected);
}

HLE(paintsplash, CoinsKept) {
    if (coins()) c->r[8] = c->r[11] = kMostCoins;
}
}
