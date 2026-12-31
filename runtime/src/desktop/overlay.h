#pragma once
#include <SDL3/SDL.h>

#include <vector>

#include "../ui/settings_view.h"

namespace desktop::overlay {

ui::Row row();
void tick(SDL_Window* game);
void hide();
void say(const std::string& words);  // for a moment, over the game
bool listening();
bool offers();  // "Find the best settings": what opens the settings now starts it
bool event(const SDL_Event& e);  // true: it was for the offer

}  // namespace desktop::overlay
