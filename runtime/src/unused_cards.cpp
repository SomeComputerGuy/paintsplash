#include "unused_cards.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <vector>

#include "cheats.h"
#include "release.h"
#include "reshuffled.h"
#include "runtime.h"
#include "script_name.h"

namespace unused_cards {
namespace {
constexpr uint32_t kMostThrown = 5, kDeckLimit = 99, kNotPlaced = ~0u;
constexpr const char* kHuey = "PNL_PAINKY";
constexpr uint32_t kUiThrown = 60, kUiCount = 360, kUiCurrent = 364, kUiHand = 1640, kUiSize = 8192;
constexpr uint32_t kThrownSize = 60, kThrownCover = 20, kThrownPaints = 24, kThrownPaint = 36, kThrownCosts = 40, kThrownItem = 52;
constexpr uint32_t kCardSize = 296, kCardNumber = 220, kCardPlace = 244, kCardMarks = 256, kItemSize = 88, kItemNumber = 80;
constexpr uint32_t kUiBattle = 20, kBattleResult = 40, kWon = 1, kTakenAway = 48, kDeck = 280, kStolen = 1, kApart = 2;

const release::Data kPouch{0x100B5F54};
const release::Code kClearThrown{0x02188108}, kAddCard{0x02426AE4}, kFindItem{0x0220330C}, kAddPaint{0x02212340}, kEmptyHand{0x0242660C};

std::atomic<bool> g_on{kOnByDefault};

bool ok(uint32_t p, uint32_t size) { return p >= mem::kMem2Start && p <= mem::kMem2End - size && !(p & 3); }

uint32_t painted(Cpu* c, uint32_t item) {
    static const uint32_t name = mem::host_alloc(64);
    mem::write_cstr(name, (mem::read_cstr(ld32(item)) + "_100").c_str(), 64);
    return guest_call(c, kFindItem, {name});
}

std::vector<uint32_t> numbers(uint32_t list) {
    std::vector<uint32_t> v;
    for (uint32_t p = ld32(list + 4); p && p != ld32(list + 8) && v.size() < 2 * kDeckLimit; p += 4)
        if (ok(p, 4) && ok(ld32(p), kCardSize)) v.push_back(ld32(ld32(p) + kCardNumber));
    return v;
}

std::vector<uint32_t> deck() {
    std::vector<uint32_t> v;
    const uint32_t pouch = ld32(kPouch);
    if (!ok(pouch, kDeck + 2 * kDeckLimit)) return v;
    for (uint32_t i = 0, at = pouch + kDeck; i < kDeckLimit; i++)
        if (const uint32_t n = ld16(at + 2 * i)) v.push_back(n);
    return v;
}

bool take(std::vector<uint32_t>& from, uint32_t number) {
    const auto at = std::find(from.begin(), from.end(), number);
    if (at == from.end()) return false;
    from.erase(at);
    return true;
}

std::vector<uint32_t> gone(uint32_t hand) {
    std::vector<uint32_t> v = deck();
    for (uint32_t n : numbers(hand)) take(v, n);
    for (uint32_t n : numbers(hand + kTakenAway)) take(v, n);
    return v;
}

void paint_in_deck(uint32_t plain, uint32_t colored) {
    const uint32_t pouch = ld32(kPouch);
    if (!ok(pouch, kDeck + 2 * kDeckLimit)) return;
    for (uint32_t i = 0, at = pouch + kDeck; i < kDeckLimit; i++)
        if (ld16(at + 2 * i) == plain) return st16(at + 2 * i, colored);
}

void give_paint_back(Cpu* c, uint32_t thrown) {
    static const uint32_t paint = mem::host_alloc(12);
    constexpr int kOrder[] = {0, 2, 1};
    for (int i = 0; i < 3; i++) st32(paint + 4 * i, (uint32_t)((ldf32(thrown + kThrownPaints + 4 * kOrder[i]) * ldf32(thrown + kThrownCosts + 4 * kOrder[i]) + 99) / 100));
    guest_call(c, kAddPaint, {ld32(kPouch), paint});
}

void give_back(Cpu* c, uint32_t ui) {
    const bool unused = g_on.load(std::memory_order_relaxed) && cheats::enabled(), all = cheats::keeps_cards();
    if (!(unused || all) || !ok(ui, kUiSize)) return;
    const uint32_t count = ld32(ui + kUiCount), hand = ui + kUiHand;
    if (count > kMostThrown) return;
    for (uint32_t p = ld32(hand + 4); p != ld32(hand + 8); p += 4)
        if (!ok(p, 4) || !ok(ld32(p), kCardSize) || ld32(ld32(p) + kCardPlace) != kNotPlaced) return;
    std::vector<uint32_t> lost = gone(hand), back, won;
    const uint32_t next = ld32(ui + kUiCurrent) + 1;
    for (uint32_t i = all ? 0 : next; i < count; i++) {
        const uint32_t thrown = ui + kUiThrown + i * kThrownSize, item = ld32(thrown + kThrownItem);
        if (!ok(item, kItemSize)) continue;
        const bool painted_ok = !reshuffled::unpaints_cards();
        const bool full = painted_ok && ldf32(thrown + kThrownCover) >= 100 && ldf32(thrown + kThrownPaint) >= 100, keep = unused && i >= next;
        const uint32_t twin = full ? painted(c, item) : 0, plain = ld32(item + kItemNumber), now = twin ? ld32(twin + kItemNumber) : plain;
        if (take(lost, now)) back.push_back(now);
        else if (take(lost, plain)) {
            back.push_back(keep ? now : plain);
            if (keep && now != plain) paint_in_deck(plain, now);
        }
        else if (!all || mem::read_cstr(ld32(item)) != kHuey) won.push_back(now);
        if (keep && !full) give_paint_back(c, thrown);
    }
    if (all) {
        won.resize(won.size() - std::min(won.size(), lost.size()));
        back.insert(back.end(), lost.begin(), lost.end());
    }
    back.insert(back.end(), won.begin(), won.end());
    for (uint32_t n : back)
        if (ld32(hand + 8) - ld32(hand + 4) < 4 * kDeckLimit) guest_call(c, kAddCard, {hand, ~0u, n});
    st32(ui + kUiCount, 0);
}

std::vector<uint32_t> g_deck;

// The game writes the deck again after a battle: first the hand, then what thieves or Kamek had taken. These are the
// player's cards of before the battle that are not in the hand: taken or used, the numbers cannot tell which.
std::vector<uint32_t> g_not_in_hand;

void note_not_in_hand(uint32_t hand) {
    g_not_in_hand = deck();
    for (uint32_t p = ld32(hand + 4); p && p != ld32(hand + 8); p += 4)
        if (ok(p, 4) && ok(ld32(p), kCardSize) && !(ld32(ld32(p) + kCardMarks) & kApart)) take(g_not_in_hand, ld32(ld32(p) + kCardNumber));
}

void sum_up(uint32_t ui) {
    g_deck.clear();
    if (!cheats::keeps_cards() || !ok(ui, kUiSize)) return;
    const uint32_t battle = ld32(ui + kUiBattle);
    std::vector<uint32_t> have = numbers(ui + kUiHand), taken = numbers(ui + kUiHand + kTakenAway);
    if (ok(battle, kBattleResult + 4) && ld32(battle + kBattleResult) == kWon) have.insert(have.end(), taken.begin(), taken.end()), taken.clear();
    for (uint32_t n : deck()) {
        if (take(have, n) || !take(taken, n)) g_deck.push_back(n);
    }
    if (reshuffled::unpaints_cards()) {
        for (uint32_t& n : have) {
            uint32_t plain = 0;
            if (cheats::is_unpainted_of(n, &plain)) n = plain;
        }
    }
    g_deck.insert(g_deck.end(), have.begin(), have.end());
    g_deck.resize(std::min<size_t>(g_deck.size(), kDeckLimit));
}

bool thief_looks(Cpu* c) {
    const std::string text = running_script_function(c);
    return text == "is_usable_steal" || text == "steal_card" || text == "steal_card_parts";
}
}

std::string patch() {
    char text[1024];
    snprintf(text, sizeof text, R"ASM([UnusedCards]
moduleMatches = 0x7467d6cf, 0xca6b9a52
0x%08X = bla import.paintsplash.TurnEnds
0x%08X = bla import.paintsplash.TurnEnds
0x%08X = bla import.paintsplash.BattleEnds
0x%08X = bla import.paintsplash.DeckWritten
0x%08X = bla import.paintsplash.CardMarks
0x%08X = bla import.paintsplash.CutoutCard
0x%08X = bla import.paintsplash.MuseumCard
)ASM", release::code(0x02170834), release::code(0x02170DD4), release::code(0x02188010),
             release::code(0x02188044), release::code(0x024C3C50), release::code(0x022FD108), release::code(0x025FA464));
    return text;
}

void enable(bool on) { g_on = on; }

bool was_in_deck(uint32_t number) { return take(g_not_in_hand, number); }

HLE(paintsplash, TurnEnds) {
    const uint32_t ui = c->r[3];
    give_back(c, ui);
    guest_call(c, kClearThrown, {ui});
}

HLE(paintsplash, BattleEnds) {
    const uint32_t ui = c->r[31];
    {
        GuestVolatileGuard guard(c);
        give_back(c, ui);
    }
    note_not_in_hand(ui + kUiHand);
    sum_up(ui);
    c->r[3] = ui + kUiHand;
}

HLE(paintsplash, DeckWritten) {
    const uint32_t hand = c->r[3];
    for (uint32_t i = 0; !g_deck.empty() && i < kDeckLimit; i++) st16(ld32(kPouch) + kDeck + 2 * i, i < g_deck.size() ? g_deck[i] : 0);
    g_deck.clear();
    guest_call(c, kEmptyHand, {hand});
}

HLE(paintsplash, CardMarks) {
    const uint32_t marks = ld32(c->r[7] + kCardMarks);
    c->r[0] = cheats::keeps_cards() && thief_looks(c) ? marks | kStolen : marks;
}

HLE(paintsplash, CutoutCard) { c->r[4] = cheats::keeps_cards() ? kDeckLimit : c->r[3]; }

HLE(paintsplash, MuseumCard) { c->r[4] = cheats::keeps_cards() ? 0 : c->r[24]; }
}
