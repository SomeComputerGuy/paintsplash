#include "card_upgrades.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <map>

#include "cheats.h"
#include "game_state.h"
#include "release.h"
#include "reshuffled.h"
#include "runtime.h"
#include "savestate.h"

namespace card_upgrades {
namespace {
constexpr uint32_t kSlots = 99, kCoins = 252, kDeck = 280, kPouchSize = 2520;
constexpr uint32_t kItemSize = 88, kItemWeapon = 8, kItemSells = 22, kItemRed = 26, kItemGreen = 28, kItemBlue = 30, kItemName = 36, kItemNumber = 80, kItemFlags = 84;
constexpr uint32_t kBattleCard = 4;
constexpr uint32_t kWeaponSize = 272, kWeaponCount = 12, kWeaponPower = 60, kWeaponPainted = 64, kWeaponScript = 240, kWeaponAttack = 244;
constexpr uint32_t kShopCards = 144, kShopCursor = 160, kWindowMessage = 17, kWindowText = 168;
constexpr uint32_t kLongest = 160;

const release::Data kPouch{0x100B5F54}, kTexts{0x100B5F68}, kTalk{0x100B5F7C};
const release::Code kItem{0x022035BC}, kWeapon{0x021EC5D4}, kAddCoins{0x02212208}, kShopCard{0x02625C28}, kText{0x024389F4}, kAnswer{0x025E50E0};

const char16_t* const kQuestions[][2] = {
    {u"てもちのカードを\u3000うりますか？", u"コイン：+"},
    {u"No room! Trade in your old card?", u"Coins: +"},
    {u"Plein ! Céder ton ancienne carte ?", u"Pièces : +"},
    {u"Voll! Deine alte Karte eintauschen?", u"Münzen: +"},
    {u"Pieno! Cambiare la vecchia carta?", u"Monete: +"},
    {u"¡Lleno! ¿Cambiar tu carta vieja?", u"Monedas: +"},
    {}, {},
    {u"Geen plek! Je oude kaart inruilen?", u"Munten: +"},
    {u"Cheio! Trocar a tua carta antiga?", u"Moedas: +"},
    {u"Нет места! Сдать старую карту?", u"Монеты: +"}};

constexpr char16_t kYesNo[] = {14, 3, 0, 20, 0, 1, 0, 300, 10, u'y', u'e', u's', u'n', u'o'};

struct Card {
    std::string family;
    uint32_t power = 0;
    bool painted = false;
};

struct Trade {
    int slot = -1;
    uint32_t coins = 0;
};

std::atomic<bool> g_on{true};
bool g_asks = false;
unsigned g_loads = 0;
std::u16string g_question;

bool ok(uint32_t p, uint32_t size) { return p >= mem::kMem2Start && p <= mem::kMem2End - size && !(p & 3); }

int16_t half(uint32_t at) { return (int16_t)ld16(at); }

std::string cstr(uint32_t p) { return p >= mem::kMem2Start && p < mem::kMem2End - 64 ? mem::read_cstr(p) : ""; }

uint32_t pouch() {
    const uint32_t p = ld32(kPouch);
    return ok(p, kPouchSize) ? p : 0;
}

uint32_t slot_at(int slot) { return pouch() + kDeck + 2 * slot; }

bool full() {
    if (!pouch()) return false;
    for (uint32_t i = 0; i < kSlots; i++)
        if (!ld16(slot_at(i))) return false;
    return true;
}

Card card(Cpu* c, uint32_t number) {
    const uint32_t item = guest_call(c, kItem, {number});
    if (!ok(item, kItemSize) || ld32(item + kItemFlags) != kBattleCard || !ok(ld32(item + kItemWeapon), 20)) return {};
    const uint32_t weapon = guest_call(c, kWeapon, {ld32(ld32(item + kItemWeapon) + 16)});
    if (!ok(weapon, kWeaponSize)) return {};
    const bool worn = cstr(ld32(weapon + kWeaponAttack)) == "attack_small";
    return {cstr(ld32(weapon + kWeaponScript)) + (worn ? " worn" : ""), (ld32(weapon + kWeaponPower) + ld32(weapon + kWeaponPainted)) * ld32(weapon + kWeaponCount),
            cheats::paints_cards() || half(item + kItemRed) > 0 || half(item + kItemGreen) > 0 || half(item + kItemBlue) > 0};
}

int weaker(Cpu* c, uint32_t number) {
    if (!g_on.load(std::memory_order_relaxed) || !full() || game_state::read() & game_state::kBattle) return -1;
    if (reshuffled::unpaints_cards()) {
        uint32_t plain = 0;
        if (cheats::is_unpainted_of(number, &plain)) number = plain;
    }
    const Card comes = card(c, number);
    if (comes.family.empty()) return -1;
    std::map<uint32_t, Card> cards;
    const Card* worst = nullptr;
    int slot = -1;
    for (uint32_t i = 0; i < kSlots; i++) {
        const uint32_t held = ld16(slot_at(i));
        const auto [at, first] = cards.try_emplace(held);
        if (!first) continue;
        at->second = card(c, held);
        const Card& has = at->second;
        if (has.family != comes.family || has.power > comes.power || has.painted > comes.painted || (has.power == comes.power && has.painted == comes.painted)) continue;
        if (worst && (has.power > worst->power || (has.power == worst->power && has.painted >= worst->painted))) continue;
        worst = &has;
        slot = i;
    }
    return slot;
}

uint32_t offered(Cpu* c, uint32_t shop) {
    const uint32_t ptr = guest_call(c, kShopCard, {shop + kShopCards, ld32(shop + kShopCursor)});
    if (!ok(ptr, 4)) return 0;
    const uint32_t off = ld32(ptr);
    return ok(off, 20) ? off : 0;
}

Trade trade(Cpu* c, uint32_t shop) {
    const uint32_t off = offered(c, shop);
    if (!off) return {};
    const int slot = weaker(c, ld32(off + 12));
    if (slot < 0 || !pouch()) return {};
    const uint32_t item = guest_call(c, kItem, {ld16(slot_at(slot))});
    if (!ok(item, kItemSize)) return {};
    const int coins = half(item + kItemSells);
    return coins > 0 ? Trade{slot, (uint32_t)coins} : Trade{};
}

bool can_pay(Cpu* c, uint32_t shop) {
    const uint32_t p = pouch(), off = offered(c, shop);
    if (!p || !off) return false;
    const uint32_t item = ld32(off + 16);
    return ok(item, kItemSize) && (int32_t)ld32(p + kCoins) >= cheats::shop_price(item);
}

void ask(Cpu* c, const Trade& t) {
    uint32_t lang = system_language();
    if (lang >= std::size(kQuestions) || !kQuestions[lang][0]) lang = 1;
    const char16_t* const* question = kQuestions[lang];
    g_question = question[0];
    g_question += u'\n';
    const uint32_t item = pouch() ? guest_call(c, kItem, {ld16(slot_at(t.slot))}) : 0;
    const uint32_t name = ok(item, kItemSize) ? guest_call(c, kText, {ld32(kTexts), ld32(item + kItemName)}) : 0;
    if (name >= mem::kMem2Start && name < mem::kMem2End - 2 && !(name & 1))
        for (uint32_t p = name; p < mem::kMem2End - 2 && g_question.size() < kLongest / 2 && ld16(p); p += 2) g_question += (char16_t)ld16(p);
    g_question += u'\n';
    g_question += question[1];
    for (char d : std::to_string(t.coins)) g_question += (char16_t)d;
    g_question.append(kYesNo, std::size(kYesNo));
    g_asks = true;
    g_loads = ss::load_count();
}
}

std::string patch() {
    std::string text = R"ASM([CardUpgrades]
moduleMatches = 0x7467d6cf, 0xca6b9a52
.origin = codecave
_CardFits:
mflr r0
stw r0, 4(r1)
stwu r1, -8(r1)
bl import.paintsplash.CardFits
addi r1, r1, 8
lwz r0, 4(r1)
mtlr r0
blr
_ShopTrades:
stwu r1, -32(r1)
stw r0, 12(r1)
mflr r0
stw r0, 16(r1)
mfcr r0
stw r0, 20(r1)
stw r3, 24(r1)
bl import.paintsplash.ShopTrades
cmpwi r3, 0
bne _ShopSells
lwz r3, 24(r1)
lwz r0, 20(r1)
mtcrf 0xFF, r0
lwz r0, 16(r1)
mtlr r0
lwz r0, 12(r1)
addi r1, r1, 32
lbz r9, 0x144(r31)
b @02623734
_ShopSells:
lwz r0, 16(r1)
mtlr r0
addi r1, r1, 32
li r0, 5
stw r0, 0x38(r31)
addi r25, r31, 0x134
b @02623394
@022C7618 = b _CardFits
@022C77DC = bla import.paintsplash.CardComes
@026232A4 = bla import.paintsplash.ShopHasRoom
@025E91D8 = bla import.paintsplash.ShopQuestion
@02623730 = b _ShopTrades
)ASM";
    for (size_t at = 0; (at = text.find('@', at)) != std::string::npos;) {
        char address[16];
        snprintf(address, sizeof address, "0x%08X", release::code(strtoul(text.substr(at + 1, 8).c_str(), nullptr, 16)));
        text.replace(at, 9, address);
    }
    return text;
}

void enable(bool on) { g_on = on; }

HLE(paintsplash, CardFits) {
    const uint32_t item = c->r[4];
    c->r[3] = !full() || (ok(item, kItemSize) && weaker(c, ld32(item + kItemNumber)) >= 0);
}

HLE(paintsplash, CardComes) {
    const uint32_t number = c->r[3];
    if (const int slot = weaker(c, number); slot >= 0) st16(slot_at(slot), 0);
    c->r[4] = number;
}

HLE(paintsplash, ShopHasRoom) {
    g_asks = false;
    const uint32_t shop = c->r[31];
    const Trade t = full() ? trade(c, shop) : Trade{};
    const bool pays = t.slot < 0 || can_pay(c, shop);
    if (t.slot >= 0 && pays) ask(c, t);
    c->r[3] = !full() || !pays;
}

HLE(paintsplash, ShopQuestion) {
    static const uint32_t text = mem::host_alloc(2 * kLongest);
    const uint32_t window = c->r[29];
    c->r[4] = ld32(window + kWindowText);
    if (!g_asks || strcmp((const char*)ppc_ptr(window + kWindowMessage), "PanelShop_PanelFull")) return;
    for (size_t i = 0; i <= g_question.size(); i++) st16(text + 2 * i, g_question.c_str()[i]);
    c->r[4] = text;
}

HLE(paintsplash, ShopTrades) {
    const uint32_t shop = c->r[31];
    const bool yes = g_asks && g_loads == ss::load_count() && !guest_call(c, kAnswer, {ld32(kTalk)});
    g_asks = false;
    const Trade t = yes && can_pay(c, shop) ? trade(c, shop) : Trade{};
    if (t.slot >= 0) {
        guest_call(c, kAddCoins, {pouch(), t.coins});
        st16(slot_at(t.slot), 0);
    }
    c->r[3] = t.slot >= 0;
}
}
