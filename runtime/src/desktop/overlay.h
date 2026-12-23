#pragma once
#include <SDL3/SDL.h>

#include <vector>

#include "../ui/settings_view.h"

namespace desktop::overlay {

ui::Row row();
void tick(SDL_Window* game);
void hide();
bool listening();

}  // namespace desktop::overlay
