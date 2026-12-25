#include "cheats.h"

#include <atomic>
#include <cstdio>
#include <string>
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
constexpr uint32_t kItemPaint = 24, kItemPaintSize = 8;
constexpr uint32_t kPaint = 260, kMostPaint = 276, kColours = 3;
constexpr std::string_view kPainted = "_100", kCard = "PNL_", kReplica = "PNL_SMPL_";
const release::Data kPouch{0x100B5F54}, kField{0x100B5EEC};
std::atomic<bool> g_on{false}, g_coins{false}, g_paint{false}, g_cards{false}, g_no_kamek{false}, g_things{false};
struct Thing {
    uint32_t real, replica, painted;
};
std::vector<uint16_t> g_painted;
std::vector<Thing> g_real_things;
uint32_t g_painted_from = 0;

bool coins() { return g_on.load(std::memory_order_relaxed) && g_coins.load(std::memory_order_relaxed); }
bool paint() { return g_on.load(std::memory_order_relaxed) && g_paint.load(std::memory_order_relaxed); }
bool cards() { return g_on.load(std::memory_order_relaxed) && g_cards.load(std::memory_order_relaxed); }
bool things() { return cards() && g_things.load(std::memory_order_relaxed); }

bool ok(uint32_t at, uint32_t size) { return at >= mem::kMem2Start && at <= mem::kMem2End - size && !(at & 3); }

void raise(uint32_t at, uint32_t most) {
    if (ld32(at) != most) st32(at, most);
}

uint32_t item_table() {
    const uint32_t field = ld32(kField), file = ok(field, kItems + 4) ? ld32(field + kItems) : 0;
    return ok(file, 8) ? ld32(file + 4) : 0;
}

bool painted_numbers() {
    const uint32_t table = item_table(), items = ok(table, 8) ? ld32(table) : 0, count = items ? ld32(table + 4) : 0;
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
    g_real_things.clear();
    for (const auto& [name, number] : numbers) {
        if (!name.starts_with(kReplica) || !name.ends_with(kPainted)) continue;
        const std::string_view replica = name.substr(0, name.size() - kPainted.size()), thing = replica.substr(kReplica.size());
        const auto plain = numbers.find(replica), real = numbers.find(std::string(kCard).append(thing));
        if (plain == numbers.end() || real == numbers.end() || numbers.contains(std::string(kCard).append(thing).append(kPainted))) continue;
        if (real->second < count && plain->second < count && number < count) g_real_things.push_back({real->second, plain->second, number});
    }
    g_painted_from = items;
    return true;
}

void paint_things(bool on) {
    const uint32_t table = item_table();
    if (!ok(table, 16)) return;
    const uint32_t by_number = ld32(table + 8);
    for (const Thing& t : g_real_things) {
        const uint32_t real = ld32(by_number + 4 * t.real), like = ld32(by_number + 4 * (on ? t.painted : t.replica));
        for (uint32_t at = kItemPaint; at < kItemPaint + kItemPaintSize; at += 4)
            if (ld32(real + at) != ld32(like + at)) st32(real + at, ld32(like + at));
    }
}

void fill(uint32_t pouch) {
    const uint32_t most = ld32(pouch + kMostPaint);
    for (uint32_t colour = 0; colour < kColours; colour++) raise(pouch + kPaint + colour * 4, most);
}

void colour_in(uint32_t card) {
    for (uint32_t end = card + kCardPlaces * 2; card < end; card += 2)
        if (const uint32_t number = ld16(card); number < g_painted.size() && g_painted[number]) st16(card, g_painted[number]);
}
}

std::string patch() {
    char text[4096];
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
_PaintChanged:
mflr r9
bl import.paintsplash.PaintKept
mtlr r9
blr
_PaintShown:
mflr r9
bl import.paintsplash.PaintFree
mtlr r9
stwu r1, -0x20(r1)
b 0x%08X
_PaintUsed:
mflr r9
bl import.paintsplash.PaintFree
mtlr r9
mflr r0
b 0x%08X
_KamekComes:
bl import.paintsplash.KamekComes
cmpwi r3, 0
b 0x%08X
0x%08X = b _CoinsAdded
0x%08X = b _CoinsSet
0x%08X = b _PaintChanged
0x%08X = b _PaintShown
0x%08X = b _PaintUsed
0x%08X = b _KamekComes
)ASM", release::code(0x02212230), release::code(0x02212294), release::code(0x02181270), release::code(0x021814D0), release::code(0x022CB468), release::code(0x0221222C), release::code(0x02212290),
             release::code(0x02212320), release::code(0x0218126C), release::code(0x021814CC), release::code(0x022CB464));
    return text;
}

void enable(bool on) { g_on = on; }
void keep_coins(bool on) { g_coins = on; }
void keep_paint(bool on) { g_paint = on; }
void paint_cards(bool on) { g_cards = on; }
void paint_real_things(bool on) { g_things = on; }
bool paints_cards() { return cards(); }
void keep_kamek_away(bool on) { g_no_kamek = on; }

void on_swap() {
    using namespace game_state;
    const uint32_t state = now(), pouch = ld32(kPouch);
    if (state & kTitle || !ok(pouch, kPouchSize)) return;
    if (coins() && state & (kPlaying | kBattle | kWorldMap)) {
        raise(pouch + kCoins, kMostCoins);
        raise(pouch + kCollected, kMostCollected);
    }
    if (paint() && state & (kPlaying | kBattle | kWorldMap)) fill(pouch);
    if (state & (kReady | kWorldMap) && !(state & (kMenu | kBattle | kCutout)) && painted_numbers()) {
        if (cards()) colour_in(pouch + kCards);
        paint_things(things());
    }
}

HLE(paintsplash, CoinsKept) {
    if (coins()) c->r[8] = c->r[11] = kMostCoins;
}

HLE(paintsplash, PaintKept) {
    if (paint()) fill(c->r[3]);
}

HLE(paintsplash, PaintFree) {
    if (paint())
        for (int colour = 1; colour <= 3; colour++) c->f[colour].ps0 = c->f[colour].ps1 = 0;
}

HLE(paintsplash, KamekComes) {
    if (g_on.load(std::memory_order_relaxed) && g_no_kamek.load(std::memory_order_relaxed)) c->r[3] = 0;
}
}
