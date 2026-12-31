#include "button_pictures.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>

#include "release.h"
#include "runtime.h"

namespace button_pictures {
namespace {
using button_art::Ground;
using button_art::Mark;
using button_art::Style;

constexpr Spot kSpots[] = {
    {0x117a7882da356101, 96, 96, Ground::Key, 47.5f, 47.5f, 16.8f, kA},
    {0x0e5e5039f248bd0f, 96, 96, Ground::Key, 47.5f, 47.5f, 32.5f, kA},
    {0xfd3651e233b4ec69, 238, 100, Ground::Cream, 53, 49.5f, 22.8f, kA},
    {0x0a02afb29a654cd4, 230, 120, Ground::Cream, 47, 47.5f, 22.8f, kA},
    {0x3f897965f152fc47, 342, 86, Ground::Bar, 47, 43.5f, 18.8f, kA},
    {0x01c30e9d215e3b03, 342, 86, Ground::Bar, 47, 38.5f, 18.8f, kB},
    {0x6ec698ec697c3e3b, 342, 86, Ground::Bar, 46, 41.5f, 18.8f, kX},
    {0xf74c9217031a9866, 342, 86, Ground::Bar, 48, 44.5f, 18.8f, kY},
    {0x0198618e23fd0d01, 368, 86, Ground::Bar, 39, 42, 18.8f, kPlus},
    {0xf64b978d8b04ccfc, 864, 486, Ground::White, 591, 241, 8.6f, kA},
    {0xf64b978d8b04ccfc, 864, 486, Ground::White, 573, 258, 8.6f, kB},
    {0xf64b978d8b04ccfc, 864, 486, Ground::White, 573, 225, 8.6f, kX},
    {0xf64b978d8b04ccfc, 864, 486, Ground::White, 555, 241, 8.6f, kY},
    {0xf64b978d8b04ccfc, 864, 486, Ground::White, 554.5f, 284.5f, 6.3f, kPlus, 0, 0, {548, 292, 563, 297}},
    {0xf64b978d8b04ccfc, 864, 486, Ground::White, 554.5f, 305.5f, 6.3f, kMinus, 0, 0, {547, 313, 564, 319}},
    {0x15a229cd856c4972, 224, 56, Ground::Sticker, 51, 27, 14.5f, kA, 31, 72},
    {0x2c7ea3cf08cb9aa2, 224, 56, Ground::Sticker, 90, 27, 14.5f, kA, 70, 111},
    {0x3ab29d27df10cdc1, 224, 56, Ground::Sticker, 100, 27, 14.5f, kA, 80, 121},
    {0x80b2adfff8f25627, 224, 56, Ground::Sticker, 117, 27, 14.5f, kA, 97, 138},
    {0x89fc55e8a9a62d9a, 224, 56, Ground::Sticker, 91, 27, 14.5f, kA, 71, 112},
    {0xb8a6c799176a90d9, 224, 56, Ground::Sticker, 108, 27, 14.5f, kA, 88, 129},
    {0xbcac98bfef52c9b1, 224, 56, Ground::Sticker, 59, 27, 14.5f, kA, 39, 80},
    {0xc674de97088be2ff, 224, 56, Ground::Sticker, 82, 27, 14.5f, kA, 62, 103},
    {0xccd02a0fe3704c39, 224, 56, Ground::Sticker, 97, 27, 14.5f, kA, 77, 118},
    {0xcf953d9337c0c4ab, 224, 56, Ground::Sticker, 91, 27, 14.5f, kA, 71, 112},
    {0xf2b7f78d47ce97c9, 224, 56, Ground::Sticker, 76, 27, 14.5f, kA, 56, 97},
    {0x101ec4e1f6f45dc7, 224, 56, Ground::Sticker, 85, 27, 14.5f, kR, 62, 109},
    {0x122f0de693f843af, 224, 56, Ground::Sticker, 94, 27, 14.5f, kR, 71, 118},
    {0x177a3fc62bf7fbee, 224, 56, Ground::Sticker, 112, 27, 14.5f, kR, 89, 136},
    {0x22e717918d6d20f6, 224, 56, Ground::Sticker, 83, 27, 14.5f, kR, 60, 107},
    {0x31c5fc2168000af9, 224, 56, Ground::Sticker, 130, 27, 14.5f, kR, 107, 154},
    {0x4bb601d798f119f4, 224, 56, Ground::Sticker, 40, 27, 14.5f, kR, 17, 64},
    {0x5b96946eecc16677, 224, 56, Ground::Sticker, 24, 27, 14.5f, kR, 1, 48},
    {0xd153a3eee14d4bc3, 224, 56, Ground::Sticker, 103, 27, 14.5f, kR, 80, 127},
    {0xd4b4b327e6720dd2, 224, 56, Ground::Sticker, 45, 27, 14.5f, kR, 22, 69},
    {0xe6e264dbf930ac82, 224, 56, Ground::Sticker, 68, 27, 14.5f, kR, 45, 92},
    {0x282d0349409419e7, 700, 66, Ground::Title, 375.5f, 36.5f, 16.5f, kA, 357, 395},
    {0x628475430b06dba8, 700, 66, Ground::Title, 514, 36.5f, 16.5f, kA, 496, 533},
    {0x62c61c79936c48dc, 700, 66, Ground::Title, 394.5f, 36.5f, 16.5f, kA, 377, 413},
    {0x802d9da44afbc452, 700, 66, Ground::Title, 545.5f, 36.5f, 16.5f, kA, 527, 565},
    {0x94f948ea1548c17c, 700, 66, Ground::Title, 538, 36.5f, 16.5f, kA, 520, 557},
    {0xaa4be7a956349179, 700, 66, Ground::Title, 523, 36.5f, 16.5f, kA, 505, 542},
    {0xc493b51d5b2763d0, 700, 66, Ground::Title, 168, 36.5f, 16.5f, kA, 151, 186},
    {0xe8d61ddfaa656acd, 700, 66, Ground::Title, 509, 36.5f, 16.5f, kA, 491, 528},
    {0xefaa6bbfd933968a, 700, 66, Ground::Title, 579, 36.5f, 16.5f, kA, 561, 598},
    {0xf9b93d6c714f101c, 700, 66, Ground::Title, 408, 36.5f, 16.5f, kA, 391, 426},
    {0xfda6d6199f971262, 700, 66, Ground::Title, 612.5f, 36.5f, 16.5f, kA, 594, 632},
};

struct Sign {
    char16_t code;
    Slot slot;
};
constexpr Sign kSigns[] = {{0xE000, kA}, {0xE001, kB}, {0xE002, kX}, {0xE003, kY}, {0xE045, kPlus}, {0xE083, kL}, {0xE084, kR}, {0xE085, kZL}, {0xE086, kZR},
                           {0xE052, kL}, {0xE053, kR}, {0xE054, kZL}, {0xE055, kZR}, {0xE079, kUp}, {0xE07A, kDown}, {0xE07B, kLeft}, {0xE07C, kRight}, {0xE046, kMinus}};
constexpr const char* kOwn[kSlots] = {"A", "B", "X", "Y", "L", "R", "ZL", "ZR", "\u2212", "+", "L3", "R3", "\u2191", "\u2193", "\u2190", "\u2192"};

std::mutex g_mutex;
Look g_look;
std::atomic<uint64_t> g_key{0};

int sign_of(const Look& look, Slot slot) {
    if (look.style == Style::Keyboard) return -1;
    for (int i = 0; i < (int)std::size(kSigns); i++)
        if (look.names[slot] == kOwn[kSigns[i].slot]) return i;
    return -1;
}

bool same(const Look& look, Slot slot) { return look.style != Style::Keyboard && look.names[slot] == kOwn[slot]; }

bool painted(const Look& look, Slot slot, const Mark& mark) { return mark.kind != Mark::None && !(same(look, slot) && (mark.kind != Mark::Face || look.style == Style::Letters)); }

float part_of(float v) { return v - std::floor(v); }

// the first spot whose sign at this scale is the same picture
int sign_at(int spot, int scale) {
    const Spot& s = kSpots[spot];
    const auto alike = [&](const Spot& o) {
        return o.ground == s.ground && o.slot == s.slot && o.r == s.r && part_of(o.x * scale) == part_of(s.x * scale) && part_of(o.y * scale) == part_of(s.y * scale);
    };
    return (int)(std::find_if(std::begin(kSpots), std::end(kSpots), alike) - std::begin(kSpots));
}

size_t index_of(int spot, int scale) { return 2 * (size_t)spot + (scale == kLarge); }

const uint8_t* at(uint32_t address, uint32_t size) { return address >= mem::kMem2Start && address < mem::kMem2End - size ? mem::ptr(address) : nullptr; }
}

void set(Style style, const std::string& names) {
    Look look;
    look.style = style;
    size_t from = 0;
    for (std::string& n : look.names) {
        const size_t to = std::min(names.find(',', from), names.size());
        n = names.substr(from, to - from);
        from = std::min(to + 1, names.size());
    }
    if (style != Style::WiiU && !names.empty()) {
        look.key = 0xcbf29ce484222325ull ^ (uint64_t)style;
        for (const char c : names) look.key = (look.key ^ (uint8_t)c) * 0x100000001b3ull;
        look.key |= 1;
    }
    std::lock_guard<std::mutex> lk(g_mutex);
    g_look = look;
    g_key.store(look.key, std::memory_order_release);
}

uint64_t key() { return g_key.load(std::memory_order_acquire); }

Look look() {
    std::lock_guard<std::mutex> lk(g_mutex);
    return g_look;
}

char16_t glyph(int slot) {
    if (!key()) return 0;
    const Look now = look();
    if (now.names[slot].empty() || (sign_of(now, (Slot)slot) < 0 && button_art::mark_of(now.names[slot], now.style).kind == Mark::None)) return 0;
    const bool japanese = release::id() == release::Id::CS_JPN;
    for (const Sign& s : kSigns)
        if (s.slot == slot && !(japanese && s.code >= 0xE052 && s.code <= 0xE055) && !(!japanese && s.code >= 0xE083)) return s.code;
    return 0;
}

bool sized(uint32_t width, uint32_t height) {
    return std::any_of(std::begin(kSpots), std::end(kSpots), [&](const Spot& s) { return s.width == width && s.height == height; });
}

std::vector<const Spot*> spots(uint32_t width, uint32_t height, uint64_t hash) {
    std::vector<const Spot*> all;
    for (const Spot& s : kSpots)
        if (s.hash == hash && s.width == width && s.height == height) all.push_back(&s);
    return all;
}

bool changes(const std::vector<const Spot*>& spots, const Look& look) {
    return look.key && std::any_of(spots.begin(), spots.end(), [&](const Spot* s) { return painted(look, s->slot, button_art::mark_of(look.names[s->slot], look.style)); });
}

Signs::Signs(const Look& l, const std::vector<Cell>& wanted) : look(l), pictures(2 * std::size(kSpots)) {
    for (int i = 0; i < (int)std::size(kSpots); i++)
        for (const int scale : {1, kLarge}) {
            const Spot& s = kSpots[i];
            const Mark mark = button_art::mark_of(look.names[s.slot], look.style);
            if (sign_at(i, scale) == i && painted(look, s.slot, mark))
                pictures[index_of(i, scale)] = button_art::draw(s.ground, part_of(s.x * scale), part_of(s.y * scale), s.r * scale, mark, look.style);
        }
    for (const Cell& c : wanted) cell(c);
}

const std::vector<uint8_t>& Signs::cell(const Cell& c) {
    const auto [it, isNew] = cells.try_emplace(c);
    if (isNew) {
        const Mark mark = button_art::mark_of(look.names[kSigns[c.sign].slot], look.style);
        if (mark.kind != Mark::None) {
            it->second.resize((size_t)c.width * c.height);
            button_art::draw_glyph(it->second.data(), c.width, c.height, c.x0, c.y0, c.x1, c.y1, mark);
        }
    }
    return it->second;
}

std::vector<Area> areas(const std::vector<const Spot*>& spots) {
    std::vector<Area> all;
    for (const Spot* s : spots) {
        const int reach = (int)std::ceil(s->r * 1.4f) + 2;
        int x0 = (int)s->x - reach, x1 = (int)s->x + reach + 1, y0 = (int)s->y - reach, y1 = (int)s->y + reach + 1;
        if (s->to) x0 = std::min<int>(x0, s->from), x1 = std::max<int>(x1, s->to), y0 = 0, y1 = s->height;
        if (s->word.x1) x0 = std::min<int>(x0, s->word.x0), x1 = std::max<int>(x1, s->word.x1), y0 = std::min<int>(y0, s->word.y0), y1 = std::max<int>(y1, s->word.y1);
        x0 = std::max(x0, 0), y0 = std::max(y0, 0);
        all.push_back({x0, y0, std::min<int>(x1, s->width) - x0, std::min<int>(y1, s->height) - y0});
    }
    return all;
}

void paint(const std::vector<const Spot*>& spots, const Signs& signs, uint8_t* rgba, const Area& area, int scale) {
    const int w = area.width * scale, h = area.height * scale;
    const auto fill = [&](int x0, int y0, int x1, int y1, int value) {
        x0 = std::max(0, (x0 - area.x) * scale), x1 = std::min(w, (x1 - area.x) * scale);
        for (int y = std::max(0, (y0 - area.y) * scale); x0 < x1 && y < std::min(h, (y1 - area.y) * scale); y++) memset(rgba + ((size_t)y * w + x0) * 4, value, (size_t)(x1 - x0) * 4);
    };
    for (const Spot* s : spots) {
        const button_art::Picture& sign = signs.pictures[index_of(sign_at((int)(s - kSpots), scale), scale)];
        if (sign.rgba.empty()) continue;
        fill(s->from, 0, s->to, s->height, 0);
        fill(s->word.x0, s->word.y0, s->word.x1, s->word.y1, 255);
        button_art::put(rgba, w, h, sign, (int)(s->x * scale) - area.x * scale, (int)(s->y * scale) - area.y * scale, s->ground);
    }
}

Font font(uint32_t head) {
    Font f;
    f.glyphs.fill(-1);
    const uint8_t *ffnt = at(head, 0x34), *tglp = at(head + 0x34, 32);
    if (!ffnt || !tglp || memcmp(ffnt, "FFN", 3) || memcmp(ffnt + 0x14, "FINF", 4)) return f;
    f.cell_width = tglp[8];
    f.cell_height = tglp[9];
    f.columns = ld16(head + 0x34 + 20);
    f.rows = ld16(head + 0x34 + 22);
    const auto place = [&](uint32_t p) { return !p || p >= mem::kMem2Start ? p : head + p; };
    uint32_t map = place(ld32(head + 0x14 + 28));
    for (int n = 0; map && n < 256 && at(map, 0x10); n++, map = place(ld32(map + 8))) {
        const uint32_t first = ld16(map), last = ld16(map + 2), kind = ld16(map + 4), list = map + 12, count = ld16(list);
        if (last < kSigns[0].code || !at(list, kind == 1 ? 2 * (last - first + 1) : 2 + 4 * count)) continue;
        for (int i = 0; i < (int)std::size(kSigns); i++) {
            const uint32_t code = kSigns[i].code;
            if (code < first || code > last) continue;
            uint32_t g = 0xFFFF;
            if (kind == 0) g = count + code - first;
            else if (kind == 1) g = ld16(list + 2 * (code - first));
            else
                for (uint32_t k = 0; k < count; k++)
                    if (ld16(list + 2 + 4 * k) == code) g = ld16(list + 4 + 4 * k);
            if (g != 0xFFFF) f.glyphs[i] = (int)g, f.buttons = true;
        }
    }
    f.buttons &= f.columns && f.rows;
    return f;
}

static Box box_of(const Font& f, int glyph, int height) {
    const int per = f.columns * f.rows, n = glyph % per;
    return {glyph / per, n % f.columns * (f.cell_width + 1) + 1, height - 1 - (n / f.columns + 1) * (f.cell_height + 1) + 1, f.cell_width, f.cell_height};
}

std::vector<Box> boxes(const Font& f, int height) {
    std::vector<Box> all;
    for (const int g : f.glyphs)
        if (g >= 0) all.push_back(box_of(f, g, height));
    return all;
}

std::vector<Box> paint(const Font& f, Signs* signs, uint8_t* sheets, int width, int height, std::vector<Cell>& cells) {
    const int w = f.cell_width, h = f.cell_height;
    const auto row = [&](const Box& b, int y) { return sheets + ((size_t)b.layer * height + b.y + h - 1 - y) * width + b.x; };
    std::array<std::vector<uint8_t>, std::size(kSigns)> old;
    for (size_t i = 0; i < old.size(); i++) {
        if (f.glyphs[i] < 0) continue;
        old[i].resize((size_t)w * h);
        for (int y = 0; y < h; y++) memcpy(&old[i][(size_t)y * w], row(box_of(f, f.glyphs[i], height), y), w);
    }
    std::vector<Box> changed;
    for (size_t i = 0; i < old.size(); i++) {
        if (old[i].empty()) continue;
        Cell c{(int)i, w, h, w, h, 0, 0};
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++)
                if (old[i][(size_t)y * w + x] > 100) c.x0 = std::min(c.x0, x), c.x1 = std::max(c.x1, x + 1), c.y0 = std::min(c.y0, y), c.y1 = std::max(c.y1, y + 1);
        if (c.x0 >= c.x1) continue;
        if (std::find(cells.begin(), cells.end(), c) == cells.end()) cells.push_back(c);
        if (!signs || same(signs->look, kSigns[i].slot)) continue;
        const int other = sign_of(signs->look, kSigns[i].slot);
        const std::vector<uint8_t>& cell = other >= 0 && !old[other].empty() ? old[other] : signs->cell(c);
        if (cell.empty()) continue;
        const Box b = box_of(f, f.glyphs[i], height);
        for (int y = 0; y < h; y++) memcpy(row(b, y), &cell[(size_t)y * w], w);
        changed.push_back(b);
    }
    return changed;
}
}
