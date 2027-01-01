#pragma once
#include <SDL3/SDL.h>

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "../button_art.h"

namespace desktop::controls {

constexpr int kNone = -1, kLeftTrigger = 100, kRightTrigger = 101;
constexpr int kMouse = 1000, kWheelUp = 1100, kWheelDown = 1101;  // among the keys: kMouse + SDL's number of the button
constexpr int kButtons = 16, kGameMenu = 8, kPlus = 9;
extern const uint32_t kBits[kButtons];

enum Stick { kLeftUp = kButtons, kLeftDown, kLeftLeft, kLeftRight, kRightUp, kRightDown, kRightLeft, kRightRight };
enum Action { kSaveState = kRightRight + 1, kLoadState, kMute, kFast, kPerf, kFullscreen, kSecondWindow, kSlots };

template <int N>
constexpr std::array<int, N> no_codes() {
    std::array<int, N> a;
    a.fill(kNone);
    return a;
}

// A slot without a usual code (a shortcut, a stick direction) can borrow one from a Wii U button and gives it back.
// Wii U buttons swap theirs; every one of them has a code or waits for a lent one.
template <int N>
struct Map {
    std::array<int, N> code;
    std::array<int, N> lent = no_codes<N>();  // what the slot gets back when its borrower lets go
    void assign(int slot, int to, const Map& usual);
    int loses(int slot, int to, const Map& usual) const;  // the slot that assign() would leave without a code, or kNone
    void borrow_as(const Map& other, const Map& usual);   // the slots without a usual code as in the other map
    int slot_of(int code) const;
    void give_back(int slot);
    bool operator==(const Map&) const = default;
};
using ButtonMap = Map<kSlots>;
using KeyMap = Map<kSlots>;

struct Pad {
    SDL_JoystickID id = 0;
    std::string key, name;
    SDL_GamepadType type = SDL_GAMEPAD_TYPE_UNKNOWN;
    SDL_GamepadButtonLabel face[4] = {};
    uint32_t has = ~0u;  // its buttons, then the two triggers
    bool wii_remote = false;  // with its own buttons, not those of a Classic Controller
};
Pad describe(SDL_Gamepad* pad);

ButtonMap usual_buttons();
ButtonMap by_letters(const Pad& pad);
bool letters_differ(const Pad& pad);
ButtonMap with_face(const Pad& pad, bool letters);  // the usual buttons or those by letters; shortcuts and stick directions stay
bool set_by_letters(const Pad& pad);
bool is_sony(const Pad& pad);
ButtonMap buttons(const Pad& pad);
void keep(const Pad& pad, const ButtonMap& map);
bool known(const Pad& pad);
bool asked(const Pad& pad);
void set_asked(const Pad& pad);

constexpr int kStickStep = 5, kDeadMost = 45, kFullLeast = 50;
struct Zone {
    int dead = 15, full = 100;  // percent of the way
    bool operator==(const Zone&) const = default;
};
struct Push {
    float x = 0, y = 0;
};
Push scaled(float x, float y, const Zone& zone);
struct Sticks {
    Zone left, right;
    bool operator==(const Sticks&) const = default;
};
Sticks sticks(const Pad& pad);
void keep(const Pad& pad, const Sticks& sticks);

bool selects(const ButtonMap& map, int code);
bool goes_back(const ButtonMap& map, int code);
struct ListButtons {
    int choose, back;
};
ListButtons list_buttons(const Pad& pad);  // in the list of files: the bottom and the right one until the player has set the controller up
std::string list_hint(const Pad& pad);

KeyMap usual_keys();
KeyMap keys();
void keep(const KeyMap& map);
bool key_assignable(int code);
int second_key(const KeyMap& map, int slot);

bool easy();
std::vector<std::string> names(bool easy = false);
std::string mark(const Pad& pad, int code);
std::string place(const Pad& pad, int code);
std::string word(const std::string& mark);  // a short mark as it stands in a sentence
std::string short_mark(const Pad& pad, int code);
std::string short_marks(const Pad& pad, const ButtonMap& map, bool easy);
std::string key_marks(const KeyMap& map);
button_art::Style style(const Pad& pad);
Pad pad_like(button_art::Style style);
std::string key_name(int code);

}  // namespace desktop::controls
