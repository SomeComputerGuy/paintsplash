#pragma once
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "font.h"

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
    Face face = kPlain;
    std::function<void(Canvas&, Rect)> art;
    float art_height = 0;
    struct Field {
        std::string before, composing, after;
    };
    std::optional<Field> field;
    int first = 0, cancel = 0;
};

class SetupView {
public:
    void draw(Canvas& canvas, const SetupPage& page);
    void card(Canvas& canvas, const SetupPage& page, Rect area, float d);
    Rect field_at() const { return field_; }
    int at(float x, float y) const;
    int neighbour(int from, int dx, int dy) const;

    int focus = -1, pressed = -1;

private:
    std::vector<Rect> at_;
    Rect field_;
};

}  // namespace ui
