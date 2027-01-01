#pragma once
#include <SDL3/SDL.h>

#include <functional>
#include <string>
#include <vector>

#include "browse.h"

// Asks for files or a folder while the settings are open: with the window of the system, or with pages of our own where that one cannot be had
namespace desktop::chooser {

using Chosen = std::function<void(const std::vector<std::string>& files)>;
using Also = decltype(browse::Question::also);

void open(SDL_Window* window, const std::string& title, const std::vector<SDL_DialogFileFilter>& kinds, browse::Want want, Chosen then, Also also = {});  // not File: several files
void folder(SDL_Window* window, const std::string& title, browse::Want want, Chosen then, Also also = {});
void save(SDL_Window* window, const std::string& title, const std::vector<SDL_DialogFileFilter>& kinds, const std::string& name, Chosen then);
bool ours();  // our list is open, or a question that follows from it
void tick();
void forget();

}  // namespace desktop::chooser
