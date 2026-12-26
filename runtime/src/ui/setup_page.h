#pragma once
#include <string>
#include <vector>

#include "plates.h"
#include "setup_art.h"

namespace ui {

struct SetupPage {
    std::string words, status, detail, info, music;
    std::vector<Button> buttons;
    float done = -1;
    int back = -1;
    bool problem = false, stopping = false, about = false, music_on = false, keep = false;

    bool empty() const { return words.empty() && status.empty() && buttons.empty(); }
};

class SetupView : public Targets {
public:
    enum Icon { None, Info, Music, About };

    void draw(Canvas& canvas, const SetupPage& page, const SetupLook* look, float seconds);
    Icon icon(int target) const;
    Rect dialog_box() const { return box_; }

private:
    void banner(Canvas& c, const SetupPage& page, float d);
    void banner_card(Canvas& c, const SetupPage& page, Rect area, float d);
    void scene(Canvas& c, const SetupPage& page, const SetupLook& look, float d, float seconds, Rect left, Rect right);
    void corner(Canvas& c, Icon icon, Rect to, const SetupPage& page, const GameArt* art);

    std::vector<Icon> icons_;
    size_t buttons_ = 0;
    SetupScene scene_;
    Parchment paper_;
    Rect box_;
    float tall_ = 0, wide_ = 0, high_ = 0, level_ = -1, level_at_ = 0;
};

}  // namespace ui
