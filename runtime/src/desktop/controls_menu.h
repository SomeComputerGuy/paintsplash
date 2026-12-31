#pragma once
#include <SDL3/SDL.h>

#include <functional>
#include <vector>

#include "../ui/settings_view.h"
#include "controls.h"

namespace desktop::controls_menu {

std::vector<ui::Row> rows();
void offer(const controls::Pad& pad, std::function<void()> end);
void offer_lesson(SDL_JoystickID unknown, std::function<void()> end);
bool event(const SDL_Event& e);
void tick();
void reset();
bool sticks_shown();

}  // namespace desktop::controls_menu
