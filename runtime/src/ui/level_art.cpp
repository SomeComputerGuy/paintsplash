#include "level_art.h"

#include <sys/stat.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <optional>
#include <set>
#include <sstream>

#include "../android/ui_icons.h"
#include "raster.h"

namespace ui::level_art {
namespace {

namespace fs = std::filesystem;

constexpr int kVersion = 1, kKept = 3, kPaperGreen = 135;
constexpr float kContrast = .5f, kLight = .12f, kTile = 160;
constexpr const char *kCutter = "CutTool", *kMushroom = "PnlImgC_Knk2";
constexpr std::string_view kAreas = "RBOYGV", kTeams = "NRBVYG", kTeamIcons = "001238", kKinds = "gyspwmlridoxbtqhaukefjvznSP";
constexpr const char* kLayers[] = {"U_B", "D_B", "U_M", "D_M", "U_F", "D_F"};

struct Figure {
    std::string file, texture;
    std::string name() const { return file.starts_with("Character/") ? file.substr(file.rfind('/') + 1) + "/" + texture : texture; }
};

const Figure kFigures[] = {{"Character/Enemy/HEI.Green", "Pera_Albedo.0019"}, {"Character/Enemy/HEI.Yellow", "Pera_Albedo.0019"}, {"Character/Enemy/MUC.Blue", "Pera_Albedo.0062"},
                           {"Character/Npc/PKY.Default", "Pera_Albedo.0004"}, {"Character/Npc/SQKNP.Default", "Pera_Albedo.0001"}, {"Character/Npc/KNP_Town.Default", "Pera_Albedo.0013"},
                           {"Character/Npc/LUG_Drive.Default", "Pera_Albedo.0005"}, {"Character/Npc/KNP_Town.Default", "Pera_Albedo.0006"}, {"Character/Npc/KNP_Town.Default", "Pera_Albedo.0046"},
                           {"Character/Npc/KNP_Town.Violet", "Pera_Albedo.0001"}, {"Character/Npc/LTKNP.Default", "Pera_Albedo.0027"}, {"Paperyze/PeraCutTool", kCutter},
                           {"Panel/panel_tex", kMushroom}, {"WorldMap/Bln_TN", "Bln.7"}, {"WorldMap/Bln_TN", "Bln.23"}, {"Town/ThmbArt", "ThmbArt.04"}, {"Town/ThmbArt", "ThmbArt.20"},
                           {"Town/ThmbSnd", "ThmbSnd.03"}, {"Panel/panel_tex", "PnlImgC_Hmm1"}, {"Panel/panel_tex", "PnlImgC_KUR"}, {"Town/IconROBJ", "lg_UI_Town_Twist_IconROBJ.09"},
                           {"DisposObject/MOBJ/MOBJ_Cmn_Block_Tenkai", "Block_Lightmap.01"}, {"DisposObject/MOBJ/MOBJ_Cmn_Block_Tenkai", "Block_Lightmap.01"},
                           {"DisposObject/MOBJ/MOBJ_Cmn_Block_KakureB", "HatenaBlock_Lightmap.01"}, {"DisposObject/ITEM/ITEM_Super_Star", "Star_Lightmap"}, {"Cmn/WdwStar", kSpot},
                           {"Fld/StatusPaintStar", "PaintStar.07"}};
constexpr int kItems = 59;

std::string two(int n) { return (n < 10 ? "0" : "") + std::to_string(n); }

std::optional<Figure> figure(char kind) {
    if (const size_t i = kKinds.find(kind); i != kKinds.npos) return kFigures[i];
    if (kind > 0 && kind <= kItems) return Figure{"ItemIcon/ItemIcon", "ItemIcon." + two(kind - 1)};
    return std::nullopt;
}

std::array<int, 4> straight(const Image& b, int x, int y) {
    const uint8_t* p = &b.pixels[((size_t)y * b.w + x) * 4];
    const int a = p[3];
    if (!a) return {0, 0, 0, 0};
    return {std::min(255, (p[0] * 255 + a / 2) / a), std::min(255, (p[1] * 255 + a / 2) / a), std::min(255, (p[2] * 255 + a / 2) / a), a};
}

std::string spoken(const std::string& game, const std::string& folder, const std::string& name, const std::string& language) {
    constexpr std::string_view kEnd = ".bfres.lz";
    std::string any = name;
    std::error_code e;
    for (const fs::directory_entry& f : fs::directory_iterator(game + "/content/" + folder, e)) {
        const std::string file = f.path().filename().string();
        if (!file.starts_with(name + ".") || !file.ends_with(kEnd)) continue;
        any = file.substr(0, file.size() - kEnd.size());
        if (any.ends_with("_" + language)) return any;
    }
    return any;
}

ImagePtr fan(const ImagePtr& card, int n) {
    const float k = card->h / 96.0f;
    const int size = (int)std::lround(110 * k) - 2 * (int)std::ceil(2.5f * k);
    Raster b(size, size);
    const float tall = (card->h + 2) / 2.0f, wide = tall * (card->w + 2) / (card->h + 2);
    const ImagePtr clear = Raster(*card).cut(-1, -1, card->w + 2, card->h + 2);
    for (int i = 0; i < n; i++) {
        const float t = i - (n - 1) / 2.0f;
        b.turned(*clear, size / 2.0f + 13 * t * k, size / 2.0f + (4 * std::fabs(t) - 2) * k, wide, tall, 20 * t);
    }
    return rimmed(b.take(), 2.5f * k);
}

ImagePtr raised(const ImagePtr& b) {
    const int size = b->w, few = size * 32 / 110;
    const float k = size / 110.0f;
    const uint32_t black = 0;
    Raster small(few, few), out(size, size);
    small.image(*b, 0, 0, (float)few, (float)few, 1, &black);
    const ImagePtr soft = small.take();
    out.image(*soft, 1.5f * k, 2 * k, (float)size, (float)size, .4f);
    out.image(*b, 0, 0, (float)size, (float)size);
    return out.take();
}

ImagePtr cutter(const ImagePtr& halves) {
    const int w = halves->w, h = halves->h / 2, size = 3 * w / 2;
    const float k = w / 128.0f, m = size / 2.0f;
    Raster b(size, size);
    for (int i = 1; i >= 0; i--) {
        const float degrees = i == 1 ? -85 : -45, turn = degrees * 3.14159265f / 180, x = -12 * k, y = (18 * i - 9) * k;
        b.turned(*Raster(*halves).cut(0, h * i, w, h), m + x * std::cos(turn) - y * std::sin(turn), m + x * std::sin(turn) + y * std::cos(turn), 128 * k, 64 * k, degrees);
    }
    return b.take();
}

ImagePtr painted(char kind, const Image& sheet) {
    const bool n = kind == 'n', z = kind == 'z';
    const float k = sheet.w / (n ? 256.0f : z ? 307.0f : 514.0f);
    const auto px = [&](int v) { return (int)std::lround(v * k); };
    const int left = px(n ? 0 : z ? 5 : 8), top = px(n ? 171 : z ? 23 : 40), w = std::min(px(n ? 88 : z ? 68 : 113), sheet.w - left), h = std::min(px(n ? 85 : z ? 66 : 111), sheet.h - top);
    if (w <= 0 || h <= 0) return nullptr;
    const int light = n ? 0xFFC23C : z ? 0xE8A21C : kind == 'j' ? 0xE2242A : 0xFFFFFF, dark = n ? 0x2A1A00 : kind == 'v' ? 0xD8141C : 0xFFFFFF;
    std::vector<uint8_t> out((size_t)w * h * 4);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const auto p = straight(sheet, left + x, top + y);
            const int g = p[3] * p[2] / 255;
            uint8_t* o = &out[(size_t)(n ? y * w + x : (w - 1 - x) * h + y) * 4];
            if (n && (g < 30 || (x > 52 * k && y < 28 * k))) continue;
            for (int c = 0; c < 3; c++) o[c] = (uint8_t)(((light >> (16 - 8 * c) & 255) * g + (dark >> (16 - 8 * c) & 255) * (255 - g)) / 255);
            o[3] = (uint8_t)(z ? 255 - g * 2 / 5 : 255);
        }
    const ImagePtr b = n ? Image::straight(w, h, std::move(out)) : Image::straight(h, w, std::move(out));
    return z ? b : rimmed(b, w / 20.0f);
}

ImagePtr heart(const Image& sheet) {
    const int w = sheet.w * 62 / 614, h = sheet.h * 62 / 260;
    if (w < 1 || h < 1) return nullptr;
    const ImagePtr b = Raster(sheet).cut(sheet.w * 192 / 614, sheet.h * 44 / 260, w, h);
    std::vector<uint8_t> px = b->pixels;
    std::vector<int> next;
    for (int i = 0; i < w; i++) next.insert(next.end(), {i, w * h - 1 - i});
    for (int i = 0; i < h; i++) next.insert(next.end(), {i * w, i * w + w - 1});
    while (!next.empty()) {
        const int i = next.back();
        next.pop_back();
        uint8_t* p = &px[(size_t)i * 4];
        if (!p[3] || p[1] * 255 / p[3] >= kPaperGreen) continue;
        std::fill_n(p, 4, 0);
        if (i % w > 0) next.push_back(i - 1);
        if (i % w < w - 1) next.push_back(i + 1);
        if (i >= w) next.push_back(i - w);
        if (i < w * h - w) next.push_back(i + w);
    }
    return std::make_shared<Image>(w, h, std::move(px));
}

const int* tones(const std::string& course) {
    static constexpr int kColours[][2] = {{0xB02630, 0xEC484E}, {0x1C54C4, 0x3E82FA}, {0xCE6018, 0xFA8C32}, {0xCEA01E, 0xFACE3A}, {0x488E30, 0x78C44A}, {0x704EC4, 0x9C7AF6}};
    static constexpr int kTown[] = {0xD6BA88, 0xF0DAAE}, kCastle[] = {0x38323C, 0x544C5C}, kTemple[] = {0xC4BA48, 0xE2DA70};
    const char part = course[1];
    if (const size_t i = kAreas.find(course[0]); i != kAreas.npos && ((part >= '1' && part <= '4') || part == 'B')) return kColours[i];
    if (course[0] == 'J' && part >= '1' && part <= '8') return kTemple;
    if (course == "KP") return kCastle;
    return course == "TN" || course == "AD" ? kTown : nullptr;
}

ImagePtr pattern(const GameArt* art, const std::string& course, float u) {
    const int* two = tones(course);
    if (!two || !art || !art->space || !art->space_mask) return nullptr;
    float own[6], c[6];
    for (int i = 0; i < 6; i++) own[i] = std::pow((two[i / 3] >> (16 - 8 * (i % 3)) & 255) / 255.0f, 2.2f);
    if (course[0] == 'K')
        for (int i = 0; i < 6; i += 3) own[i] = own[i + 1] = own[i + 2] = (own[i] + own[i + 1] + own[i + 2]) / 3;
    for (int i = 0; i < 6; i++) c[i] = own[i] + (own[(i + 3) % 6] - own[i]) * (1 - kContrast) / 2;
    const Image &tint = *art->space, &mask = *art->space_mask;
    std::vector<uint8_t> px = tint.pixels;
    for (size_t i = 0; i < px.size(); i += 4) {
        const float m = mask.pixels[i + 3] / 255.0f;
        for (int k = 0; k < 3; k++) {
            const float v = (c[k] + (c[k + 3] - c[k]) * m) * std::pow(px[i + k] / 255.0f, 2.2f), shown = std::pow(std::min(1.0f, v), 1 / 2.2f);
            px[i + k] = (uint8_t)std::lround(255 * (shown + (1 - shown) * kLight));
        }
        px[i + 3] = 255;
    }
    const Image one(tint.w, tint.h, std::move(px));
    const int n = std::max(1, (int)std::lround(kTile * u));
    Raster nine(3 * one.w, 3 * one.h), out(n, n);
    for (int i = 0; i < 9; i++) nine.image(one, (float)(i % 3 * one.w), (float)(i / 3 * one.h), (float)one.w, (float)one.h);
    out.image(*nine.take(), (float)-n, (float)-n, 3.0f * n, 3.0f * n);
    return out.take();
}

void nine(Raster& to, const Image& b, float x, float y, float w, float h, float k) {
    constexpr float kSide = 70, kFoot = 100;
    const float sx[] = {0, kSide, b.w - kSide, (float)b.w}, sy[] = {0, kSide, b.h - kFoot, (float)b.h};
    const float dx[] = {x, x + kSide * k, x + w - kSide * k, x + w}, dy[] = {y, y + kSide * k, y + h - kFoot * k, y + h};
    for (int j = 0; j < 3; j++)
        for (int i = 0; i < 3; i++) {
            const Rect from{sx[i], sy[j], sx[i + 1] - sx[i], sy[j + 1] - sy[j]}, inside{dx[i], dy[j], dx[i + 1] - dx[i], dy[j + 1] - dy[j]};
            const float tw = from.w * k, th = from.h * k;
            if (tw <= 0 || th <= 0) continue;
            for (int n = 0; n * th < inside.h; n++)
                for (int m = 0; m * tw < inside.w; m++) to.tile(b, from, {dx[i] + m * tw, dy[j] + n * th, tw, th}, inside, m % 2, n % 2);
        }
}

fs::path place(const std::string& folder, const std::string& course) { return fs::path(folder) / ("v" + std::to_string(kVersion)) / course; }

void tidy(const std::string& folder, const std::string& latest) {
    std::error_code e;
    const fs::path now = place(folder, latest).parent_path();
    for (const fs::directory_entry& d : fs::directory_iterator(folder, e))
        if (d.path().filename() != now.filename()) fs::remove_all(d.path(), e);
    for (;;) {
        std::vector<std::pair<fs::file_time_type, fs::path>> all;
        for (const fs::directory_entry& d : fs::directory_iterator(now, e)) all.push_back({fs::last_write_time(d.path(), e), d.path()});
        if (all.size() <= kKept) return;
        std::erase_if(all, [&](const auto& d) { return d.second.filename() == latest; });
        const fs::path oldest = std::min_element(all.begin(), all.end())->second;
        fs::remove(oldest / "done", e);
        fs::remove_all(oldest, e);
        if (fs::exists(oldest, e)) return;
    }
}

}  // namespace

int area(const std::string& course) {
    const size_t i = kAreas.find(course[0]);
    return i == kAreas.npos ? 0 : (int)i;
}

std::string icon(char kind) {
    if (kind == 'c') return kCards;
    if (const auto f = figure(kind)) return f->file.starts_with("DisposObject/") ? std::string(1, kind) : f->name();
    const size_t i = kTeams.find(kind);
    return i == kTeams.npos ? "" : std::string("Bln.") + kTeamIcons[i];
}

bool load(const std::string& game, const std::string& folder, const std::string& language, const std::string& course, const std::vector<char>& kinds, Art& out) {
    const std::string number = std::to_string(area(course)), paper = (kAreas.find(course[0]) != kAreas.npos ? course.substr(0, 1) + "1" : course) + "_Bg";
    std::vector<Figure> want = {{"WorldMapUI/MapName", "MapName." + number}, {"Cmn/WdwStar", kSpot}};
    for (const char* b : {"Bln.0", "Bln.1", "Bln.2", "Bln.3", "Bln.8", kUnknown, kBonus}) want.push_back({"WorldMap/Bln", b});
    for (int i = 0; i < 7; i++) want.push_back({"Fld/StatusGoalStar", "GoalStar.0" + std::to_string(i)});
    want.insert(want.end(), {{"Fld/StatusPaintStar", "PaintStar.0" + number}, {"Fld/StatusPaintStar", "PaintStar.07"}, {"Fld/StatusBg", kMario}, {"Fld/StatusBg", kHeart},
                             {"Cmn/SelectCur", kExit}, {"WorldMap/GoalIcon", kSave}, {"Cmn/IconInfo", kFrame}, {"ItemIcon/ItemIcon", kNote}, {"ItemIcon/ItemIcon", kBook},
                             {"Pnl/PNL_Fld", kCard}, {"Fld/" + spoken(game, "Graphics/UI/Fld", "CheckIcon", language), kNew}});
    std::set<std::string> drawn, spare = {kCard, kNote, kBook, kHeart, kSave, kBonus};
    for (const char* l : kLayers) {
        want.push_back({"WorldTran/" + course + "_" + l, course + "_" + l});
        drawn.insert(want.back().texture);
    }
    want.push_back({"WorldTran/" + paper, paper});
    drawn.insert(paper);
    for (const char kind : kinds)
        if (const auto f = figure(kind)) {
            want.push_back(*f);
            if (f->name() != kSpot) spare.insert(f->name());
        }

    const fs::path dir = place(folder, course);
    std::error_code e;
    std::map<std::string, std::vector<ui_icons::Request>> folders;
    std::vector<std::pair<std::string, bool>> files;
    std::ostringstream key;
    key << game << "\n" << language << "\n";
    for (const Figure& f : want) {
        std::string file = f.file;
        if (file.starts_with("Panel/")) file = "Graphics/Panel/" + spoken(game, "Graphics/Panel", file.substr(6), language);
        else if (file.ends_with("/IconROBJ")) file = "Graphics/UI/Town/" + spoken(game, "Graphics/UI/Town", "IconROBJ", language);
        else file = (file.starts_with("Character/") || file.starts_with("DisposObject/") ? "Graphics/" : "Graphics/UI/") + file;
        struct stat st{};
        const bool there = !stat((game + "/content/" + file + ".bfres.lz").c_str(), &st);
        key << file << " " << f.texture << " " << (long long)st.st_size << " " << (long long)st.st_mtime << "\n";
        const std::string name = f.name();
        const size_t cut = name.find('/');
        folders[cut == name.npos ? "" : name.substr(0, cut)].push_back({file, f.texture});
        files.push_back({name, there});
    }
    const auto whole = [&] { return std::all_of(files.begin(), files.end(), [&](const auto& f) { return !f.second || fs::is_regular_file(dir / (f.first + ".rgba"), e); }); };
    std::ifstream done(dir / "done", std::ios::binary);
    if (std::string(std::istreambuf_iterator<char>(done), {}) != key.str() || !whole()) {
        fs::remove_all(dir, e);
        for (const auto& [sub, all] : folders) {
            fs::create_directories(dir / sub, e);
            ui_icons::extract(game, (dir / sub).string(), all);
        }
        if (whole()) std::ofstream(dir / "done", std::ios::binary) << key.str();
    }
    fs::last_write_time(dir, fs::file_time_type::clock::now(), e);
    tidy(folder, course);

    for (const auto& [name, there] : files) {
        if (drawn.count(name) || out.icons.count(name)) continue;
        ImagePtr b = load_rgba((dir / (name + ".rgba")).string());
        if (b && name == kHeart) b = heart(*b);
        if (!b) {
            if (spare.count(name)) continue;
            return false;
        }
        if (name == kCutter) b = rimmed(cutter(b), b->w / 20.0f);
        else if (name.starts_with("PnlImg") || name.starts_with("Thmb")) b = rimmed(b, b->h / 22.0f);
        out.icons[name] = name.find("_Lightmap") != name.npos ? b : trimmed(b);
    }
    for (const char kind : {'j', 'v', 'z', 'n'})
        if (const ImagePtr sheet = out.get(figure(kind)->name()))
            if (ImagePtr b = painted(kind, *sheet)) out.icons[std::string(1, kind)] = b;
    if (const ImagePtr card = out.get(kCard)) {
        out.icons[kCards] = trimmed(fan(card, 2));
        out.cards = raised(fan(card, 3));
    }
    out.book = out.get(kBook);
    return (out.cards || out.get(kNote)) && out.book;
}

ImagePtr backdrop(const Art& art, const std::string& folder, const std::string& course, const GameArt* colours, const Layout& at, int w, int h, bool counts) {
    const fs::path dir = place(folder, course);
    Raster out(w, h);
    const float u = at.unit;
    if (const ImagePtr tile = pattern(colours, course, u)) {
        for (int y = 0; y < h; y += tile->h)
            for (int x = 0; x < w; x += tile->w) out.image(*tile, (float)x, (float)y, (float)tile->w, (float)tile->h);
    } else if (const ImagePtr b = load_rgba((dir / ((kAreas.find(course[0]) != kAreas.npos ? course.substr(0, 1) + "1" : course) + "_Bg.rgba")).string())) {
        const float k = std::max((float)h / b->h, (float)w / b->w);
        out.image(*b, 0, 0, b->w * k, b->h * k);
    }
    for (const char* l : kLayers)
        if (const ImagePtr b = load_rgba((dir / (course + "_" + l + ".rgba")).string())) out.image(*b, 0, 0, (float)b->w * h / b->h, (float)h);
    const Image& frame = *art.get("MapName." + std::to_string(area(course)));
    const float right = at.right(), bottom = at.bottom(), side = at.side(counts);
    nine(out, frame, kMargin * u, kMargin * u, at.title() * u, kTitleTall * u, .5f * u);
    nine(out, frame, kMargin * u, kRoomY * u, (right - kMargin) * u, kRoomTall * u, .6f * u);
    nine(out, frame, kMargin * u, kLevelY * u, (right - kMargin - side - 14) * u, (bottom - kLevelY) * u, .6f * u);
    if (counts) nine(out, frame, (right - side) * u, kLevelY * u, side * u, (bottom - kLevelY - at.round()) * u, .45f * u);
    return out.take();
}

}  // namespace ui::level_art
