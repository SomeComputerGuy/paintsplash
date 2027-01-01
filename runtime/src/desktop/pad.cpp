#include <SDL3/SDL.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <set>
#include <thread>
#include <utility>
#include <vector>

#include "../android/jni_bridge.h"
#include "../button_pictures.h"
#include "../game_menu.h"
#include "../input.h"
#include "../platform.h"
#include "../runtime.h"
#include "../ui/texts.h"
#include "controls.h"
#include "desktop.h"
#include "options.h"
#include "pointer.h"
#include "shortcuts.h"
#include "steam_overlay.h"
#include "teach.h"

namespace desktop::pad {
namespace {

constexpr int kTriggerDown = 16384;
constexpr float kStickUsed = 0.5f, kStickLetGo = 0.4f;
constexpr Uint64 kTap = 100, kNotch = 50;
constexpr size_t kNotches = 3;
constexpr size_t kPatterns = 5;
constexpr Uint16 kMotors[] = {0x4000, 0x8000, 0xFFFF};
constexpr Uint32 kTest = 400;
constexpr Uint64 kSettings = 600;

struct Open {
    SDL_Gamepad* sdl;
    controls::Pad about;
    controls::ButtonMap map;
    controls::Sticks sticks;
    std::set<int> down;
    bool used[2] = {};  // each stick, until it is let go
};

using controls::scaled;
using Stick = controls::Push;

std::vector<Open> g_pads;
controls::KeyMap g_keys = controls::usual_keys();
std::set<int> g_mouse;     // its buttons that are down, and the wheel for a moment at each notch
std::deque<int> g_wheel;   // notches still to be pressed; the first one is down until g_notch_until
Uint64 g_notch_until = 0;
std::deque<Press> g_presses;
std::mutex g_mutex;
std::condition_variable g_wake;
SDL_JoystickID g_last = 0;
std::deque<std::vector<bool>> g_patterns;
bool g_stop_pattern = false, g_closed = false;
Uint16 g_motor = kMotors[1];
std::thread g_player;
Uint64 g_tap_until = 0, g_hold_since = 0;
uint32_t g_tap = 0, g_ignored = 0;
int g_hold_code = controls::kNone;
SDL_JoystickID g_hold_pad = 0, g_new = 0, g_unknown = 0;
bool g_held = false, g_settings = false, g_rumble = true, g_keys_used = false;
game_menu::Input g_input = game_menu::Input::Touch;

Stick pushed(SDL_Gamepad* p, bool right) {
    return {SDL_GetGamepadAxis(p, right ? SDL_GAMEPAD_AXIS_RIGHTX : SDL_GAMEPAD_AXIS_LEFTX) / 32767.0f, -SDL_GetGamepadAxis(p, right ? SDL_GAMEPAD_AXIS_RIGHTY : SDL_GAMEPAD_AXIS_LEFTY) / 32767.0f};
}

Stick stick(const Open& p, bool right) {
    const Stick s = pushed(p.sdl, right);
    return scaled(s.x, s.y, right ? p.sticks.right : p.sticks.left);
}

void further(Stick& s, const Stick& other) {
    if (std::hypot(other.x, other.y) > std::hypot(s.x, s.y)) s = other;
}

bool waits(const controls::ButtonMap& map, int code) {
    return map.slot_of(code) < controls::kButtons && ((code == SDL_GAMEPAD_BUTTON_BACK && !controls::easy()) || code == map.code[controls::kGameMenu] || code == map.code[controls::kPlus]);
}

void send() {
    if (g_held) return;
    if (steam_overlay::open()) return input::set_pad(0, 0, 0, 0, 0);
    uint32_t bits = 0;
    Stick left, right;
    for (const Open& p : g_pads) {
        for (int i = 0; i < controls::kButtons; i++)
            if (p.down.contains(p.map.code[i]) && !waits(p.map, p.map.code[i])) bits |= controls::kBits[i];
        const auto held = [&p](int slot) { return p.down.contains(p.map.code[slot]); };
        const auto way = [&held](int minus, int plus) { return (float)held(plus) - (float)held(minus); };
        if (held(controls::kFast)) bits |= input::kFast;
        further(left, stick(p, false));
        further(right, stick(p, true));
        further(left, scaled(way(controls::kLeftLeft, controls::kLeftRight), way(controls::kLeftDown, controls::kLeftUp), {}));
        further(right, scaled(way(controls::kRightLeft, controls::kRightRight), way(controls::kRightDown, controls::kRightUp), {}));
    }
    if ((bits & (input::kUp | input::kDown)) && controls::easy()) bits |= input::kEasy;
    const bool* down = SDL_GetKeyboardState(nullptr);
    const bool alt = SDL_GetModState() & SDL_KMOD_ALT;
    const auto held = [&](int slot) {
        const int key = g_keys.code[slot], second = controls::second_key(g_keys, slot);
        return (key > controls::kMouse ? g_mouse.contains(key) : key != controls::kNone && down[key] && !(alt && key == SDL_SCANCODE_RETURN)) || (second != controls::kNone && down[second]);
    };
    for (int i = 0; i < controls::kButtons; i++)
        if (i != controls::kGameMenu && i != controls::kPlus && held(i)) bits |= controls::kBits[i];
    if (held(controls::kFast)) bits |= input::kFast;
    g_ignored &= bits;
    const auto keys = [&](int minus, int plus) { return (float)held(plus) - (float)held(minus); };
    further(left, scaled(keys(controls::kLeftLeft, controls::kLeftRight), keys(controls::kLeftDown, controls::kLeftUp), {}));
    further(right, scaled(keys(controls::kRightLeft, controls::kRightRight), keys(controls::kRightDown, controls::kRightUp), {}));
    bits &= ~g_ignored;
    pointer::steer(bits, left.x, left.y, right.x, right.y);
    input::set_pad(bits | (SDL_GetTicks() < g_tap_until ? g_tap : 0), left.x, left.y, right.x, right.y);
}

void menu_button() {
    if (game_menu::toggle()) tap(input::kB);
}

void hold_begins(int code, SDL_JoystickID pad) {
    g_hold_since = SDL_GetTicks();
    g_hold_code = code;
    g_hold_pad = pad;
}

void hold_ends(int slot) {
    g_hold_code = controls::kNone;
    if (slot == controls::kGameMenu) menu_button();
    else if (slot != controls::kNone) tap(controls::kBits[slot]);
}

Open* find(SDL_JoystickID id) {
    const auto at = std::find_if(g_pads.begin(), g_pads.end(), [id](const Open& p) { return p.about.id == id; });
    return at == g_pads.end() ? nullptr : &*at;
}

void use_keys(bool on) {
    if (std::exchange(g_keys_used, on) != on) tell_marks();
}

void note_input(game_menu::Input input) {
    g_input = input;
    if (input == game_menu::Input::Pad) use_keys(false);
    game_menu::used(input, input == game_menu::Input::Keys ? controls::key_name(g_keys.code[controls::kGameMenu]) : "");
}

bool first_press(const controls::Pad& pad) {
    static std::set<std::string> offered;
    return !controls::asked(pad) && offered.insert(pad.key).second;
}

void last_used(const Open& p) {
    std::lock_guard<std::mutex> lk(g_mutex);
    if (std::exchange(g_last, p.about.id) != p.about.id) tell_marks();
}

void pressed(Open& p, int code, bool down) {
    if (down == p.down.contains(code)) return;
    if (down) {
        p.down.insert(code);
        last_used(p);
    } else p.down.erase(code);
    if (g_held) return g_presses.push_back({p.about.id, code, down});
    if (down) {
        note_input(game_menu::Input::Pad);
        if (first_press(p.about)) {
            g_new = p.about.id;
            g_ignored = ~0u;
            return;
        }
    }
    if (code == SDL_GAMEPAD_BUTTON_GUIDE) {
        g_settings |= down;
    } else if (const int slot = p.map.slot_of(code); slot >= controls::kSaveState) {
        if (down) shortcuts::run(slot);
    } else if (controls::easy()) {
        if (down && code == p.map.code[controls::kPlus]) g_settings = true;
        else if (down && code == p.map.code[controls::kGameMenu]) tap(game_menu::select());
    } else if (down && waits(p.map, code)) {
        hold_begins(code, p.about.id);
    } else if (!down && code == g_hold_code && p.about.id == g_hold_pad) {
        hold_ends(code == p.map.code[controls::kGameMenu] ? controls::kGameMenu : p.map.slot_of(code));
    }
}

void key_pressed(int code, bool alt) {
    note_input(game_menu::Input::Keys);
    const int slot = g_keys.slot_of(code);
    if (slot != controls::kNone || code == controls::second_key(g_keys, 0)) use_keys(true);
    if (code == SDL_SCANCODE_ESCAPE) g_settings = true;
    else if ((slot == controls::kGameMenu || slot == controls::kPlus) && !alt) hold_begins(code, 0);
    else if (slot >= controls::kSaveState) shortcuts::run(slot);
}

void key_released(int code) {
    if (!g_held && !g_hold_pad && code == g_hold_code) hold_ends(g_keys.slot_of(code));
}

void mouse(int code, bool down) {
    if (!down) {
        if (g_mouse.erase(code)) key_released(code);
    } else if (g_mouse.insert(code).second) key_pressed(code, false);
}

void next_notch(Uint64 now) {
    if (g_wheel.empty() || now < g_notch_until) return;
    const int code = g_wheel.front();
    if (g_mouse.contains(code)) {
        mouse(code, false);
        g_wheel.pop_front();
    } else mouse(code, true);
    g_notch_until = now + kNotch;
    send();
}

void drop_mouse() {
    g_mouse.clear();
    g_wheel.clear();
}

void motor(Uint16 strength, Uint32 ms) {
    if (SDL_Gamepad* p = SDL_GetGamepadFromID(g_last)) SDL_RumbleGamepad(p, strength, strength, ms);
}

void play() {
    platform::set_thread_name("rumble");
    std::unique_lock<std::mutex> lk(g_mutex);
    while (!g_closed) {
        g_wake.wait(lk, [] { return g_closed || !g_patterns.empty(); });
        if (g_closed) return;
        const std::vector<bool> steps = g_patterns.front();
        g_stop_pattern = false;
        auto at = std::chrono::steady_clock::now();
        for (size_t i = 0; i < steps.size() && !g_stop_pattern && !g_closed;) {
            size_t end = i;
            while (end < steps.size() && steps[end] == steps[i]) end++;
            const auto run = std::chrono::microseconds((end - i) * 1000000 / 60);
            if (steps[i]) motor(g_motor, (Uint32)(run.count() / 1000));
            at += run;
            g_wake.wait_until(lk, at, [] { return g_stop_pattern || g_closed; });
            i = end;
        }
        if (!g_patterns.empty()) g_patterns.pop_front();
    }
}

void add(SDL_JoystickID id) {
    if (find(id)) return;
    if (SDL_Gamepad* p = SDL_OpenGamepad(id)) {
        const controls::Pad about = controls::describe(p);
        g_pads.push_back({p, about, controls::buttons(about), controls::sticks(about), {}});
        std::lock_guard<std::mutex> lk(g_mutex);
        g_last = id;
        tell_marks();
        LOG("[input] controller: %s", about.name.c_str());
    }
}

void remove(SDL_JoystickID id) {
    std::lock_guard<std::mutex> lk(g_mutex);
    std::erase_if(g_pads, [id](const Open& p) {
        if (p.about.id != id) return false;
        SDL_CloseGamepad(p.sdl);
        return true;
    });
    if (g_hold_pad == id) g_hold_code = controls::kNone;
    if (g_last == id) g_last = g_pads.empty() ? 0 : g_pads.back().about.id;
    tell_marks();
}

}  // namespace

void init() {
    g_keys = controls::keys();
    int n = 0;
    if (SDL_JoystickID* ids = SDL_GetGamepads(&n)) {
        for (int i = 0; i < n; i++) add(ids[i]);
        SDL_free(ids);
    }
    teach::open();
    tell_marks();
    g_player = std::thread(play);
}

void event(const SDL_Event& e) {
    if (teach::event(e, !g_held && !steam_overlay::open())) g_unknown = e.jbutton.which;
    switch (e.type) {
    case SDL_EVENT_KEYMAP_CHANGED: tell_marks(); break;
    case SDL_EVENT_GAMEPAD_ADDED: add(e.gdevice.which); break;
    case SDL_EVENT_GAMEPAD_REMOVED: remove(e.gdevice.which); break;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
    case SDL_EVENT_GAMEPAD_BUTTON_UP:
        if (steam_overlay::open()) break;
        if (Open* p = find(e.gbutton.which)) pressed(*p, e.gbutton.button, e.gbutton.down);
        break;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION: {
        if (steam_overlay::open()) break;
        const int axis = e.gaxis.axis;
        if (Open* p = find(e.gaxis.which); p && axis >= SDL_GAMEPAD_AXIS_LEFT_TRIGGER) {
            pressed(*p, axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER ? controls::kLeftTrigger : controls::kRightTrigger, e.gaxis.value > kTriggerDown);
        } else if (p) {
            const bool right = axis == SDL_GAMEPAD_AXIS_RIGHTX || axis == SDL_GAMEPAD_AXIS_RIGHTY;
            const Stick s = pushed(p->sdl, right);
            const float far = std::hypot(s.x, s.y);
            const bool was = p->used[right];
            p->used[right] = far > (was ? kStickLetGo : kStickUsed);
            if (p->used[right] && !was) {
                last_used(*p);
                if (!g_held) note_input(game_menu::Input::Pad);
            }
        }
        break;
    }
    case SDL_EVENT_MOUSE_BUTTON_DOWN: {
        if (g_held) return;
        const int code = controls::kMouse + e.button.button;
        if (g_keys.slot_of(code) == controls::kNone) return note_input(game_menu::Input::Touch);
        mouse(code, true);
        break;
    }
    case SDL_EVENT_MOUSE_BUTTON_UP:
        if (!g_mouse.contains(controls::kMouse + e.button.button)) return;
        mouse(controls::kMouse + e.button.button, false);
        break;
    case SDL_EVENT_MOUSE_WHEEL: {
        const int code = g_held ? controls::kNone : wheel_code(e.wheel);
        if (code != controls::kNone && g_keys.slot_of(code) != controls::kNone && g_wheel.size() < kNotches) g_wheel.push_back(code);
        next_notch(SDL_GetTicks());
        return;
    }
    case SDL_EVENT_WINDOW_FOCUS_LOST:
        if (g_mouse.empty() && g_wheel.empty()) return;
        drop_mouse();
        break;
    case SDL_EVENT_KEY_DOWN:
        if (!g_held && !e.key.repeat) key_pressed(e.key.scancode, e.key.mod & SDL_KMOD_ALT);
        break;
    case SDL_EVENT_KEY_UP: key_released(e.key.scancode); break;
    default: return;
    }
    send();
}

void tick() {
    static bool was_overlay = false;
    const bool overlay = steam_overlay::open();
    if (overlay != was_overlay) {
        was_overlay = overlay;
        if (overlay) {
            g_tap_until = 0;
            g_hold_code = controls::kNone;
            for (Open& p : g_pads) p.down.clear();
            input::set_pad(0, 0, 0, 0, 0);
        } else {
            send();
        }
    }
    if (overlay) return;
    next_notch(SDL_GetTicks());
    if (g_hold_code != controls::kNone && SDL_GetTicks() - g_hold_since >= kSettings) {
        g_hold_code = controls::kNone;
        g_settings = true;
    }
    if (g_tap_until && SDL_GetTicks() >= g_tap_until) {
        g_tap_until = 0;
        send();
    }
}

void tap(uint32_t button) {
    g_tap = button;
    g_tap_until = SDL_GetTicks() + kTap;
    send();
}

void hold(bool on) {
    g_held = on;
    g_tap_until = 0;
    g_hold_code = controls::kNone;
    g_presses.clear();
    drop_mouse();
    if (on) return input::set_pad(0, 0, 0, 0, 0);
    g_ignored = ~0u;
    send();
}

void refresh() { send(); }

bool settings_wanted() { return std::exchange(g_settings, false); }

void set_rumble(bool on) {
    std::lock_guard<std::mutex> lk(g_mutex);
    g_rumble = on;
    if (!on) motor(0, 0);
}

void set_rumble_strength(int which) {
    std::lock_guard<std::mutex> lk(g_mutex);
    g_motor = kMotors[std::clamp(which, 0, 2)];
}

bool can_rumble() {
    std::lock_guard<std::mutex> lk(g_mutex);
    SDL_Gamepad* p = SDL_GetGamepadFromID(g_last);
    return p && SDL_GetBooleanProperty(SDL_GetGamepadProperties(p), SDL_PROP_GAMEPAD_CAP_RUMBLE_BOOLEAN, false);
}

void test_rumble() {
    std::lock_guard<std::mutex> lk(g_mutex);
    motor(g_motor, kTest);
}

int wheel_code(const SDL_MouseWheelEvent& wheel) {
    const int way = wheel.integer_y * (wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -1 : 1);
    return way > 0 ? controls::kWheelUp : way < 0 ? controls::kWheelDown : controls::kNone;
}

bool next(Press& p) {
    if (g_presses.empty()) return false;
    p = g_presses.front();
    g_presses.pop_front();
    return true;
}

controls::Pad last() {
    const Open* p = find(g_last);
    return p ? p->about : controls::Pad{};
}

controls::Pad about(SDL_JoystickID id) {
    const Open* p = find(id);
    return p ? p->about : controls::Pad{};
}

controls::Push stick_of(SDL_JoystickID id, bool right) {
    const Open* p = find(id);
    return p ? pushed(p->sdl, right) : controls::Push{};
}

controls::ButtonMap map_of(SDL_JoystickID id) {
    const Open* p = find(id);
    return p ? p->map : controls::usual_buttons({});
}

void tell_marks() {
    using button_art::Style;
    const Open* p = find(g_last);
    const int chosen = options::number("button_pictures", 0);
    Style style = chosen > 0 && chosen <= (int)Style::Keyboard + 1 ? (Style)(chosen - 1) : g_keys_used || !p ? Style::Keyboard : controls::style(p->about);
    const controls::ButtonMap map = p ? p->map : controls::buttons(controls::pad_like(style));
    const std::string marks = style == Style::Keyboard ? controls::key_marks(g_keys)
                              : style == Style::WiiU   ? controls::short_marks(controls::pad_like(style), controls::by_position(), false)
                                                       : controls::short_marks(chosen ? controls::pad_like(style) : p->about, map, controls::easy());
    button_pictures::set(style, marks);
}

std::string button(int slot, const char* none) {
    const button_pictures::Look look = button_pictures::look();
    if (g_keys_used || look.style == button_art::Style::Keyboard) return g_keys.code[slot] == controls::kNone ? none : controls::key_name(g_keys.code[slot]);
    return look.names[slot].empty() ? none : controls::word(look.names[slot]);
}

std::string settings_button() {
    const Open* p = g_keys_used ? nullptr : find(g_last);
    if (!p) return "Esc";
    const std::string plus = controls::mark(p->about, p->map.code[controls::kPlus]);
    return controls::easy() ? plus : ui::text("slow_hint_hold", {plus});
}

void maps_changed() {
    g_keys = controls::keys();
    for (Open& p : g_pads) {
        p.map = controls::buttons(p.about);
        p.sticks = controls::sticks(p.about);
    }
    tell_marks();
    if (g_input == game_menu::Input::Keys) note_input(g_input);
}

bool take_new(controls::Pad& pad) {
    const Open* p = find(std::exchange(g_new, 0));
    if (!p) return false;
    pad = p->about;
    return true;
}

SDL_JoystickID take_unknown() { return std::exchange(g_unknown, 0); }

void taught(SDL_JoystickID id) {
    remove(id);
    add(id);
}

void close() {
    input::set_pad(0, 0, 0, 0, 0);
    {
        std::lock_guard<std::mutex> lk(g_mutex);
        g_closed = true;
        motor(0, 0);
    }
    g_wake.notify_all();
    if (g_player.joinable()) g_player.join();
}

}  // namespace desktop::pad

namespace jni {

void rumble(const uint8_t* pattern, int bits) {
    using namespace desktop::pad;
    auto bit = [&](int i) { return i < bits && (pattern[i >> 3] >> (i & 7) & 1); };
    std::lock_guard<std::mutex> lk(g_mutex);
    if (bits <= 0 || !pattern) {
        g_patterns.clear();
        g_stop_pattern = true;
        motor(0, 0);
    } else if (g_rumble && g_patterns.size() <= kPatterns) {
        std::vector<bool> steps((bits + 1) / 2);
        for (size_t i = 0; i < steps.size(); i++) steps[i] = bit((int)i * 2) || bit((int)i * 2 + 1);
        g_patterns.push_back(std::move(steps));
    }
    g_wake.notify_all();
}

}  // namespace jni
