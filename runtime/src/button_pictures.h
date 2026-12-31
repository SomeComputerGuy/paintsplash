#pragma once
#include <array>
#include <compare>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "button_art.h"

namespace button_pictures {
enum Slot { kA, kB, kX, kY, kL, kR, kZL, kZR, kMinus, kPlus, kL3, kR3, kUp, kDown, kLeft, kRight, kSlots };

struct Look {
    button_art::Style style = button_art::Style::WiiU;
    std::array<std::string, kSlots> names;
    uint64_t key = 0;  // 0: the game's own pictures
};

void set(button_art::Style style, const std::string& names);
uint64_t key();
Look look();
char16_t glyph(int slot);  // the sign in the game's text font that shows this button now, 0: none

struct Spot {
    uint64_t hash;
    uint16_t width, height;
    button_art::Ground ground;
    float x, y, r;
    Slot slot;
    int16_t from = 0, to = 0;  // columns of the old sign that are cleared first
    struct {
        int16_t x0, y0, x1, y1;
    } word{};  // the button's name on the paper beside it, wiped
};
std::vector<const Spot*> spots(uint32_t width, uint32_t height, uint64_t hash);
bool sized(uint32_t width, uint32_t height);

// One sign of a text font: which, the size of its cell and the box it fills there
struct Cell {
    int sign, width, height, x0, y0, x1, y1;
    auto operator<=>(const Cell&) const = default;
};
constexpr int kLarge = 3;  // the one step besides the game's own size
// Everything a look needs, painted ahead
struct Signs {
    Look look;
    std::vector<button_art::Picture> pictures;
    std::map<Cell, std::vector<uint8_t>> cells;
    Signs(const Look& look, const std::vector<Cell>& cells);
    const std::vector<uint8_t>& cell(const Cell& c);
};
bool changes(const std::vector<const Spot*>& spots, const Look& look);
struct Area {
    int x, y, width, height;
};
std::vector<Area> areas(const std::vector<const Spot*>& spots);  // of the picture that painting may change
void paint(const std::vector<const Spot*>& spots, const Signs& signs, uint8_t* rgba, const Area& area, int scale);  // rgba: that area, enlarged

struct Font {
    int cell_width = 0, cell_height = 0, columns = 0, rows = 0;
    std::array<int, 32> glyphs{};
    bool buttons = false;
};
struct Box {
    int layer, x, y, width, height;
};
Font font(uint32_t head);  // a font in the game's memory
std::vector<Box> boxes(const Font& font, int height);  // of all signs it has
std::vector<Box> paint(const Font& font, Signs* signs, uint8_t* sheets, int width, int height, std::vector<Cell>& cells);  // cells: those found are added
}
