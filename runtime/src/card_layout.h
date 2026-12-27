#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <vector>

namespace card_layout {

enum class View { Menu, Battle };

struct Scale {
    float x = 1, y = 1;
};

struct Point {
    float x = 0, y = 0;
};

inline constexpr float kHalfWidth = 640, kHalfHeight = 360;
inline constexpr float kGameAspect = 16.0f / 9.0f;

Scale part(float width, float height);
Scale window(Scale part, float largest);
Scale card(View view, float width, float height);
struct Row {
    float step, edge;
    int cards;
};
Row row(float size, float part = 1);
Scale backdrop(float width, float height);
Point place(Scale part, Point p);
Point place_in_top_bar(Scale part, Point p);
Point below_top_bar(Scale part, Point p);
float across(float part, float x, bool tab);
Point keep_to_edges(Scale part, Point p);
Point touch_border(Scale part, Point p);
Scale table(Scale card, Point& centre);

struct Corner {
    Point at;
    uint8_t u, v;
};
using Piece = std::array<Corner, 4>;
inline constexpr int kMostPieces = 128;
std::vector<Piece> dashed_frame(Scale part);

struct Gap {
    float y, share, plain;
};
using Gaps = std::span<const Gap>;
inline constexpr int kMostPagePieces = 48;
float extra_height(Scale part);
float extra_side(Scale part);
std::vector<Piece> three_slices(float half, float half_height, float side, uint8_t cap, uint8_t top = 0);
std::vector<Piece> wide_picture(float side, int pattern, float size = 1);
float drop(Gaps gaps, float extra, float y);
struct Sheet {
    float half_width = kHalfWidth, half_height = kHalfHeight;
    int pattern = 51, periods = 2;

    constexpr float unit() const { return 2 * half_height / 255; }
    constexpr float at(int row) const { return half_height - row * unit(); }
};
std::vector<Piece> tall_picture(Gaps gaps, float extra, Sheet sheet = {});

float picture_aspect(float opened, float width, float height);
float shown_aspect(float made, bool whole, float width, float height);
bool made_for(float made, bool whole, float width, float height);

}
