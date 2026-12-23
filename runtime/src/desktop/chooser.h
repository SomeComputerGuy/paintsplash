#pragma once
#include <SDL3/SDL.h>

#include <functional>
#include <string>
#include <vector>

namespace desktop::chooser {

using Chosen = std::function<void(bool opened, const std::vector<std::string>& files)>;

void open(SDL_Window* window, const std::vector<SDL_DialogFileFilter>& kinds, bool many, Chosen then);
void folder(SDL_Window* window, Chosen then);
void save(SDL_Window* window, const std::vector<SDL_DialogFileFilter>& kinds, const std::string& name, Chosen then);
void tick();
void forget();

}  // namespace desktop::chooser
