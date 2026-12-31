#pragma once
#include <array>
#include <string>

#include "canvas.h"

namespace ui {

struct PadPicture {
    enum Place { South, East, West, North, L1, R1, L2, R2, Select, Start, L3, R3, Up, Down, Left, Right, kPlaces };
    struct Button {
        std::string mark, tag;
        bool lit = false;
    };
    std::array<Button, kPlaces> buttons;
    bool shapes = false;
    std::string note;

    void draw(Canvas& canvas, Rect to) const;
};

struct StickPicture {
    struct Stick {
        float x = 0, y = 0;     // -1..1, +y = up
        float dead = 0, full = 1;
        std::string name, note;
    } sticks[2];

    void draw(Canvas& canvas, Rect to) const;
};

}  // namespace ui
