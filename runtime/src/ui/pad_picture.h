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

}  // namespace ui
