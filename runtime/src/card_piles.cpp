#include "card_piles.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "game_state.h"
#include "hard_mode.h"
#include "release.h"
#include "runtime.h"
#include "savestate.h"

namespace card_piles {
namespace {
constexpr uint32_t kUiCards = 0x668, kUiWindow = 0x1C, kUiLayer = 0x18C, kUiLayout = 0x288;
constexpr uint32_t kChosen = 0x58, kCursor = 0x5C, kMode = 0x68, kMiddle = 0xB8, kScroll = 0xBC, kTouched = 0x134, kDragged = 0x138, kChooses = 1, kPlays = 2;
constexpr uint32_t kMoves = 4, kMovesEnd = 0x7C, kX = 4, kY = 0x1C, kZ = 0x34, kScale = 0x64, kFinger = 0x7C, kFingerEnd = 0xAC, kHintsEnd = 0xDC;
constexpr uint32_t kNumber = 0xDC, kShownNumber = 0xE0, kActor = 0xEC, kSlot = 0xF4, kMarks = 0x100, kRow = 0x120, kNever = 1 | 4;
constexpr uint32_t kFrom = 8, kTo = 0xC, kNow = 0x10, kSeen = 0xE4;
constexpr uint32_t kRecords = 0x25C, kRecord = 0x6C, kRecordCount = 0x2C28, kPaint = 0x3C, kPaintWords = 6;
constexpr uint32_t kInRow = 0, kCovered = 2, kFlies = 3;
constexpr uint32_t kMost = 200, kLayoutSize = 0x100, kTags = 14;
constexpr uint32_t kLayouts = mem::kFixedStart + 0xE000;
constexpr uint32_t kNames = kLayouts + kTags * kLayoutSize;
constexpr int kUnder = 2;
constexpr float kStepX = 5, kStepY = 4, kStepZ = 0.5f, kTagY = 92, kTagZ = 130, kTagScale = 1.4f, kTagRoom = 120;
constexpr double kTagWidth = 104;

const release::Data kUi{0x100B5F44}, kAlign{0x10092A74};
const release::Code kLayOut{0x02428EC0}, kUpdate{0x0242B884}, kNeighbour{0x0242C828}, kGoTo{0x024273E4}, kMoveTo{0x02424BD8}, kLetGo{0x02426240};
const release::Code kConstruct{0x0262F7E8}, kSetFile{0x0262FC28}, kLoad{0x0262FE84}, kFree{0x0262F958}, kShow{0x0263198C}, kHide{0x02631A74}, kPlace{0x02630AE4}, kModel{0x02414A40}, kSetText{0x02633A30};

struct Pile {
    uint32_t head;
    int covered;
};
struct Tag {
    uint32_t head = 0;
    int count = 0;
};

std::atomic<bool> g_on{false};
std::vector<uint32_t> g_heads;
std::vector<Pile> g_piles;
std::array<Tag, kTags> g_tags;
std::array<uint32_t, kTags> g_texts;
uint32_t g_taken = 0;
unsigned g_loads = 0;

bool ok(uint32_t p) { return p >= mem::kMem2Start && p <= mem::kMem2End - 0x3000 && !(p & 3); }
float f32(uint32_t at) { return (float)ldf32(at); }

uint32_t battle() {
    const uint32_t ui = ld32(kUi);
    return ok(ui) ? ui : 0;
}

struct Hand {
    uint32_t panel, first, count;
    explicit Hand(uint32_t p) : panel(p), first(ld32(p + 4)), count(ok(first) ? (ld32(p + 8) - first) / 4 : 0) {
        if (count > kMost) count = 0;
    }
    uint32_t operator[](uint32_t i) const { return i < count ? ld32(first + 4 * i) : 0; }
    int find(uint32_t card) const {
        for (uint32_t i = 0; i < count; i++)
            if ((*this)[i] == card) return (int)i;
        return -1;
    }
};

using Key = std::array<uint32_t, 3 + kPaintWords>;

Key key(uint32_t window, uint32_t card, uint32_t i) {
    Key k{ld32(card + kNumber), ld32(card + kShownNumber), ld32(card + kMarks)};
    if (ok(window) && i < ld32(window + kRecordCount))
        for (uint32_t w = 0; w < kPaintWords; w++) k[3 + w] = ld32(window + kRecords + i * kRecord + kPaint + 4 * w);
    return k;
}

void see(uint32_t card, bool seen) {
    if (const uint32_t actor = ld32(card + kActor); ok(actor)) st8(actor + kSeen, seen);
}

void call_move(Cpu* c, uint32_t card, float x, float y, float z, int frames) {
    c->f[1].ps0 = c->f[1].ps1 = x;
    c->f[2].ps0 = c->f[2].ps1 = y;
    c->f[3].ps0 = c->f[3].ps1 = z;
    guest_call(c, kMoveTo, {card, (uint32_t)frames});
}

void rest_finger(uint32_t card) {
    for (uint32_t axis = kFinger; axis < kFingerEnd; axis += kY - kX)
        for (uint32_t at : {kFrom, kTo, kNow}) stf32(card + axis + at, 0);
}

void shift(uint32_t card, uint32_t axis, float by) {
    for (uint32_t at : {kFrom, kTo, kNow}) stf32(card + axis + at, f32(card + axis + at) + by);
}

void follow(uint32_t card, uint32_t head, int depth) {
    const int under = std::min(depth, kUnder + 1);
    memcpy(ppc_ptr(card + kMoves), ppc_ptr(head + kMoves), kMovesEnd - kMoves);
    memcpy(ppc_ptr(card + kFingerEnd), ppc_ptr(head + kFingerEnd), kHintsEnd - kFingerEnd);
    rest_finger(card);
    shift(card, kX, kStepX * under);
    shift(card, kY, kStepY * under);
    shift(card, kZ, -kStepZ * under);
}

bool arrived(uint32_t card, uint32_t head) {
    const auto near = [&](uint32_t axis, float by) { return std::abs(f32(card + axis + kNow) - f32(head + axis + kNow) - by) < 1; };
    return near(kX, kStepX * (kUnder + 1)) && near(kY, kStepY * (kUnder + 1)) && std::abs(f32(card + kFinger + kNow)) < 1 && std::abs(f32(card + kFinger + kY - kX + kNow)) < 1;
}

void open_all(const Hand& hand) {
    for (uint32_t i = 0; i < hand.count; i++) {
        const uint32_t card = hand[i];
        if (!ok(card) || ld32(card + kRow) < kCovered) continue;
        st32(card + kRow, kInRow);
        see(card, true);
    }
    g_heads.clear();
    g_piles.clear();
    g_taken = 0;
}

void sort_into_piles(Cpu* c, const Hand& hand, uint32_t window) {
    struct Kind {
        Key key;
        uint32_t head;
        int covered = 0;
    };
    static std::vector<Kind> kinds;
    kinds.clear();
    if (g_taken) {
        const int at = hand.find(g_taken);
        if (at < 0 || ld32(hand.panel + kChosen) != (uint32_t)at) g_taken = 0;
    }
    const auto joins = [&](uint32_t card) {
        return ok(card) && card != g_taken && ld32(card + kSlot) == ~0u && ld32(card + kRow) != 1 && !(ld32(card + kMarks) & kNever);
    };
    const auto kind_of = [&](const Key& k) { return std::find_if(kinds.begin(), kinds.end(), [&](const Kind& have) { return have.key == k; }); };
    const uint32_t cursor = hand[ld32(hand.panel + kCursor)], dragged = hand[ld32(hand.panel + kDragged)];
    for (const bool before : {true, false})
        for (uint32_t i = 0; i < hand.count; i++) {
            const uint32_t card = hand[i];
            if (!joins(card) || (before && std::find(g_heads.begin(), g_heads.end(), card) == g_heads.end())) continue;
            const Key k = key(window, card, i);
            if (kind_of(k) == kinds.end()) kinds.push_back({k, card});
        }
    bool changed = false;
    uint32_t cursor_to = 0;
    const uint32_t middle = hand[ld32(hand.panel + kMiddle)];
    for (uint32_t i = 0; i < hand.count; i++) {
        const uint32_t card = hand[i];
        if (!ok(card)) continue;
        const uint32_t row = ld32(card + kRow);
        Kind* kind = nullptr;
        if (joins(card)) kind = &*kind_of(key(window, card, i));
        if (!kind || kind->head == card || card == dragged) {
            if (row >= kCovered && card != g_taken) {
                st32(card + kRow, kInRow);
                see(card, true);
                changed = true;
            }
            continue;
        }
        if (row < kCovered) st32(card + kRow, kFlies), changed = true;
        const uint32_t head = kind->head;
        kind->covered++;
        if (card == cursor && ld32(hand.panel + kChosen) == ~0u) cursor_to = head;
        if (card == middle) changed = true;
        if (ld32(card + kRow) == kFlies) {
            call_move(c, card, f32(head + kX + kTo) + kStepX * (kUnder + 1), f32(head + kY + kTo) + kStepY * (kUnder + 1), f32(head + kZ + kTo) - kStepZ * (kUnder + 1), 6);
            guest_call(c, kLetGo, {card});
            if (arrived(card, head)) st32(card + kRow, kCovered);
        }
    }
    g_heads.clear();
    g_piles.clear();
    for (const Kind& k : kinds) {
        g_heads.push_back(k.head);
        if (k.covered) g_piles.push_back({k.head, k.covered});
    }
    const bool still = ld32(hand.panel + kTouched) == ~0u && ld32(hand.panel + kDragged) == ~0u;
    if (cursor_to || (changed && still && cursor && ld32(cursor + kRow) == kInRow && ld32(cursor + kSlot) == ~0u)) {
        guest_call(c, kGoTo, {hand.panel, (uint32_t)hand.find(cursor_to ? cursor_to : cursor), 1});
    }
}

void place_covered(const Hand& hand, uint32_t window) {
    for (const Pile& pile : g_piles) {
        const int at = hand.find(pile.head);
        if (at < 0) continue;
        const Key k = key(window, pile.head, (uint32_t)at);
        int depth = 0;
        for (uint32_t i = 0; i < hand.count; i++) {
            const uint32_t card = hand[i];
            if (ok(card) && ld32(card + kRow) == kCovered && key(window, card, i) == k) follow(card, pile.head, ++depth);
        }
    }
}

void show_covered(const Hand& hand, uint32_t window) {
    for (const Pile& pile : g_piles) {
        const int at = hand.find(pile.head);
        const uint32_t actor = at < 0 ? 0 : ld32(pile.head + kActor);
        if (!ok(actor)) continue;
        const bool seen = ld8(actor + kSeen);
        const Key k = key(window, pile.head, (uint32_t)at);
        int depth = 0;
        for (uint32_t i = 0; i < hand.count; i++) {
            const uint32_t card = hand[i];
            if (!ok(card) || ld32(card + kRow) < kCovered || key(window, card, i) != k) continue;
            see(card, ld32(card + kRow) == kFlies || (++depth <= kUnder && seen));
        }
    }
}

uint32_t tag(uint32_t i) { return kLayouts + i * kLayoutSize; }
uint32_t name(uint32_t i) { return kNames + 32 * i; }
bool loaded() { return ld32(tag(0) + 8); }

void load_tags(Cpu* c, uint32_t ui) {
    mem::write_cstr(name(0), "Graphics/UI/Btl/TxtPnlSet.bfres", 64);
    mem::write_cstr(name(2), "pTxt", 16);
    mem::write_cstr(name(3), "pTxtSdw", 16);
    mem::write_cstr(name(4), "btlBtn_04", 16);
    for (uint32_t i = 0; i < kTags; i++) {
        memset(ppc_ptr(tag(i)), 0, kLayoutSize);
        guest_call(c, kConstruct, {tag(i)});
        guest_call(c, kSetFile, {tag(i), ld32(ui + kUiLayer), ld32(ui + kUiLayout + 4), name(0)});
        guest_call(c, kLoad, {tag(i)});
        guest_call(c, kHide, {tag(i)});
    }
    g_tags = {};
}

void free_tags(Cpu* c) {
    if (loaded())
        for (uint32_t i = 0; i < kTags; i++) guest_call(c, kFree, {tag(i)});
    g_tags = {};
}

void write(Cpu* c, uint32_t i, int count) {
    static const uint32_t texts = mem::host_alloc(kTags * 16);
    g_texts[i] = texts + 16 * i;
    uint32_t at = g_texts[i];
    st16(at, 0xD7);
    for (char d : std::to_string(count)) st16(at += 2, d);
    st16(at + 2, 0);
    for (uint32_t part : {2, 3}) {
        c->f[1].ps0 = c->f[1].ps1 = kTagWidth;
        guest_call(c, kSetText, {tag(i), 0, name(part), name(4), ld32(kAlign), 1, 0, ~0u});
    }
}

void place_tags(Cpu* c) {
    std::array<bool, kTags> used{};
    const auto show = [&](uint32_t i, const Pile& pile) {
        const uint32_t card = pile.head, actor = ld32(card + kActor), scale = ld32(actor + 0x84);
        used[i] = true;
        if (const int count = pile.covered + 1; g_tags[i].head != card || g_tags[i].count != count) {
            g_tags[i] = {card, count};
            write(c, i, count);
        }
        const float grown = std::max(f32(card + kScale + kNow), 1.0f);
        const float wide = ok(scale) ? f32(scale + 0x20) / grown : 1, tall = ok(scale) ? f32(scale + 0x24) / grown : 1;
        const uint32_t model = guest_call(c, kModel, {tag(i) + 0x10});
        if (!ok(model)) return;
        stf32(model + 0xA8, f32(card + kX + kNow) + f32(card + kFinger + kNow));
        stf32(model + 0xAC, f32(card + kY + kNow) + f32(card + kFinger + kY - kX + kNow) + kTagY * tall);
        stf32(model + 0xB0, f32(card + kZ + kNow) + kTagZ);
        stf32(model + 0xC0, kTagScale * wide);
        stf32(model + 0xC4, kTagScale * tall);
        stf32(model + 0xC8, kTagScale);
        guest_call(c, kShow, {tag(i)});
    };
    const auto clear = [&](const Pile& pile) {
        const uint32_t actor = ld32(pile.head + kActor), scale = ok(actor) ? ld32(actor + 0x84) : 0;
        if (!ok(scale) || !ld8(actor + kSeen)) return false;
        const float room = kTagRoom * f32(scale + 0x20) / std::max(f32(pile.head + kScale + kNow), 1.0f);
        return std::none_of(g_heads.begin(), g_heads.end(), [&](uint32_t other) {
            const float right = f32(other + kX + kNow) - f32(pile.head + kX + kNow);
            return right > 0 && right < room && ld32(other + kSlot) == ~0u;
        });
    };
    std::vector<const Pile*> waits;
    for (const Pile& pile : g_piles) {
        if (!clear(pile)) continue;
        const auto has = std::find_if(g_tags.begin(), g_tags.end(), [&](const Tag& t) { return t.head == pile.head; });
        if (has != g_tags.end()) show((uint32_t)(has - g_tags.begin()), pile);
        else waits.push_back(&pile);
    }
    uint32_t i = 0;
    for (const Pile* pile : waits) {
        while (i < kTags && used[i]) i++;
        if (i == kTags) break;
        show(i, *pile);
    }
    for (i = 0; i < kTags; i++) {
        if (!used[i]) g_tags[i] = {}, guest_call(c, kHide, {tag(i)});
        guest_call(c, kPlace, {tag(i)});
    }
}
}

std::string patch() {
    static constexpr struct {
        uint32_t at;
        const char* to;
    } kHooks[] = {{0x0242B8EC, "LayOut"}, {0x02184D0C, "Moved"}, {0x0242C0A4, "Choose"}, {0x0242C8F0, "Chosen"}, {0x02187F74, "BattleEnds"}};
    std::string text = "[CardPiles]\nmoduleMatches = 0x7467d6cf, 0xca6b9a52\n";
    for (const auto& h : kHooks) {
        char line[96];
        snprintf(line, sizeof line, "0x%08X = bla import.card_piles.%s\n", release::code(h.at), h.to);
        text += line;
    }
    return text;
}

void enable(bool on) { g_on = on; }

uint32_t text(uint32_t layout) {
    for (uint32_t i = 0; i < kTags; i++)
        if (g_texts[i] && layout == tag(i)) return g_texts[i];
    return 0;
}

HLE(card_piles, LayOut) {
    const uint32_t panel = c->r[3], ui = battle();
    const bool ours = ui && panel == ui + kUiCards;
    if (!ours) {
        guest_call(c, kLayOut, {panel, 0});
        return;
    }
    if (const unsigned n = ss::load_count(); n != g_loads) g_loads = n, g_heads.clear(), g_piles.clear(), g_tags = {}, g_taken = 0;
    const Hand hand(panel);
    const uint32_t window = ld32(ui + kUiWindow), mode = ld32(panel + kMode);
    const bool on = g_on.load(std::memory_order_relaxed) && (mode == kChooses || mode == kPlays);
    if (on) sort_into_piles(c, hand, window);
    else open_all(hand);
    if (g_taken) st32(g_taken + kRow, kCovered);
    guest_call(c, kLayOut, {panel, 0});
    if (g_taken) st32(g_taken + kRow, kInRow);
    if (on) place_covered(hand, window);
}

HLE(card_piles, Moved) {
    const uint32_t panel = c->r[3], ui = panel - kUiCards;
    guest_call(c, kUpdate, {panel});
    const Hand hand(panel);
    if (g_on.load(std::memory_order_relaxed) && !loaded() && hand.count && ok(ld32(ui + kUiLayer)) && ok(ld32(ui + kUiLayout + 4))) load_tags(c, ui);
    show_covered(hand, ld32(ui + kUiWindow));
    if (loaded()) place_tags(c);
}

HLE(card_piles, Choose) {
    const uint32_t panel = c->r[31], ui = battle();
    uint32_t at = c->r[11];
    if (ui && panel == ui + kUiCards) {
        const Hand hand(panel);
        const uint32_t head = hand[at], window = ld32(ui + kUiWindow);
        if (std::any_of(g_piles.begin(), g_piles.end(), [&](const Pile& p) { return p.head == head; })) {
            const Key k = key(window, head, at);
            for (uint32_t i = hand.count; i-- > 0;) {
                const uint32_t card = hand[i];
                if (!ok(card) || ld32(card + kRow) < kCovered || key(window, card, i) != k) continue;
                memcpy(ppc_ptr(card + kMoves), ppc_ptr(head + kMoves), kHintsEnd - kMoves);
                rest_finger(head);
                st32(card + kRow, kInRow);
                see(card, true);
                g_taken = card;
                st32(panel + kCursor, at = i);
                break;
            }
        }
    }
    st32(panel + kChosen, at);
}

HLE(card_piles, Chosen) {
    const uint32_t panel = c->r[3], at = c->r[4], ui = battle();
    if (g_taken && ui && panel == ui + kUiCards) {
        const Hand hand(panel);
        const bool ours = hand[at] == g_taken;
        g_taken = 0;
        if (ours) {
            const Key k = key(ld32(ui + kUiWindow), hand[at], at);
            for (uint32_t head : g_heads) {
                const int i = hand.find(head);
                if (i < 0 || ld32(head + kNumber) != k[0] || ld32(head + kShownNumber) != k[1] || ld32(head + kMarks) != k[2] || ld32(head + kSlot) != ~0u) continue;
                st32(panel + kCursor, (uint32_t)i);
                return;
            }
        }
    }
    guest_call(c, kNeighbour, {panel, at});
}

HLE(card_piles, BattleEnds) {
    const uint32_t layout = c->r[3];
    g_heads.clear();
    g_piles.clear();
    g_taken = 0;
    free_tags(c);
    hard_mode::battle_ends(c);
    guest_call(c, kFree, {layout});
}
}
