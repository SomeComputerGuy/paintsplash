#pragma once
#include <SDL3/SDL.h>

#include <array>
#include <functional>
#include <set>
#include <string>
#include <vector>

// Controllers that SDL has no button table for: the player presses the buttons one after another
namespace desktop::teach {

constexpr int kPlaces = 16, kSteps = kPlaces + 4;  // the places of ui::PadPicture, then both sticks to the right and up

void recall();  // the tables made before
void open();
bool event(const SDL_Event& e, bool in_game);  // true: the first press of a controller nobody was asked about yet
std::vector<SDL_JoystickID> open_to_lessons();
std::string key(SDL_JoystickID id);
std::string name(SDL_JoystickID id);
SDL_JoystickID pressed();  // one of them with a button held

class Lesson {
public:
    explicit Lesson(SDL_JoystickID id) : id_(id) {}
    SDL_JoystickID id() const { return id_; }
    int step() const { return step_; }
    bool gone() const { return !SDL_GetJoystickFromID(id_); }
    bool tick();  // true: another step
    void skip() { step_++; }
    std::string table() const;  // "" without the two buttons that nothing works without
    void keep() const;

private:
    struct Pushed {
        char kind;  // b, h, a
        int index, value;
        bool operator==(const Pushed&) const = default;
    };
    std::vector<Pushed> now(SDL_Joystick* j) const;
    bool take();

    SDL_JoystickID id_;
    int step_ = 0;
    bool ready_ = false;
    std::vector<Pushed> press_;
    std::set<std::string> used_;
    std::array<std::string, kSteps> found_;
};

}  // namespace desktop::teach
