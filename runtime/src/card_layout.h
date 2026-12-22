#pragma once

namespace card_layout {

enum class View { Menu, Battle };

struct Scale {
    float x = 1, y = 1;
};

struct Point {
    float x = 0, y = 0;
};

inline constexpr float kGameAspect = 16.0f / 9.0f;

Scale part(float width, float height);
Scale card(View view, float width, float height);
Scale backdrop(float width, float height);
Point place(Scale part, Point p);
Point place_in_top_bar(Scale part, Point p);
float picture_aspect(float opened, float width, float height);

}
