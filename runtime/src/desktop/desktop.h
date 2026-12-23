#pragma once
#include <SDL3/SDL.h>

#include <string>

namespace desktop {

namespace windows {
struct Options {
    int count = 1;
    bool fullscreen = false;
    int width = 1280, height = 720;
    int x = SDL_WINDOWPOS_CENTERED, y = SDL_WINDOWPOS_CENTERED;
};
bool vulkan();
bool open(const Options& options);
void set_count(int count);
void show();
bool shown();
void close();
bool event(const SDL_Event& e);
void tick();
}  // namespace windows

namespace pad {
void init();
void event(const SDL_Event& e);
void tick();
void close();
}  // namespace pad

class Stage;
bool of_game(const std::string& folder);
bool setup(Stage& stage, const std::string& data, const std::string& first, const std::string& problem, std::string& game);
enum class Prepared { Ready, Stopped, Failed };
Prepared prepare(Stage& stage, const windows::Options& options, const std::string& game_dir, const std::string& code_dir, std::string& error);

}  // namespace desktop
