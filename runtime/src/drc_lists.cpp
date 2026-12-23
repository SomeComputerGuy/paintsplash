#include "drc_lists.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <span>

#include "drc_shapes.h"
#include "list_layout.h"
#include "runtime.h"

namespace drc_lists {
namespace {
using card_layout::Scale;
using drc_shapes::Drawing;
using drc_shapes::Pose;

constexpr Pose kMiddle[] = {{"l_TabL", {0, -0.5f}}, {"l_TabR", {0, -0.5f}}};
constexpr Pose kCoverMiddle[] = {{"l_BtnMenu", {0, -0.5f}}};
constexpr Drawing kShopSheets[] = {{"Bg__MtBg", list_layout::shop_paper}, {"ListBg__MtList", list_layout::shop_board}, {"ListBg2__MtList", list_layout::shop_board}};
constexpr Drawing kGallerySheets[] = {{"Bg__MtBg", list_layout::gallery_paper}, {"ListBg__MtList", list_layout::gallery_board}, {"ListBg2__MtList", list_layout::gallery_board}, {"Wdw__MtWdwList", list_layout::songs_board}};
constexpr Drawing kCoverSheets[] = {{"Cover__MtCover", list_layout::cover}, {"Cover1__MtCover1", list_layout::cover_edge}, {"Cover2__MtCover2", list_layout::cover_edge}};
constexpr Drawing kButton[] = {{"pBtn__MtBtn", list_layout::button}, {"Sdw__MtSdw", list_layout::button}};
constexpr Pose kThing[] = {{"a_", {0, 3}, {1, 1.5f}}, {"Question", {0, 3}, {1.5f, 1.5f}}, {"l_Icon", {15, 3}, {1.4f, 1.4f}},
                           {"InfoGrop", {-20, 18}}, {"l_Price", {0, 0}, {1.4f, 1.4f}}, {"SRTBar", {44, -14}}, {"pTxt", {38, 2}}};

constexpr Pose kPlainRow[] = {{"a_", {0, 3}, {1, 1.5f}}, {"Question", {0, 3}, {1.5f, 1.5f}}, {"l_GalleryNew", {0, 22}}};
constexpr Pose kCardRow[] = {{"a_", {0, 3}, {1, 1.5f}}, {"Question", {0, 3}, {1.5f, 1.5f}}, {"l_GalleryNew", {0, 22}}, {"l_ThmbCard", {4, 2}, {1.15f, 1.15f}}, {"l_ThmbEnemyCard", {4, 2}, {1.15f, 1.15f}}, {"pTxt", {14, 0}, {0.96f, 0.96f}}};
constexpr Pose kSongsRow[] = {{"a_", {0, 3}, {1, 1.5f}}, {"Question", {0, 3}, {1.5f, 1.5f}}, {"l_GalleryNew", {0, 22}}, {"l_ThmbSnd", {2, 0}, {1.1f, 1.1f}}, {"pTxt", {12, 0}}, {"pTxtSdw", {12, 0}}};
constexpr Pose kArtRow[] = {{"a_", {0, 3}, {1, 1.5f}}, {"Question", {0, 3}, {1.5f, 1.5f}}, {"l_GalleryNew", {0, 22}}, {"l_ThmbArt", {2, 2}, {1.15f, 1.15f}}, {"pTxt", {12, 0}, {0.96f, 0.96f}}};

constexpr Drawing kSellingSheets[] = {{"PnlBg__MtBg", list_layout::selling_paper}};

enum Slot { kPageSlots = 0, kRowSlots = 4, kCoverSlots = 8 };
enum class Kind { Page, Row, Cursor, Guide, Cover, Backdrop, CardTable };

struct File {
    const char* name;
    Kind kind;
    float list;
    int slot;
    std::span<const Drawing> drawings;
    std::span<const Pose> poses;
    const char* sheet = nullptr;
};
constexpr float kSheetClosed = -820;
constexpr uint32_t kFlags = 0x84, kHidden = 8;
constexpr File kFiles[] = {
    {"Town/TwistLayoutDRC.", Kind::Page, 0, kPageSlots, kShopSheets, kMiddle},
    {"Town/ShopLayoutDrc.", Kind::Backdrop, 0, kPageSlots, kSellingSheets, {}},
    {"Town/CardLayout.", Kind::Page, 0, kPageSlots, kGallerySheets, kMiddle},
    {"Town/EnemyCardLayout.", Kind::Page, 0, kPageSlots, kGallerySheets, kMiddle},
    {"Town/ROBJLayout.", Kind::Page, 0, kPageSlots, kGallerySheets, kMiddle},
    {"Town/SoundLayout.", Kind::Page, 0, kPageSlots, kGallerySheets, kMiddle, "SRTWdwList"},
    {"Town/ArtLayout.", Kind::Page, 0, kPageSlots, kGallerySheets, kMiddle},
    {"Town/BtnCardList.", Kind::Row, list_layout::kGalleryList, kRowSlots, kButton, kCardRow},
    {"Town/BtnSndList.", Kind::Row, list_layout::kGalleryList, kRowSlots, kButton, kPlainRow},
    {"Town/BtnSndMapList.", Kind::Row, list_layout::kGalleryList, kRowSlots + 2, kButton, kSongsRow},
    {"Town/BtnArtList.", Kind::Row, list_layout::kGalleryList, kRowSlots, kButton, kArtRow},
    {"Town/BtnTwistList.", Kind::Row, list_layout::kShopList, kRowSlots, kButton, kThing},
    {"Paperyze/PnlLayoutDrc.", Kind::CardTable, 0, 0, {}, {}},
    {"Town/WarpCur.", Kind::Cursor, 0, 0, {}, {}},
    {"Cmn/TxtLookGuide.", Kind::Guide, 0, 0, {}, {}},
    {"Cmn/DrcCover.", Kind::Cover, 0, kCoverSlots, kCoverSheets, kCoverMiddle}};

struct Posed {
    uint32_t model;
    const File* file;
    float amount;
    int age;
};
constexpr int kOld = 3;
std::array<Posed, 3> g_rows{};
size_t g_next = 0;
bool g_shown = false, g_open = false, g_table = false;

bool ok(uint32_t p) { return p >= 0x10000000u && p < 0xF0000000u; }

const File* file_of(uint32_t layout) {
    const char* path = ok(ld32(layout + 8)) ? (const char*)ppc_ptr(ld32(layout + 8)) : "";
    if (strncmp(path, "Graphics/UI/", 12)) return nullptr;
    for (const File& f : kFiles)
        if (!strncmp(path + 12, f.name, strlen(f.name))) return &f;
    return nullptr;
}

float grown(Scale part) { return (list_layout::size(part) - 1) / (list_layout::kLargest - 1); }
}

void place(uint32_t layout, uint32_t model, uint32_t matrix, Scale part) {
    const File* file = file_of(layout);
    if (!file) return;
    if (file->kind == Kind::CardTable) {
        g_table |= !(ld8(model + kFlags) & kHidden);
        return;
    }
    if (file->kind == Kind::Page || file->kind == Kind::Backdrop) g_shown = true;
    if (!(part.y < 1)) part = {};
    const bool row = file->kind == Kind::Row;
    const float amount = row ? grown(part) : list_layout::extra(part);
    drc_shapes::draw(model, file->slot, file->drawings, part);
    if (file->kind == Kind::Backdrop) return;
    if (row || file->sheet) {
        const uint32_t kind = drc_shapes::file_of(model);
        auto known = std::find_if(g_rows.begin(), g_rows.end(), [&](const Posed& r) { return r.file == file; });
        if (known == g_rows.end()) known = g_rows.begin() + g_next++ % g_rows.size();
        *known = {kind, file, amount, 0};
    }
    if (!row) {
        drc_shapes::pose(model, file->poses, amount);
    }
    for (uint32_t i = 0; i < 3; i++) stf32(matrix + 16 + 4 * i, ldf32(matrix + 16 + 4 * i) * part.y);
    if (file->kind == Kind::Cursor) return;
    const float y = ldf32(matrix + 0x1C);
    stf32(matrix + 0x1C, card_layout::place_in_top_bar(part, {0, row ? list_layout::place(file->list, part, y) : y}).y);
}

void pose(uint32_t model) {
    for (const Posed& r : g_rows)
        if (r.model && ld32(model + 0x30) == r.model)
            return r.file->sheet ? drc_shapes::lower(model, r.file->sheet, kSheetClosed, r.amount) : drc_shapes::pose(model, r.file->poses, r.amount);
}

bool shown() {
    g_open = g_shown && !g_table;
    g_shown = g_table = false;
    for (Posed& r : g_rows)
        if (++r.age > kOld) r = {};
    return g_open;
}

bool open() { return g_open; }

}
