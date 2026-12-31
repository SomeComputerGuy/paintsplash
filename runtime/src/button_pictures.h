#pragma once
#include <array>
#include <cstdint>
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
};
std::vector<const Spot*> spots(uint32_t width, uint32_t height, uint64_t hash);
bool sized(uint32_t width, uint32_t height);
bool paint(const std::vector<const Spot*>& spots, const Look& look, uint8_t* rgba, int scale);

struct Font {
    int cell_width = 0, cell_height = 0, columns = 0, rows = 0;
    std::array<int, 32> glyphs{};
    bool buttons = false;
};
struct Box {
    int layer, x, y, width, height;
};
Font font(uint32_t head);  // a font in the game's memory
std::vector<Box> paint(const Font& font, const Look& look, uint8_t* sheets, int width, int height);
}
