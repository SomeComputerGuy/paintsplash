#include <SDL3/SDL.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

#include "../android/jni_bridge.h"
#include "../game_menu.h"
#include "../input.h"
#include "../platform.h"
#include "../runtime.h"
#include "desktop.h"

namespace desktop::pad {
namespace {

constexpr float kDeadZone = 0.15f;
constexpr int kTriggerDown = 16384;
constexpr Uint64 kTap = 100;
constexpr size_t kPatterns = 5;
constexpr Uint16 kMotor = 0x8000;
constexpr Uint32 kHold = 5000, kTest = 400;
constexpr Uint64 kSettings = 600;

struct Button { SDL_GamepadButton pad; uint32_t bit; };
constexpr Button kButtons[] = {
    {SDL_GAMEPAD_BUTTON_EAST, input::kA}, {SDL_GAMEPAD_BUTTON_SOUTH, input::kB}, {SDL_GAMEPAD_BUTTON_NORTH, input::kX},
    {SDL_GAMEPAD_BUTTON_WEST, input::kY}, {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, input::kL}, {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, input::kR},
    {SDL_GAMEPAD_BUTTON_LEFT_STICK, input::kStickL}, {SDL_GAMEPAD_BUTTON_RIGHT_STICK, input::kStickR},
    {SDL_GAMEPAD_BUTTON_DPAD_UP, input::kUp}, {SDL_GAMEPAD_BUTTON_DPAD_DOWN, input::kDown}, {SDL_GAMEPAD_BUTTON_DPAD_LEFT, input::kLeft},
    {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, input::kRight},
};

struct Key { SDL_Scancode key; uint32_t bit; };
constexpr Key kKeys[] = {
    {SDL_SCANCODE_K, input::kA}, {SDL_SCANCODE_SPACE, input::kA}, {SDL_SCANCODE_J, input::kB}, {SDL_SCANCODE_L, input::kX},
    {SDL_SCANCODE_I, input::kY}, {SDL_SCANCODE_Q, input::kL}, {SDL_SCANCODE_E, input::kR}, {SDL_SCANCODE_LSHIFT, input::kZL},
    {SDL_SCANCODE_C, input::kZR}, {SDL_SCANCODE_RETURN, input::kPlus}, {SDL_SCANCODE_H, input::kHome}, {SDL_SCANCODE_1, input::kUp},
    {SDL_SCANCODE_2, input::kDown}, {SDL_SCANCODE_3, input::kLeft}, {SDL_SCANCODE_4, input::kRight}, {SDL_SCANCODE_X, input::kStickL},
    {SDL_SCANCODE_V, input::kStickR},
};

struct Stick { float x = 0, y = 0; };

std::vector<SDL_Gamepad*> g_pads;
std::mutex g_mutex;
std::condition_variable g_wake;
SDL_JoystickID g_last = 0;
std::deque<std::vector<bool>> g_patterns;
bool g_stop_pattern = false, g_closed = false;
std::thread g_player;
Uint64 g_tap_until = 0, g_start_since = 0;
uint32_t g_tap = 0, g_sent = 0, g_ignored = 0;
bool g_held = false, g_settings = false, g_rumble = true;

Stick scaled(float x, float y) {
    const float length = std::hypot(x, y);
    if (length <= kDeadZone) return {};
    const float s = std::min(1.0f, (length - kDeadZone) / (1 - kDeadZone)) / length;
    return {x * s, y * s};
}

Stick stick(SDL_Gamepad* p, SDL_GamepadAxis x, SDL_GamepadAxis y) {
    return scaled(SDL_GetGamepadAxis(p, x) / 32767.0f, -SDL_GetGamepadAxis(p, y) / 32767.0f);
}

void further(Stick& s, const Stick& other) {
    if (std::hypot(other.x, other.y) > std::hypot(s.x, s.y)) s = other;
}

void send() {
    if (g_held) return;
    uint32_t bits = SDL_GetTicks() < g_tap_until ? g_tap : 0;
    Stick left, right;
    for (SDL_Gamepad* p : g_pads) {
        for (const Button& b : kButtons)
            if (SDL_GetGamepadButton(p, b.pad)) bits |= b.bit;
        if (SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_LEFT_TRIGGER) > kTriggerDown) bits |= input::kZL;
        if (SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER) > kTriggerDown) bits |= input::kZR;
        further(left, stick(p, SDL_GAMEPAD_AXIS_LEFTX, SDL_GAMEPAD_AXIS_LEFTY));
        further(right, stick(p, SDL_GAMEPAD_AXIS_RIGHTX, SDL_GAMEPAD_AXIS_RIGHTY));
    }
    const bool* down = SDL_GetKeyboardState(nullptr);
    const bool alt = SDL_GetModState() & SDL_KMOD_ALT;
    for (const Key& k : kKeys)
        if (down[k.key] && !(alt && k.key == SDL_SCANCODE_RETURN)) bits |= k.bit;
    g_ignored &= bits;
    g_sent = bits & ~g_ignored;
    auto keys = [&](SDL_Scancode minus, SDL_Scancode plus) { return (float)down[plus] - (float)down[minus]; };
    further(left, scaled(keys(SDL_SCANCODE_A, SDL_SCANCODE_D), keys(SDL_SCANCODE_S, SDL_SCANCODE_W)));
    further(right, scaled(keys(SDL_SCANCODE_LEFT, SDL_SCANCODE_RIGHT), keys(SDL_SCANCODE_DOWN, SDL_SCANCODE_UP)));
    input::set_pad(g_sent, left.x, left.y, right.x, right.y);
}

void tap(uint32_t button) {
    g_tap = button;
    g_tap_until = SDL_GetTicks() + kTap;
}

void menu_button() {
    if (game_menu::toggle()) tap(input::kB);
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
            if (steps[i]) motor(kMotor, (Uint32)(run.count() / 1000));
            at += run;
            g_wake.wait_until(lk, at, [] { return g_stop_pattern || g_closed; });
            i = end;
        }
        if (!g_patterns.empty()) g_patterns.pop_front();
    }
}

void add(SDL_JoystickID id) {
    if (SDL_Gamepad* p = SDL_OpenGamepad(id)) {
        g_pads.push_back(p);
        std::lock_guard<std::mutex> lk(g_mutex);
        g_last = id;
        LOG("[input] controller: %s", SDL_GetGamepadName(p) ? SDL_GetGamepadName(p) : "?");
    }
}

void remove(SDL_JoystickID id) {
    std::lock_guard<std::mutex> lk(g_mutex);
    std::erase_if(g_pads, [id](SDL_Gamepad* p) {
        if (SDL_GetGamepadID(p) != id) return false;
        SDL_CloseGamepad(p);
        return true;
    });
}

}  // namespace

void init() {
    g_player = std::thread(play);
}

void event(const SDL_Event& e) {
    switch (e.type) {
    case SDL_EVENT_GAMEPAD_ADDED: add(e.gdevice.which); break;
    case SDL_EVENT_GAMEPAD_REMOVED: remove(e.gdevice.which); break;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        {
            std::lock_guard<std::mutex> lk(g_mutex);
            g_last = e.gbutton.which;
        }
        if (g_held) break;
        if (e.gbutton.button == SDL_GAMEPAD_BUTTON_BACK) menu_button();
        else if (e.gbutton.button == SDL_GAMEPAD_BUTTON_START) g_start_since = SDL_GetTicks();
        else if (e.gbutton.button == SDL_GAMEPAD_BUTTON_GUIDE) g_settings = true;
        break;
    case SDL_EVENT_KEY_DOWN:
        if (g_held) break;
        if (e.key.scancode == SDL_SCANCODE_ESCAPE && !e.key.repeat) g_settings = true;
        if (e.key.scancode == SDL_SCANCODE_TAB && !e.key.repeat && !(e.key.mod & SDL_KMOD_ALT)) menu_button();
        break;
    case SDL_EVENT_GAMEPAD_BUTTON_UP:
        if (e.gbutton.button == SDL_GAMEPAD_BUTTON_START && std::exchange(g_start_since, 0)) tap(input::kPlus);
        break;
    case SDL_EVENT_KEY_UP:
    case SDL_EVENT_GAMEPAD_AXIS_MOTION: break;
    default: return;
    }
    send();
}

void tick() {
    if (g_start_since && SDL_GetTicks() - g_start_since >= kSettings) {
        g_start_since = 0;
        g_settings = true;
    }
    if (g_tap_until && SDL_GetTicks() >= g_tap_until) {
        g_tap_until = 0;
        send();
    }
}

void hold(bool on) {
    g_held = on;
    g_start_since = g_tap_until = 0;
    if (on) return input::set_pad(0, 0, 0, 0, 0);
    g_ignored = ~0u;
    send();
}

bool settings_wanted() { return std::exchange(g_settings, false); }

void set_rumble(bool on) {
    std::lock_guard<std::mutex> lk(g_mutex);
    g_rumble = on;
    if (!on) motor(0, 0);
}

bool can_rumble() {
    std::lock_guard<std::mutex> lk(g_mutex);
    SDL_Gamepad* p = SDL_GetGamepadFromID(g_last);
    return p && SDL_GetBooleanProperty(SDL_GetGamepadProperties(p), SDL_PROP_GAMEPAD_CAP_RUMBLE_BOOLEAN, false);
}

void test_rumble() {
    std::lock_guard<std::mutex> lk(g_mutex);
    motor(kMotor, kTest);
}

std::string keys(const std::string& settings, const std::string& game_menu) {
    const auto name = [](SDL_Scancode s) { return std::string(SDL_GetKeyName(SDL_GetKeyFromScancode(s, SDL_KMOD_NONE, false))); };
    const auto four = [&](SDL_Scancode a, SDL_Scancode b, SDL_Scancode c, SDL_Scancode d) { return name(a) + " " + name(b) + " " + name(c) + " " + name(d); };
    static constexpr struct { const char* name; uint32_t bit; } kNames[] = {{"A", input::kA}, {"B", input::kB}, {"X", input::kX}, {"Y", input::kY}, {"L", input::kL},
        {"R", input::kR}, {"ZL", input::kZL}, {"ZR", input::kZR}, {"+", input::kPlus}};
    std::string out;
    for (const auto& n : kNames) {
        std::string line;
        for (const Key& k : kKeys)
            if (k.bit == n.bit) line += (line.empty() ? "" : ", ") + name(k.key);
        out += std::string(n.name) + ": " + line + (n.bit == input::kY || n.bit == input::kZR ? "\n" : "      ");
    }
    out += "\nL-Stick: " + four(SDL_SCANCODE_W, SDL_SCANCODE_A, SDL_SCANCODE_S, SDL_SCANCODE_D) + "      R-Stick: " +
           four(SDL_SCANCODE_UP, SDL_SCANCODE_LEFT, SDL_SCANCODE_DOWN, SDL_SCANCODE_RIGHT);
    return out + "\n" + settings + ": " + name(SDL_SCANCODE_ESCAPE) + "      " + game_menu + ": " + name(SDL_SCANCODE_TAB);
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

void rumble_hold(bool on) {
    using namespace desktop::pad;
    std::lock_guard<std::mutex> lk(g_mutex);
    motor(on && g_rumble ? kMotor : 0, on && g_rumble ? kHold : 0);
}

bool request_text_input(const std::u16string&, int) { return false; }
void open_manual(const std::string&) {}
void mic_listening(bool) {}

}  // namespace jni
