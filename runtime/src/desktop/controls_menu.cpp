#include "controls_menu.h"

#include <memory>
#include <set>
#include <utility>

#include "../ui/pad_picture.h"
#include "desktop.h"
#include "rows.h"

namespace desktop::controls_menu {
namespace {

using namespace menu;
using Button = ui::Button;

constexpr Uint64 kHold = 800;
constexpr float kPicture = 184;

enum class Mode { None, Button, Key, Try } g_mode = Mode::None;
int g_slot = 0, g_captured = controls::kNone, g_holding = controls::kNone;
Uint64 g_held_since = 0;
controls::Pad g_pad;
std::set<int> g_down;
std::function<void()> g_end;

void end() {
    g_mode = Mode::None;
    if (const auto then = std::exchange(g_end, nullptr)) then();
    else g_view.refill();
}

void forget_presses() {
    for (pad::Press p; pad::next(p);) {}
}

void capture(Mode mode, int slot, const std::string& words) {
    ui::Dialog p;
    p.title = controls::names(mode == Mode::Button && controls::easy())[slot];
    p.text = words;
    p.buttons = {{text("opt_cancel"), Button::Cancel}};
    g_mode = mode;
    g_slot = slot;
    g_captured = controls::kNone;
    forget_presses();
    g_view.ask(std::move(p), [](int) { g_mode = Mode::None; });
}

void captured() {
    g_mode = Mode::None;
    g_view.dismiss();
    g_view.refill();
}

std::vector<Row> buttons_page() {
    const controls::Pad pad = pad::last();
    const controls::ButtonMap map = controls::buttons(pad);
    const std::string held = pad.key.empty() ? "Select" : controls::word(controls::short_mark(pad, SDL_GAMEPAD_BUTTON_BACK)), note = controls::easy() || held.empty() ? text("opt_buttons_note_easy") : text("opt_buttons_note", {held});
    std::vector<Row> rows = {title("opt_buttons"), {.kind = Row::Note, .label = (pad.name.empty() ? "" : text("cs_buttons_for", {pad.name}) + "\n\n") + note}};
    const std::vector<std::string> names = controls::names(controls::easy());
    for (int i = 0; i < controls::kButtons; i++)
        rows.push_back({.kind = Row::Open, .label = names[i], .values = {controls::mark(pad, map.code[i])}, .act = [i](int) {
                            const controls::Pad pad = pad::last();
                            const std::string name = controls::names(controls::easy())[i];
                            capture(Mode::Button, i, text("opt_buttons_press", {name, controls::place(pad, controls::buttons(pad).code[i])}));
                        }});
    rows.push_back({.kind = Row::Open, .label = text("opt_buttons_reset"), .act = [](int) {
                        controls::keep(pad::last(), controls::usual_buttons());
                        pad::maps_changed();
                        g_view.refill();
                    }});
    return rows;
}

std::vector<Row> keys_page() {
    const controls::KeyMap map = controls::keys();
    std::vector<Row> rows = {title("pc_keyboard"), {.kind = Row::Note, .label = text("pc_keys_note", {second_window_key(), fullscreen_key()})}};
    const std::vector<std::string> names = controls::names();
    for (int i = 0; i < controls::kKeys; i++) {
        std::string key = controls::key_name(map.code[i]);
        if (const int second = controls::second_key(map, i); second != controls::kNone) key += ", " + controls::key_name(second);
        rows.push_back({.kind = Row::Open, .label = names[i], .values = {key}, .act = [i](int) {
                            capture(Mode::Key, i, text("pc_keys_press", {controls::names()[i], controls::key_name(controls::keys().code[i])}));
                        }});
    }
    rows.push_back({.kind = Row::Open, .label = text("opt_buttons_reset"), .act = [](int) {
                        controls::keep(controls::usual_keys());
                        pad::maps_changed();
                        g_view.refill();
                    }});
    return rows;
}

constexpr int kPlaces[ui::PadPicture::kPlaces] = {
    SDL_GAMEPAD_BUTTON_SOUTH, SDL_GAMEPAD_BUTTON_EAST, SDL_GAMEPAD_BUTTON_WEST, SDL_GAMEPAD_BUTTON_NORTH, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER,
    controls::kLeftTrigger, controls::kRightTrigger, SDL_GAMEPAD_BUTTON_BACK, SDL_GAMEPAD_BUTTON_START, SDL_GAMEPAD_BUTTON_LEFT_STICK, SDL_GAMEPAD_BUTTON_RIGHT_STICK,
    SDL_GAMEPAD_BUTTON_DPAD_UP, SDL_GAMEPAD_BUTTON_DPAD_DOWN, SDL_GAMEPAD_BUTTON_DPAD_LEFT, SDL_GAMEPAD_BUTTON_DPAD_RIGHT};

ui::PadPicture picture(const std::string& note) {
    static constexpr const char* kTags[controls::kButtons] = {"A", "B", "X", "Y", "L", "R", "ZL", "ZR", "\u2212", "+", "L3", "R3", "\u2191", "\u2193", "\u2190", "\u2192"};
    const bool sony = controls::is_sony(g_pad);
    const controls::ButtonMap map = controls::buttons(g_pad);
    ui::PadPicture p;
    p.shapes = sony;
    p.note = note;
    for (int i = 0; i < ui::PadPicture::kPlaces; i++) {
        const int slot = map.slot_of(kPlaces[i]);
        p.buttons[i] = {i < 12 ? controls::short_mark(g_pad, kPlaces[i]) : "", slot == controls::kNone ? "\u2014" : controls::easy() && slot == controls::kPlus ? text("menu_button_settings") : slot != controls::kGameMenu ? kTags[slot] : controls::easy() ? "+" : text("pc_menu_tag"),
                        g_down.contains(kPlaces[i])};
    }
    return p;
}

std::string use(int code) {
    const controls::ButtonMap map = controls::buttons(g_pad);
    const int slot = map.slot_of(code);
    std::string s = controls::mark(g_pad, code) + "  \u2192  " + (slot == controls::kNone ? text("cs_nothing") : controls::names(controls::easy())[slot]);
    if (!controls::easy() && (code == SDL_GAMEPAD_BUTTON_BACK || slot == controls::kPlus || slot == controls::kGameMenu)) s += " (" + text("cs_select_hold") + ")";
    return s;
}

ui::Dialog try_page() {
    const std::string done = controls::mark(g_pad, SDL_GAMEPAD_BUTTON_START), again = controls::word(controls::short_mark(g_pad, SDL_GAMEPAD_BUTTON_BACK));
    const bool change = controls::letters_differ(g_pad), says = change && !again.empty();
    ui::Dialog p;
    p.title = text("cs_try_title");
    p.text = controls::easy() ? says ? text("cs_try_text_easy", {done, again}) : text("cs_try_only_easy", {done}) : says ? text("cs_try_text", {done, again}) : text("cs_try_only", {done});
    p.art = [now = picture(g_captured == controls::kNone ? "" : use(g_captured))](ui::Canvas& c, ui::Rect to) { now.draw(c, to); };
    p.art_height = kPicture;
    p.to_end = g_captured != controls::kNone;
    if (change) p.buttons = {{text("cs_change"), Button::Normal}};
    p.buttons.push_back({text("cs_done"), Button::Main});
    p.first = p.cancel = (int)p.buttons.size() - 1;
    return p;
}

void layout();

void try_it() {
    g_mode = Mode::Try;
    g_captured = g_holding = controls::kNone;
    g_down.clear();
    forget_presses();
    ui::Dialog p = try_page();
    const int done = p.first;
    g_view.ask(std::move(p), [done](int i) { i == done ? end() : layout(); });
}

void layout() {
    g_mode = Mode::None;
    if (!controls::letters_differ(g_pad)) return try_it();
    ui::Dialog p;
    p.title = text("cs_title");
    p.text = g_pad.name + "\n\n" + text("cs_face_text");
    p.buttons = {{text("cs_face_letters"), Button::Normal}, {text("cs_face_position"), Button::Normal}};
    p.first = controls::buttons(g_pad) == controls::by_letters(g_pad) ? 0 : 1;
    p.cancel = -1;
    g_view.ask(std::move(p), [](int i) {
        if (i < 0) return end();
        controls::keep(g_pad, i == 0 ? controls::by_letters(g_pad) : controls::usual_buttons());
        pad::maps_changed();
        try_it();
    });
}

std::vector<Row> controller_page() {
    const controls::Pad pad = pad::last();
    const bool usual = controls::buttons(pad) == controls::usual_buttons();
    Row buttons = page("opt_buttons", text("opt_buttons_hint"), buttons_page);
    buttons.values = {text(usual ? "opt_buttons_default" : "opt_buttons_custom")};
    return {title("opt_page_controller"),
            {.kind = Row::Open, .label = text("cs_title"), .hint = text("cs_menu_hint"), .act = [](int) {
                 g_pad = pad::last();
                 if (g_pad.key.empty()) return ask("cs_title", text("cs_no_controller"), {{text("opt_ok"), Button::Close}}, nullptr);
                 controls::set_asked(g_pad);
                 layout();
             }},
            buttons};
}

Row easy_buttons() {
    const controls::Pad pad = pad::last();
    const controls::ButtonMap map = controls::buttons(pad);
    Row row = toggle("opt_easy_buttons", "opt_easy_buttons_hint", "easy_buttons", true);
    const auto name = [&](int slot) {
        const int code = map.code[slot];
        if (code >= SDL_GAMEPAD_BUTTON_DPAD_UP && code <= SDL_GAMEPAD_BUTTON_DPAD_RIGHT) return ui::text_list("wiiu_buttons").at(12 + code - SDL_GAMEPAD_BUTTON_DPAD_UP);
        const std::string mark = controls::word(controls::short_mark(pad, code));
        return mark.empty() ? std::string("\u2014") : mark;
    };
    row.hint = text("opt_easy_buttons_hint", {name(controls::kPlus), name(controls::kGameMenu), name(13), name(12)});
    row.act = [](int on) {
        options::set("easy_buttons", on);
        g_view.refill();
    };
    return row;
}

Row button_pictures() {
    static constexpr int kStyles[] = {0, 1, 2, 3, 4, 5};
    std::vector<std::string> names = ui::text_list("button_pictures");
    names.push_back(text("pc_keyboard"));
    return choice("opt_button_pictures", "opt_button_pictures_hint", "button_pictures", kStyles, std::move(names), 0);
}

void try_press(const pad::Press& p) {
    if (p.pad != g_pad.id) return;
    if (p.down) {
        g_down.insert(p.code);
        g_captured = p.code;
    } else g_down.erase(p.code);
    const bool change = controls::letters_differ(g_pad);
    if (p.code == SDL_GAMEPAD_BUTTON_START || (change && p.code == SDL_GAMEPAD_BUTTON_BACK)) {
        g_holding = p.down ? p.code : controls::kNone;
        g_held_since = controls::easy() ? 0 : SDL_GetTicks();
    }
    g_view.say(try_page());
}

}  // namespace

std::vector<Row> rows() {
    std::vector<Row> rows = {heading("opt_group_controller"), page("opt_page_controller", text("opt_page_controller_hint"), controller_page), easy_buttons(), button_pictures(), toggle("opt_rumble", "pc_rumble_hint", "rumble", true)};
    if (options::number("rumble", 1) && pad::can_rumble())
        rows.push_back({.kind = Row::Open, .label = text("opt_rumble_test"), .act = [](int) { pad::test_rumble(); }});
    if (!controls::easy()) {
        const controls::Pad pad = pad::last();
        const controls::ButtonMap map = controls::buttons(pad);
        rows.push_back({.kind = Row::Note, .label = text("pc_controller_note", {controls::mark(pad, map.code[controls::kPlus]), controls::mark(pad, map.code[controls::kGameMenu])})});
    }
    rows.push_back(heading("pc_keyboard"));
    Row keys = page("pc_keys", text("pc_keys_hint"), keys_page);
    keys.values = {text(controls::keys() == controls::usual_keys() ? "opt_buttons_default" : "opt_buttons_custom")};
    rows.push_back(keys);
    return rows;
}

void offer(const controls::Pad& pad, std::function<void()> then) {
    g_pad = pad;
    g_end = std::move(then);
    ui::Dialog p;
    p.title = text("cs_offer_title");
    p.text = text("cs_offer_text", {pad.name});
    p.buttons = {{text("cs_offer_never"), Button::Normal}, {text("cs_offer_later"), Button::Normal}, {text("cs_offer_yes"), Button::Main}};
    p.first = 2;
    p.cancel = 1;
    g_view.ask(std::move(p), [](int i) {
        if (i != 1) controls::set_asked(g_pad);
        i == 2 ? layout() : end();
    });
}

bool event(const SDL_Event& e) {
    if (g_mode == Mode::None) return false;
    if (e.type == SDL_EVENT_KEY_DOWN && g_mode == Mode::Key) {
        if (e.key.repeat) return true;
        if (e.key.scancode == SDL_SCANCODE_ESCAPE) captured();
        else if (controls::key_assignable(e.key.scancode)) {
            controls::KeyMap map = controls::keys();
            map.assign(g_slot, e.key.scancode, controls::usual_keys());
            controls::keep(map);
            pad::maps_changed();
            captured();
        }
        return true;
    }
    return e.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN || e.type == SDL_EVENT_GAMEPAD_BUTTON_UP || e.type == SDL_EVENT_GAMEPAD_AXIS_MOTION ? g_mode != Mode::Key : false;
}

void tick() {
    for (pad::Press p; pad::next(p);) {
        if (g_mode != Mode::Button && g_mode != Mode::Try) continue;
        if (p.code == SDL_GAMEPAD_BUTTON_GUIDE) {
            if (p.down) continue;
            if (g_mode == Mode::Button) captured();
            else {
                g_view.dismiss();
                end();
            }
        } else if (g_mode == Mode::Try) try_press(p);
        else if (p.down && g_captured == controls::kNone) g_captured = p.code;
        else if (!p.down && p.code == g_captured) {
            const controls::Pad pad = pad::last();
            controls::ButtonMap map = controls::buttons(pad);
            map.assign(g_slot, p.code, controls::usual_buttons());
            controls::keep(pad, map);
            pad::maps_changed();
            captured();
        }
    }
    if (g_mode == Mode::Try && g_holding != controls::kNone && SDL_GetTicks() - g_held_since >= kHold) {
        const bool done = std::exchange(g_holding, controls::kNone) == SDL_GAMEPAD_BUTTON_START;
        g_view.dismiss();
        done ? end() : layout();
    }
}

void reset() {
    g_mode = Mode::None;
    g_end = nullptr;
}

}  // namespace desktop::controls_menu
