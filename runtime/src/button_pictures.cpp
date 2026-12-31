#include "button_pictures.h"

#include <algorithm>
#include <atomic>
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
    {0xf64b978d8b04ccfc, 864, 486, Ground::White, 573, 223.5f, 8.6f, kX},
    {0xf64b978d8b04ccfc, 864, 486, Ground::White, 555, 241, 8.6f, kY},
    {0xf64b978d8b04ccfc, 864, 486, Ground::White, 554.5f, 284.5f, 6.3f, kPlus},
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
    if (sign_of(now, (Slot)slot) < 0 && button_art::mark_of(now.names[slot], now.style).kind == Mark::None) return 0;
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

bool paint(const std::vector<const Spot*>& spots, const Look& look, uint8_t* rgba, int scale) {
    bool any = false;
    for (const Spot* s : spots) {
        const Mark mark = button_art::mark_of(look.names[s->slot], look.style);
        if (mark.kind == Mark::None || (same(look, s->slot) && (mark.kind != Mark::Face || look.style == Style::Letters))) continue;
        const int w = s->width * scale, h = s->height * scale;
        for (int y = 0; s->to && y < h; y++) memset(rgba + ((size_t)y * w + s->from * scale) * 4, 0, (size_t)(s->to - s->from) * scale * 4);
        button_art::draw(rgba, w, h, s->ground, s->x * scale, s->y * scale, s->r * scale, mark, look.style);
        any = true;
    }
    return any;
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

std::vector<Box> paint(const Font& f, const Look& look, uint8_t* sheets, int width, int height) {
    const int w = f.cell_width, h = f.cell_height, per = f.columns * f.rows;
    const auto box_of = [&](int glyph) {
        const int n = glyph % per;
        return Box{glyph / per, n % f.columns * (w + 1) + 1, height - 1 - (n / f.columns + 1) * (h + 1) + 1, w, h};
    };
    const auto row = [&](const Box& b, int y) { return sheets + ((size_t)b.layer * height + b.y + h - 1 - y) * width + b.x; };
    std::array<std::vector<uint8_t>, std::size(kSigns)> old;
    for (size_t i = 0; i < old.size(); i++) {
        if (f.glyphs[i] < 0) continue;
        old[i].resize((size_t)w * h);
        for (int y = 0; y < h; y++) memcpy(&old[i][(size_t)y * w], row(box_of(f.glyphs[i]), y), w);
    }
    std::vector<Box> boxes;
    for (size_t i = 0; i < old.size(); i++) {
        const Slot slot = kSigns[i].slot;
        if (old[i].empty() || same(look, slot)) continue;
        std::vector<uint8_t> cell(old[i].size());
        if (const int other = sign_of(look, slot); other >= 0 && !old[other].empty()) {
            cell = old[other];
        } else {
            const Mark mark = button_art::mark_of(look.names[slot], look.style);
            if (mark.kind == Mark::None) continue;
            int x0 = w, y0 = h, x1 = 0, y1 = 0;
            for (int y = 0; y < h; y++)
                for (int x = 0; x < w; x++)
                    if (old[i][(size_t)y * w + x] > 100) x0 = std::min(x0, x), x1 = std::max(x1, x + 1), y0 = std::min(y0, y), y1 = std::max(y1, y + 1);
            if (x0 >= x1) continue;
            button_art::draw_glyph(cell.data(), w, h, x0, y0, x1, y1, mark);
        }
        const Box b = box_of(f.glyphs[i]);
        for (int y = 0; y < h; y++) memcpy(row(b, y), &cell[(size_t)y * w], w);
        boxes.push_back(b);
    }
    return boxes;
}
}
