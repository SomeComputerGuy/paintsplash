#pragma once
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "canvas.h"

namespace ui {

std::u32string wide(const std::string& utf8);

enum Face { kPlain, kTitle, kText, kTextLight, kTextOutline };
enum FontStyle { kShadow = 1, kBold = 2 };

class Font {
public:
    virtual ~Font() = default;
    virtual bool covers(const std::u32string& s) const = 0;
    virtual float width(const std::u32string& s, float size) const = 0;
    virtual float height(float size) const = 0;
    virtual void draw(Canvas& canvas, const std::u32string& s, float x, float y, float size, Color fill, Color edge, int style) const = 0;
};

using FindFont = std::function<std::pair<std::string, int>(const std::u32string&)>;  // file and index of a font of the system that has a text

void find_system_font(FindFont find);  // asked when a text has letters no loaded font has
bool use_system_font(const std::string& file, int index, const std::u32string& needed);
void use_game_fonts(const std::string& folder);
bool has_game_fonts();

const Font& font(Face face, const std::u32string& text);
std::vector<std::u32string> wrap(const Font& font, const std::u32string& text, float size, float room);

}  // namespace ui
