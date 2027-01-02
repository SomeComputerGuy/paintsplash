#include "level_pad.h"

#include <algorithm>
#include <cmath>

#include "../input.h"
#include "../map_hold.h"

namespace ui {
namespace {

constexpr float kAcross = .9f;   // of the page in a second, with the stick all the way
constexpr float kZoom = 4;       // times as large in a second
constexpr float kPatience = 1.5f;  // a level without a map, or one that cannot be read

float eased(float v) { return v * std::fabs(v); }

}  // namespace

void LevelPad::steer(LevelHud& hud, int width, float seconds) {
    using namespace input;
    const uint32_t pressed = map_hold::pressed();
    const auto way = [](uint32_t buttons, uint32_t plus, uint32_t minus) { return (buttons & plus ? 1 : 0) - (buttons & minus ? 1 : 0); };
    if ((pressed & kB) && !hud.back()) map_hold::close();
    if (pressed & kX) hud.guide();
    if (pressed & kA) hud.turn_over();
    if (pressed & kY) hud.centre();
    if (const int step = way(pressed, kRight, kLeft)) hud.next(step);
    if (const int step = way(pressed, kDown, kUp)) hud.filter(step);
    const PadState held = now();
    const float far = std::min(1.0f, std::hypot(held.lx, held.ly)), across = far * kAcross * (float)width * seconds;
    if (far > 0) hud.move(-held.lx * across, held.ly * across);
    if (const float push = std::clamp(eased(held.ry) + (float)way(held.buttons, kZR, kZL), -1.0f, 1.0f); push != 0) hud.zoom(std::pow(kZoom, push * seconds));
}

float LevelPad::step(LevelHud& hud, bool ready, int width, float seconds) {
    const bool was = open_;
    const float before = share_;
    open_ = map_hold::is_open();
    if (!open_ || !was) waited_ = 0;
    if (open_ != was) seconds = std::min(seconds, 1 / 60.0f);  // the page is not stepped as often while it is not seen
    if (open_ && ready) steer(hud, width, seconds);
    else if (open_ && (map_hold::pressed() & input::kB || (waited_ += hud.loading() ? 0 : seconds) > kPatience)) map_hold::close();
    if ((open_ && ready) || !open_) share_ = std::clamp(share_ + (open_ ? seconds : -seconds) / kFade, 0.0f, 1.0f);
    if (before > 0 && share_ <= 0) hud.closed();
    return share_ * share_ * (3 - 2 * share_);
}

}  // namespace ui
