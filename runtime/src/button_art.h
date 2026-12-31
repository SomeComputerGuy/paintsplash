#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace button_art {
enum class Style { WiiU, Xbox, PlayStation, Nintendo, Keyboard, Letters };

struct Mark {
    enum Kind { Face, Shape, Bars, View, Share, Text } kind = Text;  // Text without a text: an empty cap
    int which = 0;
    std::string text;
};
Mark mark_of(const std::string& name, Style style);
std::string key_label(const std::string& name);
std::string key_labels(const std::string& names);  // of a list with commas

enum class Ground { Cream, White, Bar, Key, Sticker, Title };
struct Picture {
    int x = 0, y = 0, width = 0, height = 0;  // from the pixel it is put at
    std::vector<uint8_t> rgba;
};
Picture draw(Ground ground, float x, float y, float r, const Mark& mark, Style style);
void put(uint8_t* rgba, int w, int h, const Picture& picture, int x, int y, Ground ground);
void draw_glyph(uint8_t* cell, int w, int h, float x0, float y0, float x1, float y1, const Mark& mark);
}
