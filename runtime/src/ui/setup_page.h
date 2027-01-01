#pragma once
#include <string>
#include <vector>

#include "plates.h"
#include "setup_art.h"

namespace ui {

struct SetupPage {
    struct Line {
        std::string text, place;
        bool folder = false;
    };
    std::string words, status, detail, info, music;
    std::vector<Button> buttons;
    std::vector<Line> lines;  // a list to choose from, fills the page; its targets come after the buttons
    float done = -1;
    int back = -1, line = 0;  // line: the one chosen at first
    bool list = false;
    bool problem = false, stopping = false, about = false, music_on = false, keep = false;

    bool empty() const { return words.empty() && status.empty() && buttons.empty(); }
};

class SetupView : public Targets {
public:
    enum Icon { None, Info, Music, About };

    void draw(Canvas& canvas, const SetupPage& page, const SetupLook* look, float seconds);
    Icon icon(int target) const;
    Rect dialog_box() const { return box_; }
    bool shows(float x, float y, int target) const { return target < (int)buttons_ || view_.w <= 0 || view_.contains(x, y); }
    void reveal() { reveal_ = true; }
    void scroll(float lines);
    void drag(float pixels) { scroll_ += pixels; }
    void top() { scroll_ = 0; }

private:
    void banner(Canvas& c, const SetupPage& page, float d);
    void banner_card(Canvas& c, const SetupPage& page, Rect area, float d);
    void scene(Canvas& c, const SetupPage& page, const SetupLook& look, float d, float seconds, Rect left, Rect right);
    float background(Canvas& c, float d);  // where the title in the picture ends
    void list(Canvas& c, const SetupPage& page, float d);
    void corner(Canvas& c, Icon icon, Rect to, const SetupPage& page, const GameArt* art);

    std::vector<Icon> icons_;
    size_t buttons_ = 0;
    SetupScene scene_;
    Parchment paper_;
    Rect box_, view_;
    bool reveal_ = false;
    float scroll_ = 0, row_ = 0, tall_ = 0, wide_ = 0, high_ = 0, level_ = -1, level_at_ = 0;
};

}  // namespace ui
