#pragma once
#include <cstdint>
#include <string>

namespace button_art {
enum class Style { WiiU, Xbox, PlayStation, Nintendo, Keyboard, Letters };

struct Mark {
    enum Kind { None, Face, Shape, Bars, View, Text } kind = None;
    int which = 0;
    std::string text;
};
Mark mark_of(const std::string& name, Style style);
std::string key_label(const std::string& name);

enum class Ground { Cream, White, Bar, Key, Sticker, Title };
void draw(uint8_t* rgba, int w, int h, Ground ground, float x, float y, float r, const Mark& mark, Style style);
void draw_glyph(uint8_t* cell, int w, int h, float x0, float y0, float x1, float y1, const Mark& mark);
}
