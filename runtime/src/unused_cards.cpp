#include "unused_cards.h"

#include <atomic>
#include <cstdio>

#include "release.h"
#include "runtime.h"

namespace unused_cards {
namespace {
constexpr uint32_t kMostThrown = 5, kDeckLimit = 99, kNotPlaced = ~0u;
constexpr uint32_t kUiThrown = 60, kUiCount = 360, kUiCurrent = 364, kUiHand = 1640, kUiSize = 8192;
constexpr uint32_t kThrownSize = 60, kThrownCover = 20, kThrownPaints = 24, kThrownPaint = 36, kThrownCosts = 40, kThrownItem = 52;
constexpr uint32_t kCardSize = 296, kCardPlace = 244, kItemSize = 88, kItemNumber = 80;

const release::Data kPouch{0x100B5F54};
const release::Code kClearThrown{0x02188108}, kAddCard{0x02426AE4}, kFindItem{0x0220330C}, kAddPaint{0x02212340};

std::atomic<bool> g_on{kOnByDefault};

bool ok(uint32_t p, uint32_t size) { return p >= mem::kMem2Start && p <= mem::kMem2End - size && !(p & 3); }

uint32_t painted(Cpu* c, uint32_t item) {
    static const uint32_t name = mem::host_alloc(64);
    mem::write_cstr(name, (mem::read_cstr(ld32(item)) + "_100").c_str(), 64);
    return guest_call(c, kFindItem, {name});
}

void give_paint_back(Cpu* c, uint32_t thrown) {
    static const uint32_t paint = mem::host_alloc(12);
    constexpr int kOrder[] = {0, 2, 1};
    for (int i = 0; i < 3; i++) st32(paint + 4 * i, (uint32_t)((ldf32(thrown + kThrownPaints + 4 * kOrder[i]) * ldf32(thrown + kThrownCosts + 4 * kOrder[i]) + 99) / 100));
    guest_call(c, kAddPaint, {ld32(kPouch), paint});
}

void give_back(Cpu* c, uint32_t ui) {
    if (!g_on.load(std::memory_order_relaxed) || !ok(ui, kUiSize)) return;
    const uint32_t count = ld32(ui + kUiCount), hand = ui + kUiHand;
    if (count > kMostThrown) return;
    for (uint32_t p = ld32(hand + 4); p != ld32(hand + 8); p += 4)
        if (!ok(p, 4) || !ok(ld32(p), kCardSize) || ld32(ld32(p) + kCardPlace) != kNotPlaced) return;
    for (uint32_t i = ld32(ui + kUiCurrent) + 1; i < count && ld32(hand + 8) - ld32(hand + 4) < 4 * kDeckLimit; i++) {
        const uint32_t thrown = ui + kUiThrown + i * kThrownSize, plain = ld32(thrown + kThrownItem);
        if (!ok(plain, kItemSize)) continue;
        const bool full = ldf32(thrown + kThrownCover) >= 100 && ldf32(thrown + kThrownPaint) >= 100;
        const uint32_t item = full ? painted(c, plain) : 0;
        guest_call(c, kAddCard, {hand, ~0u, ld32((item ? item : plain) + kItemNumber)});
        if (!full) give_paint_back(c, thrown);
    }
    st32(ui + kUiCount, 0);
}
}

std::string patch() {
    char text[512];
    snprintf(text, sizeof text, R"ASM([UnusedCards]
moduleMatches = 0x7467d6cf, 0xca6b9a52
0x%08X = bla import.paintsplash.TurnEnds
0x%08X = bla import.paintsplash.TurnEnds
0x%08X = bla import.paintsplash.BattleEnds
)ASM", release::code(0x02170834), release::code(0x02170DD4), release::code(0x02188010));
    return text;
}

void enable(bool on) { g_on = on; }

HLE(paintsplash, TurnEnds) {
    const uint32_t ui = c->r[3];
    give_back(c, ui);
    guest_call(c, kClearThrown, {ui});
}

HLE(paintsplash, BattleEnds) {
    const uint32_t ui = c->r[31];
    give_back(c, ui);
    c->r[3] = ui + kUiHand;
}
}
