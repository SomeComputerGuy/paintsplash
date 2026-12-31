#include "teach.h"

#include <algorithm>
#include <cstdlib>

#include "options.h"

namespace desktop::teach {
namespace {

constexpr const char *kStored = "pad_teach@", *kAsked = "pad_asked@";
constexpr const char* kNames[kSteps] = {"a", "b", "x", "y", "leftshoulder", "rightshoulder", "lefttrigger", "righttrigger", "back", "start", "leftstick", "rightstick", "dpup", "dpdown", "dpleft", "dpright",
                                        "leftx", "lefty", "rightx", "righty"};
constexpr int kLeftTrigger = 6, kRightTrigger = 7, kPad = 12, kHalf = 16384, kEnd = 24000, kEnoughButtons = 6;

std::set<SDL_JoystickID> g_open, g_offered;

std::string text_of(char kind, int index) { return kind + std::to_string(index); }

void look_at(SDL_JoystickID id) {
    if (!SDL_IsGamepad(id) && !g_open.contains(id) && SDL_OpenJoystick(id)) g_open.insert(id);
}

void add_table(const std::string& guid, const std::string& name, const std::string& table) { SDL_AddGamepadMapping((guid + "," + name + "," + table).c_str()); }

}  // namespace

std::string key(SDL_JoystickID id) {
    char guid[33];
    SDL_GUIDToString(SDL_GetJoystickGUIDForID(id), guid, sizeof guid);
    return guid;
}

std::string name(SDL_JoystickID id) {
    const char* s = SDL_GetJoystickNameForID(id);
    return s && *s ? s : "?";
}

void recall() {
    for (const auto& [name, value] : options::all_of(kStored)) {
        const size_t comma = value.find(',');
        if (comma != value.npos) add_table(name.substr(std::string(kStored).size()), value.substr(0, comma), value.substr(comma + 1));
    }
}

void open() {
    int n = 0;
    if (SDL_JoystickID* ids = SDL_GetJoysticks(&n)) {
        for (int i = 0; i < n; i++) look_at(ids[i]);
        SDL_free(ids);
    }
}

bool event(const SDL_Event& e, bool in_game) {
    if (e.type == SDL_EVENT_JOYSTICK_ADDED) look_at(e.jdevice.which);
    else if (e.type == SDL_EVENT_JOYSTICK_REMOVED) {
        if (g_open.erase(e.jdevice.which)) SDL_CloseJoystick(SDL_GetJoystickFromID(e.jdevice.which));
    } else if (e.type == SDL_EVENT_JOYSTICK_BUTTON_DOWN && g_open.contains(e.jbutton.which) && !SDL_IsGamepad(e.jbutton.which)) {
        const SDL_JoystickID id = e.jbutton.which;
        const SDL_JoystickType type = SDL_GetJoystickTypeForID(id);
        return (type == SDL_JOYSTICK_TYPE_UNKNOWN || type == SDL_JOYSTICK_TYPE_GAMEPAD) && SDL_GetNumJoystickButtons(SDL_GetJoystickFromID(id)) >= kEnoughButtons && in_game && !options::number(kAsked + key(id), 0) &&
               g_offered.insert(id).second;
    }
    return false;
}

std::vector<SDL_JoystickID> open_to_lessons() {
    std::vector<SDL_JoystickID> all;
    int n = 0;
    if (SDL_JoystickID* ids = SDL_GetJoysticks(&n)) {
        std::copy_if(ids, ids + n, std::back_inserter(all), [](SDL_JoystickID id) { return SDL_GetJoystickFromID(id) && (!SDL_IsGamepad(id) || !options::word(kStored + key(id)).empty()); });
        SDL_free(ids);
    }
    return all;
}

SDL_JoystickID pressed() {
    for (const SDL_JoystickID id : open_to_lessons()) {
        SDL_Joystick* j = SDL_GetJoystickFromID(id);
        for (int i = 0; i < SDL_GetNumJoystickButtons(j); i++)
            if (SDL_GetJoystickButton(j, i)) return id;
    }
    return 0;
}

std::vector<Lesson::Pushed> Lesson::now(SDL_Joystick* j) const {
    std::vector<Pushed> all;
    for (int i = 0; i < SDL_GetNumJoystickButtons(j); i++)
        if (SDL_GetJoystickButton(j, i)) all.push_back({'b', i, 1});
    for (int i = 0; i < SDL_GetNumJoystickHats(j); i++)
        if (const int way = SDL_GetJoystickHat(j, i)) all.push_back({'h', i, way});
    for (int i = 0; i < SDL_GetNumJoystickAxes(j); i++) {
        Sint16 rest = 0;
        const int at = SDL_GetJoystickAxis(j, i);
        if (SDL_GetJoystickAxisInitialState(j, i, &rest) && std::abs(at - rest) > kHalf) all.push_back({'a', i, std::abs(rest) > kEnd ? 0 : at > rest ? 1 : -1});
    }
    return all;
}

// What was pressed and let go again: false if it is nothing for this step
bool Lesson::take() {
    const auto is_way = [](int hat) { return hat == SDL_HAT_UP || hat == SDL_HAT_DOWN || hat == SDL_HAT_LEFT || hat == SDL_HAT_RIGHT; };
    const auto named = [](const Pushed& p) { return p.kind == 'h' ? text_of('h', p.index) + "." + std::to_string(p.value) : (p.kind == 'a' && p.value ? p.value > 0 ? "+" : "-" : "") + text_of(p.kind, p.index); };
    const bool trigger = step_ == kLeftTrigger || step_ == kRightTrigger, stick = step_ >= kPlaces;
    const auto find = [&](char kind) { return std::find_if(press_.begin(), press_.end(), [&](const Pushed& p) { return p.kind == kind && (kind != 'h' || is_way(p.value)); }); };
    auto best = find(trigger || stick ? 'a' : 'b');
    if (best == press_.end() && !stick) best = find(trigger ? 'b' : 'h');
    if (best == press_.end() && step_ >= kPad && !stick) best = find('a');
    if (best == press_.end() || (stick && !best->value)) return stick && std::any_of(press_.begin(), press_.end(), [&](const Pushed& p) { return p.kind != 'a' && used_.contains(named(p)); });
    const std::string axis = text_of('a', best->index), input = named(*best);
    if (stick) {
        if (used_.contains(axis) || used_.contains("+" + axis) || used_.contains("-" + axis)) return false;
        const bool up = (step_ - kPlaces) % 2;
        found_[step_] = axis + ((best->value > 0) == up ? "~" : "");
        used_.insert(axis);
        return true;
    }
    if (used_.contains(input)) return true;
    // a trigger that rests at one end of its way
    Sint16 rest = 0;
    if (best->kind == 'a' && !best->value) SDL_GetJoystickAxisInitialState(SDL_GetJoystickFromID(id_), best->index, &rest);
    found_[step_] = input + (rest > 0 ? "~" : "");
    used_.insert(input);
    if (trigger)
        for (const Pushed& p : press_) used_.insert(named(p));
    return true;
}

bool Lesson::tick() {
    SDL_Joystick* j = SDL_GetJoystickFromID(id_);
    if (!j || step_ >= kSteps) return false;
    const std::vector<Pushed> held = now(j);
    if (!ready_) {
        ready_ = held.empty();
        return false;
    }
    for (const Pushed& p : held)
        if (std::find(press_.begin(), press_.end(), p) == press_.end()) press_.push_back(p);
    if (!held.empty() || press_.empty()) return false;
    const bool next = take();
    press_.clear();
    step_ += next;
    return next;
}

std::string Lesson::table() const {
    std::string s;
    if (found_[0].empty() || found_[1].empty()) return s;
    for (int i = 0; i < kSteps; i++)
        if (!found_[i].empty()) s += std::string(kNames[i]) + ":" + found_[i] + ",";
    return s;
}

void Lesson::keep() const {
    std::string called = name(id_);
    std::erase_if(called, [](unsigned char c) { return c < ' ' || c == ','; });
    const std::string guid = key(id_), made = table();
    options::set(kStored + guid, called + "," + made);
    options::set(kAsked + guid, 1);
    add_table(guid, called, made);
}

}  // namespace desktop::teach
