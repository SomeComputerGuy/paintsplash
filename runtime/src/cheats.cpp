#include "cheats.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "game_state.h"
#include "hard_mode.h"
#include "release.h"
#include "reshuffled.h"
#include "runtime.h"
#include "savestate.h"
#include "script_name.h"

namespace cheats {
namespace {
constexpr uint32_t kCoins = 252, kCollected = 1032, kPouchSize = 2520;
constexpr uint32_t kMostCoins = 9999, kMostCollected = 10000;
constexpr uint32_t kCards = 280, kCardPlaces = 99, kItems = 184, kItemNumber = 80, kMostItems = 4096;
constexpr uint32_t kItemPaint = 24, kItemPaintSize = 8;
constexpr uint32_t kPaint = 260, kMostPaint = 276, kColours = 3;
constexpr std::string_view kPainted = "_100", kCard = "PNL_", kReplica = "PNL_SMPL_";
const release::Data kPouch{0x100B5F54}, kField{0x100B5EEC}, kPlayers{0x100B5EF0};
constexpr uint32_t kShopState = 0x38, kShopOffers = 0x84, kShopPrices = 0x4C, kShopFirst = 0x94, kShopEnd = 0x98, kShopPlaces = 66, kShopOpens = 2, kOfferItem = 16, kItemPrice = 20;
const release::Data kAlign{0x10092A74}, kPriceText{0x10090B44}, kPriceLabel{0x10090BDC};
constexpr uint32_t kCardSlots = 0x41C, kCleared = 0x60, kCourse = 4, kBowsersCastle = 0x4B50 /* KP */, kForbidden = 0xD38, kLeaving = 0x100;
const release::Code kSetText{0x02633A30}, kIsOnSale{0x0261EB0C};
constexpr uint32_t kDealerState = 0x38, kDealerCells = 0xD8, kDealerNextCells = 0xE8, kDealerPage = 0xFC, kDealerFirst = 0x104, kDealerEnd = 0x108, kDealerThing = 0x110, kDealerPrice = 0x118, kDealerPlaces = 10, kDealerOpens = 30, kDealerTurnsPage = 60, kGamePad = 0x647263;
const release::Data kDealerLabel{0x10091540};
const release::Code kSetDigits{0x026284E0};
constexpr int kPlenty = 100000;
constexpr uint32_t kTag = 14, kTagSize = 4, kTalkTag = 3, kAsks = 0, kLine = 0x102, kLineAt = 0x19EC;
constexpr uint32_t kHp = 244, kMostHp = 248, kUnitMostHp = 484, kUnitHp = 492, kUnits = 132, kFirstUnit = 24, kAttackAmount = 4716, kAttackScript = 256;
constexpr std::string_view kMushroom = "btl/player/as_btl_kinoko";
const release::Data kBattles{0x100B5F40}, kPeople{0x100B5F00}, kWonThings{0x100B33D8};
const release::Data kRating{0x100B34A0}, kRatingIsSet{0x100B34A8};
constexpr uint32_t kExcellent = 7;
constexpr uint32_t kGuardForbidden = 45, kAttackKind = 4468, kFrog = 10478, kTail = 10481, kHelmet = 10475;
const release::Code kGuards{0x02120DF8}, kStartGuard{0x02120558}, kStartFrog{0x02120054}, kStartTail{0x0212019C}, kStartHelmet{0x02120298}, kSuitWorks{0x021C0C38};
constexpr uint32_t kNotDrawnYet = ~0u;
constexpr uint32_t kBattleStart = 160, kHammered = 1, kJumpedOn = 2, kSetMusic = 16, kSetEvent = 36, kResult = 40, kWon = 1, kForBattle = 64, kBackInPlace = 27;
constexpr std::string_view kBossMusic = "BOSS_";
const release::Code kBattleEnemy{0x022ED040}, kBattleSet{0x022EC234}, kHoldPlace{0x025DDE0C}, kSetNamed{0x021EC508}, kScriptText{0x0211E564};
constexpr uint32_t kSpinPrice = 0x20, kFacesPrice = 0x34, kSlowPrice = 0x38, kNumbersSize = 80, kBattleButtons = 0x288, kSpinButtons = 0x270, kButtonsReady = 2, kBattleMap = 0x90, kBattleEvent = 0x354, kHueysCoins = 10;
constexpr std::string_view kSpinLesson = "btl/event/as_btl_event_tn_ba_01", kLessons = "btl/event/as_btl_event_tn_";
const release::Data kBattleUi{0x100B5F44}, kAlignCoins{0x10092A78}, kSpinButton{0x1001EBFC}, kFacesButton{0x10020988}, kSlowButton{0x1002095C}, kButtonCoins{0x1001ED90}, kButtonShadow{0x1001EB04}, kCoinsLabel{0x1001EC14};
const release::Code kBattleNumbers{0x021EC81C};
std::atomic<bool> g_on{false}, g_coins{false}, g_paint{false}, g_cards{false}, g_no_kamek{false}, g_spin{false}, g_strike{false}, g_things{false}, g_shop{false}, g_fill_by_hearts{false}, g_fill_by_mushrooms{false}, g_keep_hp{false}, g_keep{false}, g_attacks{false}, g_blocks{false}, g_replicas{false}, g_stock{false}, g_copies{false}, g_spin_things{false}, g_leave{false}, g_flee{false};
std::atomic<int> g_scraps{1}, g_card_slots{1};
struct Thing {
    uint32_t real, replica, painted;
};
bool g_shop_free = false, g_dealer_free = false;
unsigned g_shop_loads = 0, g_dealer_loads = 0;
std::atomic<bool> g_free_spin{false};
bool g_spin_shown_free = false;
unsigned g_spin_loads = 0;
int g_healed = 0;
int g_seen_coins = 0;
std::mutex g_painted_mu;
std::vector<uint16_t> g_painted;
std::vector<uint16_t> g_unpainted;
std::vector<Thing> g_real_things;
uint32_t g_painted_from = 0;
unsigned g_painted_loads = ~0u;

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
    const unsigned loads = ss::load_count();
    if (items == g_painted_from && loads == g_painted_loads) return true;
    std::unordered_map<std::string_view, uint32_t> numbers;
    for (uint32_t n = 0; n < count; n++) {
        const uint32_t item = ld32(items + n * 4), name = ok(item, kItemNumber + 4) ? ld32(item) : 0;
        if (name >= mem::kMem2Start && name < mem::kMem2End - 0x40) numbers.emplace((const char*)ppc_ptr(name), ld32(item + kItemNumber));
    }
    g_painted.assign(count, 0);
    g_unpainted.assign(count, 0);
    for (const auto& [name, number] : numbers) {
        if (!name.ends_with(kPainted)) continue;
        const auto plain = numbers.find(name.substr(0, name.size() - kPainted.size()));
        if (plain != numbers.end() && plain->second < count && number < count) {
            g_painted[plain->second] = (uint16_t)number;
            g_unpainted[number] = (uint16_t)plain->second;
        }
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
    g_painted_loads = loads;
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

bool shop() { return g_on.load(std::memory_order_relaxed) && g_shop.load(std::memory_order_relaxed); }
bool buying() { return shop() && !(game_state::read() & game_state::kBattle); }

void show_prices(Cpu* c, uint32_t shop) {
    if (!ok(shop, kShopEnd + 4)) return;
    GuestVolatileGuard guard(c);
    static const uint32_t name = mem::host_alloc(16);
    const uint32_t first = ld32(shop + kShopFirst), end = first ? ld32(shop + kShopEnd) : 0, count = end > first ? (end - first) / 4 : 0;
    if (count && !ok(first, std::min(count, kShopPlaces) * 4)) return;
    for (uint32_t n = 0; n < count && n < kShopPlaces; n++) {
        const uint32_t offer = ld32(first + 4 * n), item = ok(offer, kOfferItem + 4) ? ld32(offer + kOfferItem) : 0;
        if (!ok(item, kItemPrice + 2)) continue;
        mem::write_cstr(name, ("l_Price" + std::to_string(n)).c_str(), 16);
        c->f[1].ps0 = c->f[1].ps1 = 0;
        guest_call(c, kSetText, {ld32(shop + kShopPrices), name, kPriceText, kPriceLabel, ld32(kAlign), 0, 0, (uint32_t)shop_price(item)});
    }
}

void show_dealer_prices(Cpu* c, uint32_t dealer) {
    const uint32_t table = item_table();
    if (!ok(table, 16) || !ok(dealer, kDealerPrice + 4)) return;
    GuestVolatileGuard guard(c);
    const uint32_t cells = ld32(dealer + (ld32(dealer + kDealerState) == kDealerTurnsPage ? kDealerNextCells : kDealerCells)), things = ld32(table + 8);
    if (!ok(cells, kDealerPlaces * 4) || !ok(things, 4)) return;
    const uint32_t first = ld32(dealer + kDealerFirst), end = first ? ld32(dealer + kDealerEnd) : 0, count = end > first ? (end - first) / 4 : 0;
    const uint32_t page = ld32(dealer + kDealerPage) * kDealerPlaces;
    if (page < count && !ok(first + 4 * page, std::min(count - page, kDealerPlaces) * 4)) return;
    for (uint32_t n = 0; n < kDealerPlaces && page + n < count; n++) {
        const uint32_t idx = ld32(first + 4 * (page + n));
        const uint32_t item = idx < kMostItems && ok(things + 4 * idx, 4) ? ld32(things + 4 * idx) : 0;
        if (ok(item, kItemPrice + 2)) guest_call(c, kSetDigits, {ld32(cells + 4 * n), kDealerLabel, (uint32_t)shop_price(item), kGamePad});
    }
    if (const int32_t thing = ld32(dealer + kDealerThing); thing >= 0 && (uint32_t)thing < kMostItems && ok(things + 4 * (uint32_t)thing, 4)) {
        const uint32_t item = ld32(things + 4 * (uint32_t)thing);
        if (ok(item, kItemPrice + 2)) st32(dealer + kDealerPrice, shop_price(item));
    }
}

char16_t zero(char16_t c) { return c >= u'0' && c <= u'9' ? u'0' : c >= u'\uFF10' && c <= u'\uFF19' ? u'\uFF10' : 0; }

uint32_t say_zero(uint32_t line, bool price) {
    std::u16string said;
    size_t from = 0, digits = 0;
    const auto free = [&] {
        if (digits > 1) said.replace(from, digits, 1, zero(said[from]));
        digits = 0;
    };
    for (uint32_t at = line; const char16_t c = ld16(at);) {
        uint32_t size = 1;
        if (c == kTag) {
            size = kTagSize + ld16(at + 6) / 2;
            if (ld16(at + 2) == kTalkTag && ld16(at + 4) == kAsks) free();
        } else if (zero(c)) {
            for (char16_t n; zero(n = ld16(at + 2 * size)) || ((n == u',' || n == u' ') && zero(ld16(at + 2 * size + 2)));) size++;
            from = said.size();
            digits = size;
        }
        for (const uint32_t end = at + 2 * size; at < end; at += 2) said += ld16(at);
    }
    if (price) free();
    for (size_t i = 0; i <= said.size(); i++) st16(line + 2 * i, said[i]);
    return said.size();
}

bool prices_change(bool& shown_free, unsigned& shown_loads) {
    const bool free = shop(), loaded = shown_loads != ss::load_count(), change = free != shown_free || loaded;
    shown_free = free;
    shown_loads = ss::load_count();
    return change;
}

void show_spin_prices(Cpu* c, uint32_t buttons, uint32_t spin_buttons) {
    GuestVolatileGuard guard(c);
    const uint32_t numbers = guest_call(c, kBattleNumbers, {});
    const uint32_t shown[][3] = {{buttons, kSpinButton, kSpinPrice}, {spin_buttons, kFacesButton, kFacesPrice}, {spin_buttons, kSlowButton, kSlowPrice}};
    for (const auto& [layout, button, price] : shown)
        for (uint32_t text : {(uint32_t)kButtonCoins, (uint32_t)kButtonShadow}) {
            c->f[1].ps0 = c->f[1].ps1 = 0;
            guest_call(c, kSetText, {layout, button, text, kCoinsLabel, ld32(kAlignCoins), 1, 0, ld32(numbers + price)});
        }
}

bool spin_lesson() {
    const uint32_t battles = ld32(kBattles), map = ok(battles, kBattleMap + 4) ? ld32(battles + kBattleMap) : 0;
    const uint32_t event = ok(map, kBattleEvent + 4) ? ld32(map + kBattleEvent) : 0;
    return event && mem::read_cstr(event) == kSpinLesson;
}

bool hearts() { return g_on.load(std::memory_order_relaxed) && g_fill_by_hearts.load(std::memory_order_relaxed); }

int filled(int amount) {
    const uint32_t pouch = ld32(kPouch);
    return hearts() && amount > 0 && ok(pouch, kPouchSize) ? std::max(amount, (int)(ld32(pouch + kMostHp) - ld32(pouch + kHp))) : amount;
}

bool mushrooms() { return g_on.load(std::memory_order_relaxed) && g_fill_by_mushrooms.load(std::memory_order_relaxed); }

bool unlimited() { return g_on.load(std::memory_order_relaxed) && g_keep_hp.load(std::memory_order_relaxed); }

uint32_t mario() {
    uint32_t at = ld32(kBattles);
    for (uint32_t step : {kUnits, kFirstUnit, 0u}) at = ok(at, step + 4) ? ld32(at + step) : 0;
    return ok(at, kUnitHp + 4) ? at : 0;
}

void refill(uint32_t pouch, bool battle) {
    if ((int32_t)ld32(pouch + kHp) > 0) raise(pouch + kHp, ld32(pouch + kMostHp));
    const uint32_t unit = battle ? mario() : 0;
    if (unit && ldf32(unit + kUnitHp) > 0) raise(unit + kUnitHp, ld32(unit + kUnitMostHp));
}

void set_rating() {
    const bool on = cheats::attacks_are_perfect();
    if (on == (ld8(kRatingIsSet) != 0)) return;
    st32(kRating, on ? kExcellent : 0);
    st8(kRatingIsSet, on);
}

release::Code best_guard(Cpu* c, uint32_t attack, uint32_t unit, uint32_t part) {
    const uint32_t kind = ld32(attack + kAttackKind);
    if (!guest_call(c, kSuitWorks, {part, 0})) return kStartGuard;
    if (ld8(unit + kFrog)) return kind & 0x400000 ? kStartGuard : kStartFrog;
    if (ld8(unit + kTail)) return kind & 0x101121 || (kind & 0x2008) == 0x2008 ? kStartGuard : kStartTail;
    const bool from_above = (kind & 0x4000001) == 1 || (kind & 0x4004108) == 8;
    return ld8(unit + kHelmet) && from_above ? kStartHelmet : kStartGuard;
}

// the row that describes the battle with the enemy Mario has met, and a text of such a row
uint32_t met_set(Cpu* c) {
    const uint32_t people = ld32(kPeople), enemy = people ? guest_call(c, kBattleEnemy, {people}) : 0;
    return enemy ? guest_call(c, kBattleSet, {enemy}) : 0;
}
std::string set_text(uint32_t set, uint32_t field) {
    const uint32_t text = ok(set, field + 4) ? ld32(set + field) : 0;
    return text ? mem::read_cstr(text) : "";
}

bool won_at_once(Cpu* c) {
    if (!g_on.load(std::memory_order_relaxed) || !g_strike.load(std::memory_order_relaxed)) return false;
    const uint32_t people = ld32(kPeople);
    if (!ok(people, kBattleStart + 4) || !ok(ld32(kBattles), kResult + 4)) return false;
    const uint32_t start = ld32(people + kBattleStart);
    if (start != kHammered && start != kJumpedOn) return false;
    return !set_text(met_set(c), kSetMusic).starts_with(kBossMusic);
}

void hurt(uint32_t unit, double hp) { stf32(unit + kUnitHp, unlimited() && unit == mario() ? ldf32(unit + kUnitMostHp) : hp); }
}

std::string patch() {
    char text[5120];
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
_ScrapsPicked:
mflr r9
bl import.paintsplash.ScrapsCounted
mtlr r9
b 0x%08X
0x%08X = b _CoinsAdded
0x%08X = b _CoinsSet
0x%08X = b _PaintChanged
0x%08X = b _PaintShown
0x%08X = b _PaintUsed
0x%08X = b _KamekComes
0x%08X = bla import.paintsplash.ShopStocks
0x%08X = bla import.paintsplash.ShopRuns
0x%08X = bla import.paintsplash.ShopShows
0x%08X = bla import.paintsplash.ShopChecks
0x%08X = bla import.paintsplash.ShopTakes
0x%08X = bla import.paintsplash.DealerRuns
0x%08X = bla import.paintsplash.DealerShows
0x%08X = bla import.paintsplash.DealerShows
0x%08X = bla import.paintsplash.DealerAsks
0x%08X = bla import.paintsplash.DealerAsks
0x%08X = bla import.paintsplash.CoinsSeen
0x%08X = bla import.paintsplash.CoinsLeft
0x%08X = bla import.paintsplash.CoinsPaid
0x%08X = bla import.paintsplash.LineSaid
0x%08X = bla import.paintsplash.PriceSaid
0x%08X = bla import.paintsplash.HeartShows
0x%08X = bla import.paintsplash.HeartHeals
0x%08X = bla import.paintsplash.MushroomHeals
0x%08X = bla import.paintsplash.HpChanges
0x%08X = bla import.paintsplash.MarioHit
0x%08X = bla import.paintsplash.MarioDrained
0x%08X = bla import.paintsplash.GuardJudged
0x%08X = bl _ScrapsPicked
0x%08X = bla import.paintsplash.BattleStarts
0x%08X = bla import.paintsplash.BattleSkipped
0x%08X = bla import.paintsplash.SpinPrices
0x%08X = bla import.paintsplash.SpinRuns
0x%08X = bla import.paintsplash.HueyPays
0x%08X = bla import.paintsplash.BattleCardSlots
0x%08X = bla import.paintsplash.LoadedBattleCardSlots
0x%08X = bla import.paintsplash.FieldBattleCardSlots
0x%08X = bla import.paintsplash.ScriptBattleCardSlots
0x%08X = bla import.paintsplash.MapBattleCardSlots
0x%08X = bla import.paintsplash.LeavesRoom
0x%08X = bla import.paintsplash.LeavesByButton
0x%08X = bla import.paintsplash.LeavesByAction
0x%08X = bla import.paintsplash.LeavesByMenu
0x%08X = bla import.paintsplash.LeavesByMenu
0x%08X = bla import.paintsplash.LeavesByHint
0x%08X = bla import.paintsplash.LeavesClearedLevel
0x%08X = bla import.paintsplash.FleeJudged
)ASM", release::code(0x02212230), release::code(0x02212294), release::code(0x02181270), release::code(0x021814D0), release::code(0x022CB468), release::code(0x02211048), release::code(0x0221222C), release::code(0x02212290),
             release::code(0x02212320), release::code(0x0218126C), release::code(0x021814CC), release::code(0x022CB464),
             release::code(0x0261F2FC), release::code(0x02621F7C), release::code(0x0261F3DC), release::code(0x0262332C), release::code(0x026233D0),
             release::code(0x026298DC), release::code(0x02628A64), release::code(0x02628B80), release::code(0x02629D4C), release::code(0x02629E10),
             release::code(0x0247563C), release::code(0x02475658), release::code(0x02475698), release::code(0x025E9214), release::code(0x025E3D58),
             release::code(0x022C4DF0), release::code(0x022C7354),
             release::code(0x0213D0E8),
             release::code(0x0231F770), release::code(0x0213DD40), release::code(0x02144274), release::code(0x0213C458), release::code(0x022C7374),
             release::code(0x022B3A28), release::code(0x022B3B08),
             release::code(0x021EC878), release::code(0x021A5830), release::code(0x024C43A4),
             release::code(0x022B3CDC), release::code(0x022B5580), release::code(0x02488CFC), release::code(0x0248875C), release::code(0x0263C93C),
             release::code(0x022B2068), release::code(0x022B26B8), release::code(0x0229C4F0), release::code(0x022A590C), release::code(0x0241D168), release::code(0x02571BBC), release::code(0x0241D14C), release::code(0x0213224C));
    return text;
}

void set_option(std::string_view name, int value) {
    static constexpr struct { std::string_view name; std::atomic<bool>* flag; } kFlags[] = {
        {"cheats", &g_on}, {"cheat_coins", &g_coins}, {"cheat_paint", &g_paint}, {"cheat_shop", &g_shop},
        {"cheat_cards", &g_cards}, {"cheat_things", &g_things}, {"cheat_kamek", &g_no_kamek}, {"cheat_spin", &g_spin},
        {"cheat_strike", &g_strike}, {"cheat_hearts", &g_fill_by_hearts}, {"cheat_mushrooms", &g_fill_by_mushrooms},
        {"cheat_hp", &g_keep_hp}, {"cheat_keep", &g_keep}, {"cheat_attack", &g_attacks}, {"cheat_block", &g_blocks},
        {"cheat_replicas", &g_replicas}, {"cheat_stock", &g_stock}, {"cheat_copies", &g_copies},
        {"cheat_spin_things", &g_spin_things}, {"cheat_leave_level", &g_leave}, {"cheat_flee", &g_flee},
    };
    if (hard_mode::set_option(name, value)) return;
    if (name == "cheat_scraps") {
        g_scraps = value == 2 || value == 5 || value == 10 ? value : 1;
        return;
    }
    if (name == "cheat_card_slots") {
        g_card_slots = std::clamp(value, 1, 4);
        return;
    }
    for (const auto& f : kFlags)
        if (f.name == name) {
            *f.flag = value != 0;
            reshuffled::set_option(name, value);
            return;
        }
    reshuffled::set_option(name, value);
}
int shop_price(uint32_t item) { return shop() ? 0 : (int16_t)ld16(item + kItemPrice); }
static bool leaves_any_level() {
    const uint32_t pouch = ld32(kPouch);
    return g_on.load(std::memory_order_relaxed) && g_leave.load(std::memory_order_relaxed) && ok(pouch, kPouchSize) && ld16(pouch + kCourse) != kBowsersCastle;
}
bool level_can_be_left(uint32_t field) {
    if (ld8(field + kCleared)) return true;
    const uint32_t players = ld32(kPlayers), list = ok(players, 0x10) ? ld32(players + 0xC) : 0, first = ok(list, 4) ? ld32(list) : 0, mario = ok(first, 8) ? ld32(first + 4) : 0;
    return leaves_any_level() && ok(mario, kForbidden + 4) && !(ld32(mario + kForbidden) & kLeaving);
}
bool enabled() { return g_on.load(std::memory_order_relaxed); }
bool attacks_are_perfect() { return g_on.load(std::memory_order_relaxed) && g_attacks.load(std::memory_order_relaxed); }
bool paints_cards() { return cards(); }
bool keeps_cards() { return g_on.load(std::memory_order_relaxed) && g_keep.load(std::memory_order_relaxed); }
bool keeps_hp() { return unlimited(); }
bool keeps_coins() { return coins(); }
bool keeps_paint() { return paint(); }
bool disables_kamek() { return g_on.load(std::memory_order_relaxed) && g_no_kamek.load(std::memory_order_relaxed); }
bool things_unlimited() { return g_on.load(std::memory_order_relaxed) && g_copies.load(std::memory_order_relaxed); }
bool spin_gives_things() { return g_on.load(std::memory_order_relaxed) && g_spin_things.load(std::memory_order_relaxed) && !spin_lesson(); }
bool replicas_are_real() { return g_on.load(std::memory_order_relaxed) && g_replicas.load(std::memory_order_relaxed); }
uint32_t mario_unit() { return mario(); }
uint32_t item_table_addr() { return item_table(); }
bool is_unpainted_of(uint32_t painted_id, uint32_t* plain_id_out) {
    std::lock_guard<std::mutex> lk(g_painted_mu);
    if (!painted_numbers() || painted_id >= g_unpainted.size() || !g_unpainted[painted_id]) return false;
    if (plain_id_out) *plain_id_out = g_unpainted[painted_id];
    return true;
}

void on_swap() {
    reshuffled::on_swap();
    hard_mode::on_swap();
    using namespace game_state;
    set_rating();
    g_free_spin.store(g_on.load(std::memory_order_relaxed) && g_spin.load(std::memory_order_relaxed), std::memory_order_relaxed);
    const uint32_t state = now(), pouch = ld32(kPouch);
    if (state & kTitle || !ok(pouch, kPouchSize)) return;
    if (coins() && state & (kPlaying | kBattle | kWorldMap)) {
        raise(pouch + kCoins, kMostCoins);
        raise(pouch + kCollected, kMostCollected);
    }
    if (paint() && state & (kPlaying | kBattle | kWorldMap)) fill(pouch);
    if (state & (kReady | kWorldMap) && !(state & (kMenu | kBattle | kCutout))) {
        std::lock_guard<std::mutex> lk(g_painted_mu);
        if (painted_numbers()) {
            if (cards()) colour_in(pouch + kCards);
            paint_things(things());
        }
    }
    if (unlimited() && state & (kPlaying | kBattle | kWorldMap)) refill(pouch, state & kBattle);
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

HLE(paintsplash, BattleStarts) {
    const bool won = won_at_once(c);
    if (won) {
        st32(ld32(kBattles) + kResult, kWon);
        st32(kWonThings, kNotDrawnYet);  // the cards of a battle on the world map stay in the list, only a played battle draws new ones
    }
    c->r[3] = won;
}

HLE(paintsplash, BattleSkipped) {
    {
        GuestVolatileGuard guard(c);
        for (uint32_t on : {1, 0}) guest_call(c, kHoldPlace, {on, kForBattle});
    }
    c->r[7] = kBackInPlace;
}

// how many cards Mario plays in a turn; the save keeps its own number. Huey's lessons are for the game's number: he wants every card
// painted, and more of them can need more paint than there is
static uint32_t card_slots(uint32_t pouch, uint32_t set) {
    const uint32_t saved = ld32(pouch + kCardSlots);
    const uint32_t wanted = g_on.load(std::memory_order_relaxed) ? g_card_slots.load(std::memory_order_relaxed) : 0;
    return wanted > saved && !set_text(set, kSetEvent).starts_with(kLessons) ? wanted : saved;
}
HLE(paintsplash, BattleCardSlots) { c->r[5] = card_slots(c->r[12], met_set(c)); }
HLE(paintsplash, LoadedBattleCardSlots) { c->r[8] = card_slots(c->r[8], met_set(c)); }
// battles a script starts, and those with the thief on the world map: they name their row themselves
HLE(paintsplash, FieldBattleCardSlots) { c->r[10] = card_slots(c->r[12], guest_call(c, kSetNamed, {guest_call(c, kScriptText, {c->r[24]})})); }
HLE(paintsplash, ScriptBattleCardSlots) { c->r[31] = card_slots(c->r[9], guest_call(c, kSetNamed, {guest_call(c, kScriptText, {c->r[25]})})); }
HLE(paintsplash, MapBattleCardSlots) { c->r[8] = card_slots(c->r[12], guest_call(c, kSetNamed, {c->r[4]})); }

HLE(paintsplash, ShopStocks) {
    const uint32_t offer = c->r[3], shop_task = c->r[27];
    const bool all = g_on.load(std::memory_order_relaxed) && g_stock.load(std::memory_order_relaxed);
    const auto on_sale = [&](uint32_t o) { return all || guest_call(c, kIsOnSale, {o}); };
    const auto number = [](uint32_t o) {
        const uint32_t item = ok(o, kOfferItem + 4) ? ld32(o + kOfferItem) : 0;
        return ok(item, kItemNumber + 4) ? ld32(item + kItemNumber) : 0;
    };
    bool sells = on_sale(offer);
    // with "Unpainted cards" a painted card gives way to its plain one; some are only sold painted
    if (uint32_t plain = 0; sells && reshuffled::unpaints_cards() && is_unpainted_of(number(offer), &plain))
        for (uint32_t at = ld32(shop_task + kShopOffers), end = ld32(shop_task + kShopOffers + 4); sells && at < end; at += 4)
            if (const uint32_t other = ld32(at); number(other) == plain && on_sale(other)) sells = false;
    c->r[3] = sells;
}

HLE(paintsplash, ShopRuns) {
    const uint32_t shop_task = c->r[31] = c->r[3];
    if (ok(shop_task, kShopEnd + 4) && ld32(shop_task + kShopState) >= kShopOpens && prices_change(g_shop_free, g_shop_loads)) show_prices(c, shop_task);
}

HLE(paintsplash, ShopShows) {
    g_shop_free = shop();
    g_shop_loads = ss::load_count();
    c->r[10] = shop_price(c->r[12]);
}
HLE(paintsplash, ShopChecks) { c->r[9] = shop_price(c->r[7]); }
HLE(paintsplash, ShopTakes) { c->r[7] = shop_price(c->r[6]); }

HLE(paintsplash, DealerRuns) {
    const uint32_t dealer = c->r[31] = c->r[3];
    if (ok(dealer, kDealerPrice + 4) && ld32(dealer + kDealerState) >= kDealerOpens && ok(item_table(), 16) && prices_change(g_dealer_free, g_dealer_loads))
        show_dealer_prices(c, dealer);
}

HLE(paintsplash, DealerShows) {
    g_dealer_free = shop();
    g_dealer_loads = ss::load_count();
    c->r[5] = shop_price(c->r[25]);
}
HLE(paintsplash, DealerAsks) { c->r[0] = shop_price(c->r[24]); }

HLE(paintsplash, SpinPrices) {
    c->r[0] = ld32(c->r[1] + 0x14);
    if (!g_free_spin.load(std::memory_order_relaxed)) return;
    static const uint32_t free = mem::host_alloc(kNumbersSize);
    for (uint32_t at = 0; at < kNumbersSize; at += 4)
        st32(free + at, at == kSpinPrice || at == kFacesPrice || at == kSlowPrice ? 0 : ld32(c->r[3] + at));
    c->r[3] = free;
}

HLE(paintsplash, SpinRuns) {
    const uint32_t spin = c->r[29], ui = ld32(kBattleUi);
    const bool free_spin = g_free_spin.load(std::memory_order_relaxed);
    if ((free_spin != g_spin_shown_free || g_spin_loads != ss::load_count()) && ok(spin, kSpinButtons + 4) && ok(ui, kBattleButtons + 4) && ld8(spin + kButtonsReady)) {
        g_spin_shown_free = free_spin;
        g_spin_loads = ss::load_count();
        show_spin_prices(c, ui + kBattleButtons, spin + kSpinButtons);
    }
    c->r[0] = 0;
}

HLE(paintsplash, HueyPays) { c->r[31] = g_free_spin.load(std::memory_order_relaxed) && spin_lesson() ? kHueysCoins : c->r[3]; }

HLE(paintsplash, CoinsSeen) {
    g_seen_coins = ld32(c->r[12] + kCoins);
    c->r[3] = g_seen_coins + (buying() || reshuffled::roshambo_free_entry(c) ? kPlenty : 0);
}
HLE(paintsplash, CoinsLeft) {
    if (reshuffled::roshambo_no_coins()) {
        const std::string fn = running_script_function(c);
        if (fn == "GetFightMoney") {
            const uint32_t pouch = ld32(kPouch);
            c->r[4] = ok(pouch, kPouchSize) ? ld32(pouch + kCoins) : (uint32_t)g_seen_coins;
            return;
        }
        if (fn == "TryPayCoin") {
            c->r[4] = (uint32_t)g_seen_coins;
            return;
        }
    }
    c->r[4] = (int)c->r[3] >= kPlenty / 2 ? std::max((int)c->r[3] - kPlenty, g_seen_coins) : c->r[3];
}
HLE(paintsplash, CoinsPaid) { c->r[4] = (int)c->r[3] < 0 && buying() ? 0 : c->r[3]; }

HLE(paintsplash, LineSaid) {
    if (shop()) say_zero(c->r[29] + kLine, false);
    st32(c->r[29] + kLineAt, c->r[30]);
}

HLE(paintsplash, PriceSaid) {
    if (shop()) c->r[3] = say_zero(ld32(c->r[28] + c->r[21]), true);
    c->r[0] = c->r[3] + 1;
}

HLE(paintsplash, HeartHeals) { c->r[4] = g_healed = filled((int8_t)c->r[4]); }
HLE(paintsplash, HeartShows) { c->r[5] = std::max((int)(int8_t)c->r[5], std::exchange(g_healed, 0)); }

HLE(paintsplash, MushroomHeals) {
    const uint32_t attack = c->r[27], unit = c->r[28];
    if (mushrooms() && mem::read_cstr(ld32(attack + kAttackScript)) == kMushroom) {
        const double hp = ldf32(unit + kUnitHp), most = ldf32(unit + kUnitMostHp);
        c->r[10] = std::max((int)c->r[10], (int)(most - hp));
        c->f[0].ps0 = c->f[0].ps1 = most;
    }
    st32(attack + kAttackAmount, c->r[10]);
}

HLE(paintsplash, HpChanges) {
    c->r[3] = ld32(kPouch);
    if (unlimited() && (int32_t)c->r[4] < 0) c->r[4] = 0;
}

HLE(paintsplash, MarioHit) { hurt(c->r[28], c->f[29].ps0); }
HLE(paintsplash, MarioDrained) { hurt(c->r[28], c->f[10].ps0); }

// Archipelago for Color Splash (MIT) found these places
// The start of a room forbids the button while the level is not cleared; scripts can forbid it too, and that stays.
HLE(paintsplash, LeavesRoom) { c->r[0] = ld8(c->r[30] + kCleared) || leaves_any_level(); }
HLE(paintsplash, LeavesByButton) { c->r[0] = level_can_be_left(c->r[3]); }
HLE(paintsplash, LeavesByAction) { c->r[11] = level_can_be_left(c->r[12]); }
HLE(paintsplash, LeavesByMenu) { c->r[0] = level_can_be_left(c->r[12]); }
HLE(paintsplash, LeavesByHint) { c->r[9] = level_can_be_left(c->r[12]); }

HLE(paintsplash, LeavesClearedLevel) {
    const uint32_t field = ld32(kField);
    c->cr[2] = !c->r[3] && !(ok(field, kCleared + 4) && level_can_be_left(field));
}

HLE(paintsplash, FleeJudged) {
    const bool always = g_on.load(std::memory_order_relaxed) && g_flee.load(std::memory_order_relaxed);
    c->cr[0] = always || (int32_t)c->r[3] < (int32_t)c->r[28];
}

HLE(paintsplash, GuardJudged) {
    const uint32_t guard = c->r[3], attack = c->r[27], unit = c->r[28], part = c->r[29];
    if (hard_mode::cannot_be_blocked(unit)) {
        c->r[3] = 0;
        return;
    }
    const bool on = g_on.load(std::memory_order_relaxed) && g_blocks.load(std::memory_order_relaxed);
    if (on && !ld8(guard + kGuardForbidden) && !guest_call(c, kGuards, {guard})) guest_call(c, best_guard(c, attack, unit, part), {guard});
    c->r[3] = guest_call(c, kGuards, {guard});
}

HLE(paintsplash, ScrapsCounted) {
    if (g_on.load(std::memory_order_relaxed)) c->r[4] *= g_scraps.load(std::memory_order_relaxed);
}
}
