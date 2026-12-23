#pragma once
#include <SDL3/SDL.h>

namespace desktop::text_entry {

bool wanted();
void open(SDL_Window* window);
bool is_open();
bool event(const SDL_Event& e);
void drawn();
void close();

}  // namespace desktop::text_entry
