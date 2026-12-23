#pragma once
#include <SDL3/SDL.h>

#include <string>

namespace desktop {

namespace windows {
struct Options {
    int count = 1;
    bool fullscreen = false;
    int width = 1280, height = 720;
};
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

enum class Prepared { Ready, Stopped, Failed };
Prepared prepare(const std::string& game_dir, const std::string& code_dir, std::string& error);
void close_prepare();

}  // namespace desktop
