#include "cheats.h"

#include <atomic>
#include <cstdio>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "game_state.h"
#include "release.h"
#include "runtime.h"

namespace cheats {
namespace {
constexpr uint32_t kCoins = 252, kCollected = 1032, kPouchSize = 2520;
constexpr uint32_t kMostCoins = 9999, kMostCollected = 10000;
constexpr uint32_t kCards = 280, kCardPlaces = 99, kItems = 184, kItemNumber = 80, kMostItems = 4096;
constexpr std::string_view kPainted = "_100";
const release::Data kPouch{0x100B5F54}, kField{0x100B5EEC};
std::atomic<bool> g_on{false}, g_coins{false}, g_cards{false};
std::vector<uint16_t> g_painted;
uint32_t g_painted_from = 0;

bool coins() { return g_on.load(std::memory_order_relaxed) && g_coins.load(std::memory_order_relaxed); }
bool cards() { return g_on.load(std::memory_order_relaxed) && g_cards.load(std::memory_order_relaxed); }

bool ok(uint32_t at, uint32_t size) { return at >= mem::kMem2Start && at <= mem::kMem2End - size && !(at & 3); }

void raise(uint32_t at, uint32_t most) {
    if (ld32(at) != most) st32(at, most);
}

bool painted_numbers() {
    const uint32_t field = ld32(kField), file = ok(field, kItems + 4) ? ld32(field + kItems) : 0;
    const uint32_t table = ok(file, 8) ? ld32(file + 4) : 0, items = ok(table, 8) ? ld32(table) : 0, count = items ? ld32(table + 4) : 0;
    if (!count || count > kMostItems || !ok(items, count * 4)) return false;
    if (items == g_painted_from) return true;
    std::unordered_map<std::string_view, uint32_t> numbers;
    for (uint32_t n = 0; n < count; n++) {
        const uint32_t item = ld32(items + n * 4), name = ok(item, kItemNumber + 4) ? ld32(item) : 0;
        if (name >= mem::kMem2Start && name < mem::kMem2End - 0x40) numbers.emplace((const char*)ppc_ptr(name), ld32(item + kItemNumber));
    }
    g_painted.assign(count, 0);
    for (const auto& [name, number] : numbers) {
        if (!name.ends_with(kPainted)) continue;
        const auto plain = numbers.find(name.substr(0, name.size() - kPainted.size()));
        if (plain != numbers.end() && plain->second < count && number < count) g_painted[plain->second] = (uint16_t)number;
    }
    g_painted_from = items;
    return true;
}

void paint(uint32_t card) {
    for (uint32_t end = card + kCardPlaces * 2; card < end; card += 2)
        if (const uint32_t number = ld16(card); number < g_painted.size() && g_painted[number]) st16(card, g_painted[number]);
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
void paint_cards(bool on) { g_cards = on; }
bool paints_cards() { return cards(); }

void on_swap() {
    using namespace game_state;
    const uint32_t state = now(), pouch = ld32(kPouch);
    if (!(coins() || cards()) || state & kTitle || !ok(pouch, kPouchSize)) return;
    if (coins() && state & (kPlaying | kBattle | kWorldMap)) {
        raise(pouch + kCoins, kMostCoins);
        raise(pouch + kCollected, kMostCollected);
    }
    if (cards() && state & (kReady | kWorldMap) && !(state & (kMenu | kBattle | kCutout)) && painted_numbers()) paint(pouch + kCards);
}

HLE(paintsplash, CoinsKept) {
    if (coins()) c->r[8] = c->r[11] = kMostCoins;
}
}
