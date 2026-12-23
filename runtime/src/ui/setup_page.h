#pragma once
#include <string>
#include <vector>

#include "canvas.h"

namespace ui {

struct Button {
    enum Look { Main, Normal, Red };
    std::string text;
    Look look = Normal;
};

struct SetupPage {
    std::string title, text, problem, status, detail;
    float done = -1;
    std::vector<Button> buttons;
};

class SetupView {
public:
    void draw(Canvas& canvas, const SetupPage& page);
    int at(float x, float y) const;
    int neighbour(int from, int dx, int dy) const;

    int focus = -1, pressed = -1;

private:
    std::vector<Rect> at_;
};

}  // namespace ui
