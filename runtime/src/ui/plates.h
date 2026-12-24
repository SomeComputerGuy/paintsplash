#pragma once
#include <string>
#include <vector>

#include "font.h"
#include "game_art.h"

namespace ui {

constexpr Color kLabelEdge = 0xFF3D3D3D, kStripEdge = 0xFF0D1A3A, kBackEdge = 0xFF1E1E1E, kRedEdge = 0xFF94291C, kFocusInk = 0xFF6E3A00;
constexpr float kRest = 0.94f, kCursorSize = 0.42f;

struct Button {
    enum Look { Normal, Main, Cancel, Close, Red };
    std::string text;
    Look look = Normal;
    const char* picture = nullptr;
};

class Targets {
public:
    int at(float x, float y) const;
    int neighbour(int from, int dx, int dy) const;
    int next(int from, int way) const;

    int focus = -1, pressed = -1;

protected:
    std::vector<Rect> at_;
};

struct ButtonGrid {
    std::vector<Rect> at;
    float scale = 1, height = 0;
};
ButtonGrid button_grid(const std::vector<float>& texts, const std::vector<float>& pads, int most, float room, float tall, float gap);

class Parchment {
public:
    void draw(Canvas& c, Rect to, float d);

private:
    ImagePtr image_;
    float d_ = 0;
};

Rect scaled(Rect r, float k);
Color faded(Color c, float a);
void capped(Canvas& c, const ImagePtr& i, Rect to, Color plain);
void pill(Canvas& c, const ImagePtr& i, Rect to, Color tint = kWhite);
void yellow_pill(Canvas& c, const GameArt& art, Rect to, bool focused, bool down, float dim = 1);
void game_button(Canvas& c, const GameArt& art, const Button& button, bool dismiss, Rect to, float cell, bool focused, bool down, float dim = 1);
void art_button(Canvas& c, const Button& button, Rect to, float size, float d, bool focused, bool down, float dim = 1);
void centred(Canvas& c, const std::u32string& t, Face face, Rect in, float cell, Color fill, Color edge, int style = 0);
void fitted(Canvas& c, const ImagePtr& i, Rect in, float share, Color tint = kWhite);
void scroll_bar(Canvas& c, Rect view, float content, float scroll, float unit);
void cursor(Canvas& c, const GameArt& art, Rect to, float size, float in = 0, int from = 0);
bool can_draw_dialogs(const GameArt* art);

}  // namespace ui
