#pragma once
#include <SDL3/SDL.h>

#include <functional>
#include <string>
#include <vector>

#include "../ui/dialog.h"
#include "../ui/setup_page.h"
#include "../vk/vk_window.h"
#include "controls.h"

namespace desktop {

namespace windows {
gfx::HdrOffer hdr_offer();
struct Frame {
    // the normal window, also while it is maximised or in full screen, as SDL counts: Windows and X11 pixels, Mac and Wayland points
    int width = 1280, height = 720;
    int x = SDL_WINDOWPOS_CENTERED, y = SDL_WINDOWPOS_CENTERED;
    bool maximised = false, fullscreen = false;

    void follow(SDL_Window* window);
    Frame of(SDL_Window* window) const;
    bool placed() const { return x != SDL_WINDOWPOS_CENTERED; }
    SDL_Window* open(const char* title, SDL_WindowFlags flags, SDL_DisplayID otherwise = 0) const;  // otherwise: the display for a window without a place
    void apply(SDL_Window* window) const;  // maximised, full screen

    SDL_Rect seen{};
    Uint64 since = 0;
    bool told = false;
};
struct Options {
    int count = 1;
    Frame game, pad{854, 480};
    bool handed_over = false;  // by the program before this one: then neither the arguments nor the settings decide
};
void hand_over(const Options& options);
void take_over(Options& options);
enum class Graphics { None, Software, Card };
Graphics graphics(std::string& name);
bool open(const Options& options);
void set_count(int count);
void show();
bool shown();
void look_for_cover();
void try_out();
void options_changed();
void close();
void keep_answering(const std::function<void()>& change);
bool event(const SDL_Event& e);
void tick();
int count();
bool wide();
bool fullscreen();
void set_fullscreen(bool on);
void switch_second();
Options place();
float refresh_rate();
std::vector<float> refresh_rates();  // also those the display has once a frame rate needs them
void match_display_soon(Uint64 ms);
void keep_shown(bool on);  // while a window of the system is asked for a file
SDL_Window* game();
bool pad_size(int& width, int& height);
bool game_size(int& width, int& height);
SDL_Renderer* renderer(SDL_Window* window);
SDL_Window* lend();
void take_back();
}  // namespace windows

namespace pad {
void init();
void event(const SDL_Event& e);
void tick();
void close();
void hold(bool on);
void tap(uint32_t button);
void refresh();
bool settings_wanted();
void set_rumble(bool on);
void set_rumble_strength(int which);  // weak, normal, strong
bool can_rumble();
void test_rumble();
struct Press {
    SDL_JoystickID pad;
    int code;
    bool down;
};
bool next(Press& press);
int wheel_code(const SDL_MouseWheelEvent& wheel);
controls::Pad last();
controls::Pad about(SDL_JoystickID id);
controls::Push stick_of(SDL_JoystickID id, bool right);  // as it is pushed, before the dead zone
std::string button(int slot, const char* none = "\u2014");  // the name of what does the Wii U's button now, as the game's pictures show it
controls::ButtonMap map_of(SDL_JoystickID id);
void maps_changed();
void tell_marks();
bool take_new(controls::Pad& pad);
SDL_JoystickID take_unknown();
void taught(SDL_JoystickID id);
}  // namespace pad

class Stage;
bool of_game(const std::string& folder);
bool setup(Stage& stage, const std::string& data, const std::string& first, const std::string& problem, std::string& game);  // game: the one there is, or empty
enum class Prepared { Ready, Quit, Remove };
Prepared prepare(Stage& stage, const windows::Options& options, const std::string& game_dir, const std::string& code_dir);
bool prepared(const std::string& game_dir, const std::string& code_dir);
ui::SetupPage preparing();
ui::Dialog about();

}  // namespace desktop
