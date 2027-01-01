#pragma once
#include <SDL3/SDL.h>

#include <string>

namespace desktop::menu {

enum class Wish { None, Quit, Restart, Plain };

void prepare(const std::string& game, const std::string& folder, const std::string& languages);
void open();
void tell(const std::string& words);
bool is_open();
Wish event(const SDL_Event& e);
Wish tick();
void close(bool back_to_game = true);

}  // namespace desktop::menu
