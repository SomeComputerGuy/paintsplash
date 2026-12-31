#include "battle_marks.h"

#include <algorithm>
#include <array>
#include <cstring>

#include "button_pictures.h"
#include "card_piles.h"
#include "game_state.h"
#include "hard_mode.h"
#include "hp_bars.h"
#include "release.h"
#include "runtime.h"
#include "savestate.h"

namespace battle_marks {
const char* const kPatch = R"ASM([ColorSplashUSv0]
moduleMatches = 0x7467d6cf
0x02633B28 = bla import.battle_marks.Text
0x02187F74 = bla import.battle_marks.BattleEnds
[ColorSplashEUv0]
moduleMatches = 0xca6b9a52
0x02633C04 = bla import.battle_marks.Text
0x02187F88 = bla import.battle_marks.BattleEnds
)ASM";

namespace {
using Button = button_pictures::Slot;
using enum button_pictures::Slot;
constexpr Button kButtons = kSlots;
enum Font { kRound, kBlock };
using Marks = std::array<std::string, kButtons>;

struct Label {
    const char* name;
    Button button;
    Font font;
    Button also = kButtons;
};
constexpr Label kLabels[] = {
    {"btlBtn_00", kZL, kRound}, {"btlBtn_01", kB, kRound}, {"btlBtn_02", kB, kRound}, {"btlBtn_03", kL, kBlock, kR}, {"btlBtn_05", kUp, kBlock},
    {"btlBtn_05_01", kUp, kBlock}, {"btlBtn_06", kUp, kBlock}, {"btlBtn_07", kZR, kRound}, {"btlBtn_08", kUp, kBlock}, {"btlBtn_11", kZL, kRound},
    {"btlBtn_12", kZL, kRound}, {"btlBtn_13", kB, kRound}, {"MainMenu_09", kY, kRound}, {"btlSlot_Front", kL, kBlock},
    {"btlSlot_Slow", kL, kBlock}, {"btlSlot_Stop", kA, kBlock},
    {"UI_Janken_01", kUp, kBlock}, {"UI_Janken_02", kZR, kRound}, {"UI_Quiz_01", kUp, kBlock}, {"UI_Quiz_02", kZL, kRound}, {"UI_Quiz_04", kZR, kRound}};

struct Part {
    const char *part, *slot, *label;
    int style;
    double width;
};
constexpr double kSmall = 144;
constexpr Part kParts[] = {
    {"l_BtnAgain", "pTxt", "btlBtn_01", 0, kSmall}, {"l_BtnBack", "pTxt", "btlBtn_02", 0, kSmall}, {"l_BtnSelBack", "pTxt", "btlBtn_02", 0, kSmall},
    {"l_BtnPntBack", "pTxt", "btlBtn_02", 0, kSmall}, {"l_BtnSort", "pTxt", "MainMenu_09", 0, kSmall},
    {"l_BtnSlot", "pTxtSlot", "btlBtn_03", 1, 300}, {"l_BtnSlot", "pTxtSlotSdw", "btlBtn_03", 1, 300},
    {"l_BtnPaintOK", "pTxt", "btlBtn_06", 2, 410}, {"l_BtnPaintOK", "pTxtSdw", "btlBtn_06", 2, 410},
    {"l_TxtFlick", "pTxt", "btlBtn_08", 2, 672}, {"l_TxtFlick", "pTxtSdw", "btlBtn_08", 2, 672}};
constexpr Part kSpinParts[] = {
    {"l_BtnSlotFront", "pTxt", "btlSlot_Front", 1, 200}, {"l_BtnSlotFront", "pTxtSdw", "btlSlot_Front", 1, 200}, {"l_BtnSlotSlow", "pTxt", "btlSlot_Slow", 1, 200},
    {"l_BtnSlotSlow", "pTxtSdw", "btlSlot_Slow", 1, 200}, {"l_SlotTouch", "pTxt", "btlSlot_Stop", 1, 380}, {"l_SlotTouch", "pTxtSdw", "btlSlot_Stop", 1, 380}};

struct Glyph {
    const char* name;
    char16_t round;
    char16_t block;
};
constexpr Glyph kGlyphs[] = {
    {"A", 0xE000}, {"B", 0xE001}, {"X", 0xE002}, {"Y", 0xE003}, {"L", 0xE052}, {"R", 0xE053}, {"ZL", 0xE054}, {"ZR", 0xE055}, {"\u2212", 0xE046, u'-'}, {"+", 0xE045, u'+'},
    {"\u2715", 0xD7, 0xD7}, {"\u25CB", 0, 0x25CB}, {"\u25A1", 0, 0x25A1}, {"\u25B3", 0, 0x25B3},
    {"\u2191", 0x2191, 0x2191}, {"\u2193", 0x2193, 0x2193}, {"\u2190", 0x2190, 0x2190}, {"\u2192", 0x2192, 0x2192}};

constexpr char16_t kShoulders = 0xE052, kLastShoulder = 0xE055;
constexpr uint32_t kUiLayout = 0x288, kUiTurns = 0x190, kUiCards = 0x668, kUiCursor = 0x6C4, kUiLooking = 0x8DB, kUiBattle = 0x14;
constexpr uint32_t kLongest = 120, kCallerSaved = 652;

const release::Data kUi{0x100B5F44}, kAlign{0x10092A74};
const release::Code kSetText{0x02633A30}, kFree{0x0262F958}, kIsShown{0x0263192C}, kCardOf{0x02130128}, kThingOf{0x022035BC}, kCardName{0x0218988C}, kNamed{0x021899A8}, kNamedInRing{0x0260BF3C}, kNamedInQuiz{0x02610D10}, kSortInMenu{0x0241E610}, kSortInShop{0x0261F110};

Marks g_marks;
bool g_stale = false;
uint32_t g_spin = 0;

bool ok(uint32_t p) { return p >= mem::kMem2Start && p <= mem::kMem2End - 0x2000 && !(p & 3); }

uint32_t name(const char* s, int at) {
    static const uint32_t names = mem::host_alloc(3 * 32);
    mem::write_cstr(names + 32 * at, s, 32);
    return names + 32 * at;
}

void set_text(Cpu* c, uint32_t layout, const char* part, const char* slot, const char* label, int style, double width) {
    c->f[1].ps0 = c->f[1].ps1 = width;
    guest_call(c, kSetText, {layout, name(part, 0), name(slot, 1), name(label, 2), ld32(kAlign), (uint32_t)style, 0, ~0u});
}

void refresh(Cpu* c, uint32_t ui) {
    const uint32_t layout = ui + kUiLayout, battle = ld32(ui + kUiBattle);
    if (!ok(battle)) return;
    for (const Part& p : kParts) set_text(c, layout, p.part, p.slot, p.label, p.style, p.width);
    for (const Part& p : kSpinParts)
        if (g_spin) set_text(c, g_spin, p.part, p.slot, p.label, p.style, p.width);
    set_text(c, layout, "l_BtnTvMonitor", "pTxt", ld8(ui + kUiLooking) ? "btlBtn_13" : "btlBtn_07", 0, kSmall);
    set_text(c, layout, "l_BtnEscape", "pTxt", guest_call(c, kIsShown, {ui + kUiTurns, name("l_CookCount", 0)}) ? "btlBtn_12" : ld8(battle + 0x3D) ? "btlBtn_11" : "btlBtn_00", 0, kSmall);
    for (const char* slot : {"pTxt", "pTxtSdw"}) set_text(c, layout, "l_BtnSetOK", slot, (int)ld32(battle + 0x1C) > 1 ? "btlBtn_05_01" : "btlBtn_05", 1, 280);
    const uint32_t cards = ui + kUiCards, cursor = ld32(ui + kUiCursor), count = (ld32(cards + 8) - ld32(cards + 4)) / 4;
    if (!ok(ld32(cards + 4)) || cursor >= count) return;
    const uint32_t card = ld32(guest_call(c, kCardOf, {cards, cursor})), thing = ok(card) ? guest_call(c, kThingOf, {ld32(card + 0xE0)}) : 0;
    if (ok(thing)) guest_call(c, kCardName, {ui, ld32(thing), ld32(card + 0x100) >> 2 & 1});
}

const Label* label_of(uint32_t name, uint32_t caller) {
    static constexpr Label kCard{"", kX, kRound};
    if (caller == kNamed || caller == kNamedInRing || caller == kNamedInQuiz) return &kCard;
    if (caller == kSortInMenu || caller == kSortInShop) return nullptr;
    for (const Label& l : kLabels)
        if (!strcmp(l.name, (const char*)ppc_ptr(name))) return &l;
    return nullptr;
}

std::u16string drawn(Button button, Font font) {
    const std::string& mark = g_marks[button];
    if (!mark.empty() && font == kRound)
        if (const char16_t sign = button_pictures::glyph(button)) return {sign};
    for (const Glyph& g : kGlyphs) {
        if (mark != g.name) continue;
        const bool lacks = release::id() == release::Id::CS_JPN && g.round >= kShoulders && g.round <= kLastShoulder;
        const char16_t c = font == kBlock ? g.block : lacks ? 0 : g.round;
        if (c) return {c};
        if ((uint8_t)mark[0] >= 0x80) return {};
    }
    return {mark.begin(), mark.end()};
}
}

void update(Cpu* c, bool buttons_used) {
    static unsigned loads = 0;
    static uint64_t look = 0;
    Marks marks;
    if (buttons_used && (game_state::now() & game_state::kOffTv)) marks = button_pictures::look().names;
    if (marks != g_marks) g_marks = marks, g_stale = true;
    if (const uint64_t now = button_pictures::key(); now != look) look = now, g_stale = true;
    if (const unsigned n = ss::load_count(); n != loads) loads = n, g_stale = true, g_spin = 0;
    if (!(game_state::now() & game_state::kBattle)) g_spin = 0;
    if (!g_stale) return;
    const uint32_t state = game_state::read(), ui = ld32(kUi);
    if (state & (game_state::kChoosing | game_state::kLooking) && ok(ui)) refresh(c, ui);
    else if (state & game_state::kBattle) return;
    g_stale = false;
}

HLE(battle_marks, Text) {
    static const uint32_t text = mem::host_alloc(2 * kLongest + 2);
    const uint32_t game_text = c->r[3];
    const Label* label = label_of(c->r[27], ld32(c->r[1] + kCallerSaved));
    if (label && !strncmp(label->name, "btlSlot", 7)) g_spin = c->r[25];
    c->r[5] = 0;
    const uint32_t pile = card_piles::text(c->r[25]);
    if (const uint32_t ours = pile ? pile : hard_mode::text(c->r[25])) {
        c->r[3] = ours;
        return;
    }
    std::u16string s = label ? drawn(label->button, label->font) : u"";
    if (s.empty()) return;
    if (label->also != kButtons) {
        const std::u16string other = drawn(label->also, label->font);
        if (other.empty()) return;
        s += u" + " + other;
    }
    // The game shrinks a label only to the box it finds for it, and at the first writing there is none yet: this is SetText's own width
    if (c->f[29].ps0 == 0) {
        const Part* part = std::find_if(std::begin(kParts), std::end(kParts), [&](const Part& p) { return !strcmp(p.label, label->name); });
        const double width = part != std::end(kParts) ? part->width : label->font == kRound && !strncmp(label->name, "btlBtn", 6) ? kSmall : 0;
        c->f[29].ps0 = c->f[29].ps1 = width;
    }
    s += u' ';
    for (uint32_t p = game_text; s.size() < kLongest && ld16(p); p += 2) s += (char16_t)ld16(p);
    for (size_t i = 0; i <= s.size(); i++) st16(text + 2 * i, s.c_str()[i]);
    c->r[3] = text;
}

HLE(battle_marks, BattleEnds) {
    const uint32_t layout = c->r[3];
    card_piles::battle_ends(c);
    hard_mode::battle_ends(c);
    hp_bars::battle_ends(c);
    guest_call(c, kFree, {layout});
}
}
