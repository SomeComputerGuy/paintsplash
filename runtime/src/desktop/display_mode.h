#pragma once
#include <SDL3/SDL.h>

#include <optional>
#include <vector>

namespace desktop::display_mode {

// "Match display resolution to game": the mode for full screen; none: the desktop's own
std::optional<SDL_DisplayMode> wanted(SDL_DisplayID display);
bool same(const SDL_DisplayMode* a, const SDL_DisplayMode* b);
float rate(const SDL_DisplayMode* mode);
std::vector<float> rates(const SDL_DisplayMode& mode);  // the desktop's and all the display lists at this size

}  // namespace desktop::display_mode
