#pragma once
#include "level_hud.h"

namespace ui {

// The level map by the GamePad's buttons while the game waits for it (map_hold.h). One for each page; the host calls step() for every picture of it
class LevelPad {
public:
    static constexpr float kFade = .35f;  // not longer than the game takes to stop and to go on
    // ready, width: the page's. How much of a page over the game is to be seen, 0 to 1
    float step(LevelHud& hud, bool ready, int width, float seconds);
    bool open() const { return open_; }

private:
    void steer(LevelHud& hud, int width, float seconds);

    bool open_ = false;
    float share_ = 0, waited_ = 0;
};

}  // namespace ui
