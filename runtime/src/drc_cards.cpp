#include "drc_cards.h"

#include <algorithm>
#include <cstring>
#include <iterator>

#include "card_layout.h"
#include "drc_lists.h"
#include "drc_screen.h"
#include "drc_shapes.h"
#include "drc_talk.h"
#include "drc_turn.h"
#include "game_state.h"
#include "menu_pad.h"
#include "native_rate.h"
#include "release.h"
#include "runtime.h"
#include "title_view.h"

namespace drc_cards {
namespace {
using card_layout::Point;
using card_layout::Scale;
using card_layout::View;

constexpr float kOpenFrames = 10;
constexpr uint32_t kMenuOpening = 1, kMenuOpen = 2, kMenuClosing = 4, kBinAt = 0x29C;
constexpr Point kBin{570, 140};
constexpr float kStatusRow = 96, kItemRow = 107;
constexpr uint32_t kStatusDrag = 0x138, kItemsDrag = 0x174, kItemCount = 0x14C, kChoiceMarker = 1236;
constexpr card_layout::Gap kStatusGaps[] = {{255, 0.3f, 200}, {-97, 0.35f, 200}, {-349, 0.35f, 200}};
constexpr card_layout::Gap kHelpGaps[] = {{215, 0.5f, -198}, {-195, 0.5f, -198}};
constexpr card_layout::Gap kSettingGaps[] = {{247, 0.1f, 240}, {72, 0.35f, 220}, {-10, 0.1f, -20}, {-192, 0.3f, -40}, {-270, 0.15f, -110}};
constexpr card_layout::Gap kItemsGaps[] = {{-349, 1, 200}};

float g_opened = 0, g_width = 0, g_height = 0;
View g_view = View::Menu;
bool g_active = false, g_whole = false, g_one = false;
Scale g_part, g_card, g_backdrop;
int g_row_cards = 7;
float g_slide = 0, g_page_slide[4] = {};  // of a page that is being turned

bool ok(uint32_t p) { return p >= 0x10000000u && p < 0xF0000000u; }
const char* text(uint32_t p) { return ok(p) ? (const char*)ppc_ptr(p) : ""; }

struct Menu {
    bool shown = false;
    uint32_t page = 0, cards = 0;
};

Menu menu() {
    static const release::Data kFieldMenu{0x100B5F6C}, kCardPage{0x100458F0};
    uint32_t field = ld32(kFieldMenu);
    const uint32_t state = ok(field) ? ld32(field) : 0;
    if (state != kMenuOpen) return {state >= kMenuOpening && state <= kMenuClosing};
    uint32_t pages = ld32(field + 0x1C), front = ok(pages) ? ld32(pages + 8) : 0;
    if (!ok(front)) return {true};
    const bool cards = ld32(front + 8) == kCardPage && !ld8(pages + 0x24);
    return {true, front - 0xC, cards ? front - 0xC : 0};
}

void set_row(View view) {
    static const release::Data kStep{0x10130FE8}, kLeft{0x10046598}, kRight{0x100465A0};
    const Scale card = card_layout::card(view, g_width, g_height), part = card_layout::part(g_width, g_height);
    const card_layout::Row row = card_layout::row(view == View::Menu ? card.x / part.x : 1, part.x);
    stf32(kStep, row.step);
    stf32(kLeft, -row.edge);
    stf32(kRight, row.edge);
    g_row_cards = row.cards;
}

float side() { return g_active ? card_layout::extra_side(g_part) : 0; }
float extra() { return g_active && g_part.y < 1 ? card_layout::extra_height(g_part) : 0; }

void set_scales() {
    float a = card_layout::picture_aspect(g_opened, g_width, g_height);
    g_part = card_layout::part(a, 1);
    g_card = card_layout::card(g_view, a, 1);
    g_backdrop = card_layout::backdrop(a, 1);
    g_active = g_opened > 0 && a != card_layout::kGameAspect;
}

enum class Kind { Other, Parts, TopBar, Cursor, Whole, Shapes, Page };

Kind kind_of(uint32_t layout) {
    static const struct { const char* file; Kind kind; } kFiles[] = {
        {"Fld/PanelLayoutDRC.bfres", Kind::Parts}, {"Fld/Tab.bfres", Kind::TopBar}, {"Btl/CurPnl.bfres", Kind::Cursor},
        {"Town/ShopLayoutDrc.bfres", Kind::Parts}, {"Paperyze/PnlLayoutDrc.bfres", Kind::Parts}, {"Town/CurSell.bfres", Kind::Cursor},
        {"Btl/LayoutDrc.bfres", Kind::Parts}, {"Btl/AC.bfres", Kind::Shapes},
        {"Btl/WarningEff.bfres", Kind::Shapes}, {"Btl/WarningKMK.bfres", Kind::Shapes}, {"Btl/WarningSand.bfres", Kind::Shapes},
        {"Fld/StatusBg.bfres", Kind::Page}, {"Fld/ItemBg.bfres", Kind::Page}, {"Fld/BtnItemList.bfres", Kind::Page},
        {"Fld/Manual.bfres", Kind::Page}, {"Fld/Setting.bfres", Kind::Page},
        {"Cmn/FadeBtlKMK.bfres", Kind::Whole}, {"Cmn/PMeterLayout.bfres", Kind::Whole}};
    const char* path = text(ld32(layout + 8));
    if (strncmp(path, "Graphics/UI/", 12)) return Kind::Other;
    for (const auto& f : kFiles)
        if (!strcmp(path + 12, f.file)) return f.kind;
    if (!strncmp(path + 12, "Fld/StatusList.", 15)) return Kind::Page;
    return Kind::Other;
}

struct Window {
    float size, right;
};
constexpr Window kWindow{1.4f, 435}, kPortraitLetter{1.25f, 572};
constexpr float kFoldedAway = 0.01f;
constexpr char kLetter[] = "WdwLetter";

Scale part_scale(uint32_t node) {
    const char* name = text(ld32(ld32(node + 0xC) + 0xE0));
    if (!strcmp(name, "l_Bg")) return g_backdrop;
    if (!strcmp(name, "l_PnlSpace")) return g_card;
    if (!strcmp(name, "l_PnlWdw")) return card_layout::window(g_part, kWindow.size);
    if (!strcmp(name, "l_PnlSetSpace")) return {1, g_card.y};
    return g_part;
}

void scale_rows(uint32_t matrix, Scale s) {
    for (uint32_t i = 0; i < 3; i++) {
        stf32(matrix + 4 * i, ldf32(matrix + 4 * i) * s.x);
        stf32(matrix + 16 + 4 * i, ldf32(matrix + 16 + 4 * i) * s.y);
    }
}

const card_layout::Gaps* gaps_of(uint32_t layout, int& page) {
    static const struct { const char* file; card_layout::Gaps gaps; } kPages[] = {
        {"Fld/StatusBg.", kStatusGaps}, {"Fld/Manual.", kHelpGaps}, {"Fld/Setting.", kSettingGaps}, {"Fld/ItemBg.", kItemsGaps}};
    const char* file = text(ld32(layout + 8)) + 12;
    for (page = 0; page < (int)std::size(kPages); page++)
        if (!strncmp(file, kPages[page].file, strlen(kPages[page].file))) return &kPages[page].gaps;
    return nullptr;
}

bool on_gamepad(uint32_t model) {
    const uint32_t scene = ok(model) ? ld32(model + 8) : 0;
    return ok(scene) && strstr(text(scene + 0x14), "_drc");
}

// The picture of the enemies on the card page of a fight: it grows from its frame at the side to the whole page and back.
constexpr char kMonitor[] = "l_TvMonitor";
constexpr float kMonitorX = 491, kMonitorSlideY = 136, kMonitorFrames = 14;
constexpr float kAboveButton = 148, kGameAbove = 108, kGameAboveInRoshambo = 84;  // the game lets the button cover its edge
constexpr float kCornerRoom = 30;  // the number of cards stays clear of the round corner of a wide display, its tape still reaches the edge
uint32_t g_monitor_crop = 0;  // the values of its texture that the game sets from the places of the enemies

float monitor_size(uint32_t model) {  // 0 in the frame, 1 the whole page
    if (!ok(model)) return 0;
    const uint32_t animator = ld32(model + 0x78), state = ok(animator) ? ld32(animator) : 0;
    if (!ok(state)) return 0;
    const float t = std::clamp((float)ldf32(state + 0x48) / kMonitorFrames, 0.0f, 1.0f);
    return strcmp(text(state + 8), "LToS") ? t : 1 - t;
}

// the shape of the picture goes from that of the frame to that of the page, so nothing in it is distorted
Scale monitor_shape(float size) { return {1 + (title_view::wider() - 1) * size, 1 + (title_view::taller() - 1) * size}; }

// of the picture of the game: its middle and the part of it that the frame shows
void crop(uint32_t values, Point middle, Scale part) {
    const float x = middle.x / part.x - 0.5f, y = middle.y / part.y - 0.5f;
    const float to[] = {part.x, part.y, 0, -std::clamp(x, 0.0f, std::max(1 / part.x - 1, 0.0f)), -std::clamp(y, 0.0f, std::max(1 / part.y - 1, 0.0f))};
    for (uint32_t i = 0; i < std::size(to); i++) stf32(values + 4 + 4 * i, to[i]);
}

// on the pages without a look for the enemies (Roshambo, the quiz) the frame shows the middle
void crop_middle(uint32_t model, Scale part) {
    const uint32_t values = drc_shapes::changed_value(model, "MtMonitor", "texsrt0");
    if (values && values != g_monitor_crop) crop(values, {0.5f, 0.5f}, part);
}

void place_monitor(uint32_t matrix, uint32_t model, Point at, Scale part) {
    const float size = monitor_size(model);
    const Scale shape = monitor_shape(size);
    scale_rows(matrix, {part.x * shape.x, part.y * shape.y});
    stf32(matrix + 0xC, at.x * (1 - size) + kMonitorX * size * part.x * shape.x);
    stf32(matrix + 0x1C, at.y * (1 - size) + kMonitorSlideY * size * part.y * shape.y);
    crop_middle(model, {shape.x / title_view::wider(), shape.y / title_view::taller()});
}

// The coin and the x in a battle stand right before the number, whatever it is. The game has a place for them before four digits and one
// before three, a digit further on are those before two and one. Its first three animations are the digits from the left, a blank is the last picture.
constexpr char kCoins[] = "l_Coin";
constexpr float kBeforeThree = 43, kDigit = 40, kBlank = 10;
constexpr uint32_t kDigitsThatGo = 3;
uint32_t g_coins[2] = {};  // the counters of the television and of the GamePad

void find_coins(uint32_t layout, uint32_t model) {
    static constexpr const char* kBattle[] = {"Graphics/UI/Btl/LayoutTv.bfres", "Graphics/UI/Btl/LayoutDrc.bfres"};
    for (size_t i = 0; i < std::size(kBattle); i++)
        if (!strcmp(text(ld32(layout + 8)), kBattle[i])) g_coins[i] = model;
}

void place_coins(uint32_t model) {
    if (std::find(std::begin(g_coins), std::end(g_coins), model) == std::end(g_coins) || strcmp(drc_shapes::name(model), "Coin")) return;
    const uint32_t animator = ld32(model + 0x78), states = ok(animator) && ld32(animator + 4) >= kDigitsThatGo ? ld32(animator) : 0;
    if (!ok(states)) return;
    int blanks = 0;
    for (uint32_t i = 0; i < kDigitsThatGo; i++) blanks += (float)ldf32(states + 0x100 * i + 0x48) >= kBlank;
    const drc_shapes::Pose place[] = {{"Icon", {kBeforeThree + kDigit * (float)(blanks - 1), 0}}};
    drc_shapes::pose(model, place, blanks ? 1 : 0);
}

const Window* window_of(uint32_t model) {
    const char* name = on_gamepad(model) ? drc_shapes::name(model) : "";
    if (strncmp(name, "Wdw", 3) || !strncmp(name, "WdwBln", 6)) return nullptr;
    return !strncmp(name, kLetter, strlen(kLetter)) && strcmp(name, kLetter) ? &kPortraitLetter : &kWindow;
}

Scale size_of(const Window& w) { return g_active ? card_layout::window(g_part, w.size) : Scale{}; }

void set(uint32_t node, uint32_t at, float v) {
    if ((float)ldf32(node + at) == v) return;
    stf32(node + at, v);
    st8(ld32(node + 0x10), 1);
}

Scale fit_window(uint32_t matrix, const Window& w, uint32_t model = 0) {
    const Scale size = size_of(w);
    Scale grown = size;
    Point at{(float)ldf32(matrix + 0xC) * size.x + std::min(0.0f, card_layout::kHalfWidth - w.right * size.x), (float)ldf32(matrix + 0x1C) * size.y};
    if (model) drc_talk::undo_camera(model, grown, at);
    scale_rows(matrix, grown);
    stf32(matrix + 0xC, at.x);
    stf32(matrix + 0x1C, at.y);
    return size;
}

struct Move {
    const char* bone;
    float share, left, right;  // of a sheet its edges: the left one moves by the share, the right one stays at that of the picture
};
struct WidePage {
    const char* file;
    int page, pattern;
    std::vector<Move> moves;
};
constexpr int kDiamonds = 43;

const WidePage* wide_page(const char* file) {
    static const WidePage kWide[] = {
        {"Fld/StatusBg.", 0, kDiamonds, {{"PaintStar", -0.5f}, {"Hammer", -0.5f}, {"PaintStarFont", -0.5f}, {"StatusSheet", -0.5f}, {"l_StatusScrollBg", 0, -10, 640}, {"SdwL", -1}, {"SdwLB", -1}, {"SdwLT", -1}, {"SdwR", 1}, {"SdwRB", 1}, {"dwRT", 1}}},
        {"Fld/Manual.", 1, kDiamonds, {{"SRTDJB", -1}, {"l_BtnDJB", -1}, {"SRTBtn2", 1}, {"SdwL", -1}, {"SdwLB", -1}, {"SdwLT", -1}, {"SdwR", 1}, {"SdwRB", 1}, {"SdwRT", 1}}},
        {"Fld/ItemBg.", 3, kDiamonds, {{"l_pTab", -1}, {"l_ItemScrollBg", -1, -520, 640}, {"SdwL", -1}, {"SdwLB", -1}, {"SdwLT", -1}, {"SdwR", 1}, {"SdwRB", 1}, {"SdwRT", 1}}}};
    for (const WidePage& w : kWide)
        if (!strncmp(file, w.file, strlen(w.file))) return &w;
    return nullptr;
}

void widen_page(uint32_t matrix, uint32_t layout, uint32_t model) {
    const char* file = text(ld32(layout + 8)) + 12;
    const float more = side(), x = ldf32(matrix + 0xC);
    float share = 0, slide = x;
    if (const WidePage* w = wide_page(file)) {
        g_page_slide[w->page] = x;
        std::vector<drc_shapes::Pose> poses;
        for (const Move& m : w->moves) {
            const float grow = m.right ? (m.right - m.left + (1 - m.share) * more) / (m.right - m.left) : 1;
            poses.push_back({m.bone, {m.right ? m.right + more - m.right * grow : m.share * more, 0}, {grow, 1}});
        }
        drc_shapes::widen_page(model, w->page, w->pattern, more);
        drc_shapes::pose(model, poses, more > 0);
    } else if (!strncmp(file, "Fld/StatusList.", 15)) {
        slide = g_page_slide[0], share = 0.5f;
    } else if (!strncmp(file, "Fld/BtnItemList.", 16)) {
        slide = g_page_slide[3], share = x - slide < 72 ? -1 / 6.f : 1 / 6.f;
    }
    if (!(more > 0)) return;
    scale_rows(matrix, {g_part.x, 1});
    stf32(matrix + 0xC, slide + (x - slide + share * more) * g_part.x);
}

void place_page(uint32_t matrix, uint32_t layout, uint32_t model) {
    int page;
    const bool wide = side() > 0;
    const Scale part = g_active && g_part.y < 1 ? g_part : Scale{};
    if (const card_layout::Gaps* gaps = gaps_of(layout, page)) drc_shapes::fit_page(model, page, *gaps, part, !wide);
    widen_page(matrix, layout, model);
    if (wide) return;
    scale_rows(matrix, part);
    stf32(matrix + 0x1C, card_layout::place_in_top_bar(part, {0, (float)ldf32(matrix + 0x1C)}).y);
}

}

float on_swap(bool on, float width, float height) {
    float shown = !g_one && g_opened > 0 ? card_layout::picture_aspect(g_opened, g_width, g_height) : 0;
    g_whole = g_opened >= 1;
    if (g_one = title_view::shaped() && (game_state::now() & game_state::kOffTv); g_one) on = true, width = 16 * title_view::wider(), height = 9 * title_view::taller();
    bool sized = on && width > 0 && height > 0;
    if (!sized) width = height = g_opened = 0;
    g_width = width, g_height = height;
    if (!(game_state::now() & game_state::kBattle)) std::fill(std::begin(g_coins), std::end(g_coins), 0);
    const Menu field = menu();
    const uint32_t cards = field.cards;
    const bool in_menu = field.shown;
    const bool in_list = !g_one && drc_lists::shown() && !drc_screen::other_now() && width < height * card_layout::kGameAspect;
    const bool wanted = sized && (in_menu || in_list || drc_screen::battle_now());
    if (wanted) g_view = in_menu || in_list ? View::Menu : View::Battle;
    g_opened = g_one ? wanted : drc_turn::turn().spread(g_opened, wanted, 1 / kOpenFrames / native_rate::pictures(1));
    set_scales();
    set_row(wanted ? g_view : View::Battle);
    if (cards) {
        const Point bin = card_layout::below_top_bar(g_part, kBin);
        stf32(cards + kBinAt, card_layout::across(g_part.x, kBin.x, false));
        stf32(cards + kBinAt + 4, bin.y);
    }
    drc_talk::on_swap(g_part);
    return shown;
}

bool whole() { return g_whole; }
bool one_picture() { return g_one && g_active; }

namespace {
template <int kCap, int kHalf, int kHalfHeight, int kTop>
std::vector<card_layout::Piece> tab_sheet(Scale part) { return card_layout::three_slices(kHalf, kHalfHeight, card_layout::extra_side(part) / 3, kCap, kTop); }
constexpr int kTabSlots = 11, kCardsBackdrop = 17;
constexpr drc_shapes::Drawing kTabSheets[] = {{"Btn__MtStatus", tab_sheet<48, 176, 64, 15>}, {"Btn__MtPanel", tab_sheet<48, 176, 64, 0>}, {"Btn__MtItem", tab_sheet<48, 176, 64, 0>},
                                              {"Sdw__MtStatusSdw", tab_sheet<56, 196, 32, 0>}, {"Sdw__MtPanelSdw", tab_sheet<56, 196, 32, 0>}, {"Sdw__MtItemSdw", tab_sheet<56, 196, 32, 0>}};
constexpr drc_shapes::Quad kTabTouch[] = {{"a_Status", -175, 175, -1, 1}, {"a_Panel", -175, 175, -1, 1}, {"a_Item", -175, 175, -1, 1}};
constexpr drc_shapes::Drawing kCardsSheet[] = {{"PnlBg__MtBg", [](Scale part) { return card_layout::wide_picture(card_layout::extra_side(part), kDiamonds, part.x); }}};
}

HLE(drc_cards, Layout) {
    Kind kind = kind_of(c->r[29]);
    if (kind == Kind::Shapes) drc_shapes::fit(c->r[3], g_part, g_backdrop);
    if (kind == Kind::Other || kind == Kind::Parts) drc_lists::place(c->r[29], c->r[3], c->r[1] + 0x40, g_active ? g_part : Scale{});
    if (kind == Kind::Parts && strstr(text(ld32(c->r[29] + 8)), "/PanelLayoutDRC.")) drc_shapes::draw(c->r[3], kCardsBackdrop, kCardsSheet, {g_part.x, 1});
    g_slide = ldf32(c->r[1] + 0x4C);
    if (kind == Kind::Page) place_page(c->r[1] + 0x40, c->r[29], c->r[3]);
    if (!g_active) return;
    if (kind == Kind::Cursor) scale_rows(c->r[1] + 0x40, g_card);
    if (kind == Kind::Whole && on_gamepad(c->r[3])) {
        scale_rows(c->r[1] + 0x40, g_part);
        stf32(c->r[1] + 0x4C, card_layout::across(g_part.x, g_slide, false));
    }
}

HLE(drc_cards, Part) {
    Kind kind = kind_of(c->r[29]);
    if (kind == Kind::TopBar) {
        const uint32_t tab = ld32(c->r[30] + 0x10);
        drc_shapes::draw(tab, kTabSlots, kTabSheets, {g_active ? g_part.x : 1, 1});
        drc_shapes::spread(tab, kTabTouch, side() / 3);
    }
    const uint32_t matrix = c->r[1] + 0x10;
    const char* name = text(ld32(ld32(c->r[30] + 0xC) + 0xE0));
    Point from{(float)ldf32(matrix + 0xC), (float)ldf32(matrix + 0x1C)};
    if (!strcmp(name, kCoins)) find_coins(c->r[29], ld32(c->r[30] + 0x10));
    const bool monitor = !strcmp(name, kMonitor), placed = g_active && (kind == Kind::Parts || kind == Kind::TopBar);
    if (monitor) from.y += kAboveButton * (placed ? g_part.y : 1) - (kind == Kind::Parts ? kGameAbove : kGameAboveInRoshambo);
    if (monitor && !placed) place_monitor(matrix, ld32(c->r[30] + 0x10), from, {});
    if (!placed) return;
    Scale scale = part_scale(c->r[30]);
    Point to = kind == Kind::TopBar ? card_layout::place_in_top_bar(scale, from)
             : !strcmp(name, "l_DeleteIcon") ? card_layout::below_top_bar(scale, from) : card_layout::place(scale, from);
    to.x = g_slide + card_layout::across(g_part.x, from.x - g_slide, kind == Kind::TopBar);
    if (!strcmp(name, "l_PnlNumSpace")) to.x -= std::min(kCornerRoom, side()) * g_part.x;
    if (monitor) return place_monitor(matrix, ld32(c->r[30] + 0x10), to, scale);
    if (!strcmp(name, "l_PnlSpace")) scale = card_layout::table(scale, to);
    if (std::hypot(ldf32(matrix + 0x10), ldf32(matrix + 0x14), ldf32(matrix + 0x18)) < kFoldedAway) scale.y = 0;
    drc_talk::undo_camera(ld32(c->r[30] + 0x10), scale, to);
    scale_rows(matrix, scale);
    stf32(matrix + 0xC, to.x);
    stf32(matrix + 0x1C, to.y);
}

// The game has found the middle of the enemies and the room they fill, as in a picture of 16:9.
HLE(drc_cards, Enemies) {
    constexpr float kLeast = 0.17f;
    static const release::Code kPartOf{0x02630598};
    static const release::Data kName{0x1001E62C};
    const float width = c->f[7].ps0, height = c->f[8].ps0;
    g_monitor_crop = c->r[30];
    const Scale shape = monitor_shape(monitor_size(guest_call(c, kPartOf, {c->r[29] + 0x288, kName, 0})));
    const float share = std::clamp(std::max(width / shape.x, height / shape.y), kLeast, 1.0f);
    const float x = (float)ldf32(c->r[1] + 100) / (2 * card_layout::kHalfWidth), y = (float)ldf32(c->r[1] + 104) / (2 * card_layout::kHalfHeight);
    crop(c->r[30], {0.5f + x / title_view::wider(), 0.5f + y / title_view::taller()}, {share * shape.x / title_view::wider(), share * shape.y / title_view::taller()});
}

HLE(drc_cards, Pose) {
    c->r[3] = ld32(c->r[31] + 0x7C);
    drc_lists::pose(c->r[31]);
    place_coins(c->r[31]);
    drc_talk::fit_touch(c->r[31]);
}

HLE(drc_cards, TvPicture) {
    stf32(c->r[10] + 16, 1);
    const uint32_t name = ld32(c->r[31] + 0x17C);
    if (!g_active || g_one || !ok(name) || strcmp(text(name), "camera_menu_drc_2d")) return;
    for (uint32_t i = 0; i < 4; i++) {
        const uint32_t at = c->r[27] + 24 * i + 16;
        stf32(at, 0.5f + (ldf32(at) - 0.5f) * g_part.y);
        stf32(at + 4, 0.5f + (ldf32(at + 4) - 0.5f) * g_part.x);
    }
}

HLE(drc_cards, MoveFrame) { menu_pad::move_frame(c->r[31]); }

HLE(drc_cards, PutFrameBack) { menu_pad::put_frame_back(c->r[31]); }

HLE(drc_cards, StatusFloor) {
    static const release::Data kFloor{0x100460D4};
    c->f[27].ps0 = c->f[27].ps1 = ldf32(kFloor) - extra();
}

HLE(drc_cards, StatusRows) { c->r[3] = c->r[4] - 6 - (int)(extra() / kStatusRow); }

HLE(drc_cards, ItemRows) {
    const int count = (int)ld32(c->r[3] + kItemCount);
    c->r[3] = std::max(0, (count + 1) / 2 - 5 - (int)(extra() / kItemRow));
}

HLE(drc_cards, Drag) {
    const uint32_t drag = c->r[3], page = menu().page;
    float y = ldf32(drag + 0x10);
    if (page && (drag == page + kStatusDrag || drag == page + kItemsDrag)) y /= g_active ? std::min(g_part.y, 1.0f) : 1;
    stf32(c->r[4], ldf32(drag + 0xC));
    stf32(c->r[5], y);
}

HLE(drc_cards, RowCards) { c->r[5] = g_row_cards; }

HLE(drc_cards, Window) {
    c->r[6] = 3;
    c->lr = c->r[9];
    drc_talk::place_bubble(c);
    if (const Window* w = window_of(c->r[12])) drc_shapes::fit_shade(c->r[12], fit_window(c->r[1] + 8, *w, c->r[12]));
}

HLE(drc_cards, Choice) {
    const uint32_t choice = c->r[30], window = ld32(choice + 8), marker = ld32(choice + kChoiceMarker + 4);
    c->r[31] = ld32(c->r[1] + 12);
    const Window* w = window_of(window);
    if (!w) return;
    const Scale size = size_of(*w);
    for (uint32_t model : {window, marker}) {
        if (!ok(model)) continue;
        const uint32_t place = ld32(model + 0x70), scale = ld32(model + 0x74);
        set(place, 0x24, ldf32(place + 0x24) * size.y);
        set(scale, 0x20, size.x);
        set(scale, 0x34, size.y);
    }
}

HLE(drc_cards, ChoiceTouch) {
    const Window* w = window_of(ld32(c->r[31] + 8));
    const float size = w ? size_of(*w).y : 1;
    c->f[9].ps0 = (c->f[13].ps0 - c->f[9].ps0) / size;
    c->f[31].ps0 /= size;
}

HLE(drc_cards, Hologram) {
    c->r[12] = ld32(c->r[8] + 0x74);
    fit_window(c->r[1] + 8, kPortraitLetter);
}

HLE(drc_cards, Actor) {
    if (!g_active) return;
    const uint32_t models = c->r[27] + 0x38;
    for (uint32_t i = 0; i < 10; i++) {
        const uint32_t model = ld32(models + 0x28 * i), scene = ok(model) ? ld32(model + 8) : 0;
        if (!ok(scene) || !strstr(text(scene + 0x14), "_drc_2d")) continue;
        c->f[22].ps0 *= g_part.x;
        c->f[23].ps0 *= g_part.y;
        return;
    }
}

HLE(drc_cards, Card) {
    if (!g_active) return;
    uint32_t owner = ld32(c->r[31]), scene = ld32(owner + 0x26C), actor = ld32(c->r[31] + 0xEC);
    if (!ok(scene) || !strstr(text(scene + 0x14), "_drc")) return;
    uint32_t scale = ld32(actor + 0x84);
    stf32(scale + 0x20, ldf32(scale + 0x20) * g_card.x);
    stf32(scale + 0x24, ldf32(scale + 0x24) * g_card.y);
    st8(ld32(scale + 0x10), 1);
}

}
