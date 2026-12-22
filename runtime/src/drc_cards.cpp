#include "drc_cards.h"

#include <algorithm>
#include <cstring>

#include "card_layout.h"
#include "drc_screen.h"
#include "release.h"
#include "runtime.h"

namespace drc_cards {
namespace {
using card_layout::Point;
using card_layout::Scale;
using card_layout::View;

constexpr float kOpenFrames = 10;
constexpr uint32_t kMenuOpen = 2;

float g_opened = 0, g_width = 0, g_height = 0;
View g_view = View::Menu;
bool g_active = false;
Scale g_part, g_card, g_backdrop;

bool ok(uint32_t p) { return p >= 0x10000000u && p < 0xF0000000u; }
const char* text(uint32_t p) { return ok(p) ? (const char*)ppc_ptr(p) : ""; }

bool menu_cards() {
    static const release::Data kFieldMenu{0x100B5F6C}, kCardPage{0x100458F0};
    uint32_t field = ld32(kFieldMenu);
    if (!ok(field) || ld32(field) != kMenuOpen) return false;
    uint32_t pages = ld32(field + 0x1C), front = ok(pages) ? ld32(pages + 8) : 0;
    return ok(front) && ld32(front + 8) == kCardPage && !ld8(pages + 0x24);
}

void set_scales() {
    float a = card_layout::picture_aspect(g_opened, g_width, g_height);
    g_part = card_layout::part(a, 1);
    g_card = card_layout::card(g_view, a, 1);
    g_backdrop = card_layout::backdrop(a, 1);
    g_active = g_opened > 0 && a != card_layout::kGameAspect;
}

enum class Kind { Other, Parts, TopBar, Cursor, Whole };

Kind kind_of(uint32_t layout) {
    static const struct { const char* file; Kind kind; } kFiles[] = {
        {"Fld/PanelLayoutDRC.bfres", Kind::Parts}, {"Fld/Tab.bfres", Kind::TopBar}, {"Btl/CurPnl.bfres", Kind::Cursor},
        {"Btl/LayoutDrc.bfres", Kind::Parts}, {"Btl/AC.bfres", Kind::Whole}};
    const char* path = text(ld32(layout + 8));
    if (strncmp(path, "Graphics/UI/", 12)) return Kind::Other;
    for (const auto& f : kFiles)
        if (!strcmp(path + 12, f.file)) return f.kind;
    return Kind::Other;
}

Scale part_scale(uint32_t node) {
    const char* name = text(ld32(ld32(node + 0xC) + 0xE0));
    if (!strcmp(name, "l_Bg")) return g_backdrop;
    if (!strcmp(name, "l_PnlSpace")) return g_card;
    if (!strcmp(name, "l_PnlSetSpace")) return {1, g_card.y};
    return g_part;
}

void scale_rows(uint32_t matrix, Scale s) {
    for (uint32_t i = 0; i < 3; i++) {
        stf32(matrix + 4 * i, ldf32(matrix + 4 * i) * s.x);
        stf32(matrix + 16 + 4 * i, ldf32(matrix + 16 + 4 * i) * s.y);
    }
}

}

float on_swap(bool on, float width, float height) {
    const float shown = g_opened > 0 ? card_layout::picture_aspect(g_opened, g_width, g_height) : 0;
    bool sized = on && width > 0 && height > 0;
    if (sized) g_width = width, g_height = height;
    else g_opened = 0;
    const bool menu = menu_cards();
    if (sized && (menu || drc_screen::battle_now())) {
        g_view = menu ? View::Menu : View::Battle;
        g_opened = std::min(1.0f, g_opened + 1 / kOpenFrames);
    } else {
        g_opened = std::max(0.0f, g_opened - 1 / kOpenFrames);
    }
    set_scales();
    return shown;
}

HLE(drc_cards, Layout) {
    if (!g_active) return;
    Kind kind = kind_of(c->r[29]);
    if (kind == Kind::Cursor || kind == Kind::Whole) scale_rows(c->r[1] + 0x40, kind == Kind::Cursor ? g_card : g_part);
}

HLE(drc_cards, Part) {
    if (!g_active) return;
    Kind kind = kind_of(c->r[29]);
    if (kind != Kind::Parts && kind != Kind::TopBar) return;
    const uint32_t matrix = c->r[1] + 0x10;
    const Scale scale = part_scale(c->r[30]);
    const Point from{(float)ldf32(matrix + 0xC), (float)ldf32(matrix + 0x1C)};
    const Point to = kind == Kind::TopBar ? card_layout::place_in_top_bar(scale, from) : card_layout::place(scale, from);
    scale_rows(matrix, scale);
    stf32(matrix + 0xC, to.x);
    stf32(matrix + 0x1C, to.y);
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
