#include "controls_menu.h"

#include <cmath>
#include <memory>
#include <optional>
#include <set>
#include <utility>

#include "../ui/pad_picture.h"
#include "desktop.h"
#include "rows.h"
#include "teach.h"

namespace desktop::controls_menu {
namespace {

using namespace menu;
using Button = ui::Button;

constexpr Uint64 kHold = 800;
constexpr float kPicture = 184, kLesson = 160, kSticks = 230;

enum class Mode { None, Button, Key, Try, Wait, Lesson } g_mode = Mode::None;
int g_slot = 0, g_captured = controls::kNone, g_holding = controls::kNone;
Uint64 g_held_since = 0;
controls::Pad g_pad;
std::set<int> g_down;
std::function<void()> g_end;
SDL_JoystickID g_captured_on = 0;
std::optional<teach::Lesson> g_lesson;
bool g_let_go = false;  // the press that brought the offer

struct PadPage {  // the open page, if it is one about a controller
    size_t depth = 0;
    int tab = 0;
    bool sticks = false;
    controls::Pad pad;

    bool shown() const { return depth && depth == g_view.depth() && tab == g_view.tab(); }
} g_page;

const controls::Pad& page_for_last(bool sticks) {
    g_page = {g_view.depth(), g_view.tab(), sticks, pad::last()};
    return g_page.pad;
}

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

void change(const controls::ButtonMap& after, int code, int loser, const std::vector<std::string>& names, const std::function<std::string(int)>& name, bool settings_stay, std::function<void()> keep) {
    captured();
    const auto go = [keep = std::move(keep)] {
        keep();
        pad::maps_changed();
        g_view.refill();
    };
    if (loser == controls::kNone) return go();
    if (settings_stay && loser == controls::kPlus) return ask_titled(names[g_slot], text("button_settings_stay", {name(code), names[loser]}), {{text("opt_ok"), Button::Close}}, nullptr);
    std::string words = text("button_taken", {name(code), names[loser], names[g_slot]});
    if (const int back = after.lent[loser]; back != controls::kNone) words += "\n" + text("button_back", {names[loser], name(back), names[after.slot_of(back)]});
    ask_titled(names[g_slot], words, {{text("opt_cancel"), Button::Cancel}, {text("button_take"), Button::Normal}}, [go](int i) {
        if (i == 1) go();
    }, 0);
}

void choose_button(const controls::Pad& pad, int code) {
    controls::ButtonMap map = controls::buttons(pad);
    const controls::ButtonMap usual = controls::usual_buttons();
    const int loser = map.loses(g_slot, code, usual);
    map.assign(g_slot, code, usual);
    change(map, code, loser, controls::names(controls::easy()), [&](int c) { return controls::mark(pad, c); }, true, [pad, map] { controls::keep(pad, map); });
}

void choose_key(int code) {
    controls::KeyMap map = controls::keys();
    const controls::KeyMap usual = controls::usual_keys();
    int loser = map.loses(g_slot, code, usual);
    if (loser == controls::kNone && g_slot != 0 && code == controls::second_key(map, 0)) loser = 0;
    map.assign(g_slot, code, usual);
    change(map, code, loser, controls::names(), controls::key_name, false, [map] { controls::keep(map); });
}

void head(std::vector<Row>& rows, int slot) {
    if (slot == controls::kLeftUp) rows.push_back(heading("opt_sticks"));
    if (slot != controls::kSaveState) return;
    rows.push_back(heading("opt_group_shortcuts"));
    rows.push_back({.kind = Row::Note, .label = text("shortcuts_note")});
}

std::vector<Row> buttons_page() {
    const controls::Pad& pad = page_for_last(false);
    const controls::ButtonMap map = controls::buttons(pad);
    const std::string note = controls::easy() ? text("opt_buttons_note_easy") : text("opt_buttons_note", {controls::mark(pad, map.code[controls::kPlus])});
    std::vector<Row> rows = {title("opt_buttons"), {.kind = Row::Note, .label = (pad.name.empty() ? "" : text("cs_buttons_for", {pad.name}) + "\n\n") + note}};
    const std::vector<std::string> names = controls::names(controls::easy());
    for (int i = 0; i < controls::kSlots; i++) {
        head(rows, i);
        rows.push_back({.kind = Row::Open, .label = names[i], .values = {controls::mark(pad, map.code[i])}, .act = [i](int) {
                            const controls::Pad pad = pad::last();
                            const std::string name = controls::names(controls::easy())[i];
                            capture(Mode::Button, i, text("opt_buttons_press", {name, controls::place(pad, controls::buttons(pad).code[i])}));
                        }});
    }
    rows.push_back({.kind = Row::Open, .label = text("opt_buttons_reset"), .act = [](int) {
                        controls::keep(pad::last(), controls::usual_buttons());
                        pad::maps_changed();
                        g_view.refill();
                    }});
    return rows;
}

std::vector<Row> keys_page() {
    const controls::KeyMap map = controls::keys();
    std::vector<Row> rows = {title("opt_keys"), {.kind = Row::Note, .label = text("pc_keys_note", {second_window_key(), fullscreen_key()}) + "\n\n" + text("mouse_note")}};
    const std::vector<std::string> names = controls::names();
    for (int i = 0; i < controls::kSlots; i++) {
        head(rows, i);
        std::string key = controls::key_name(map.code[i]);
        if (const int second = controls::second_key(map, i); second != controls::kNone) key += ", " + controls::key_name(second);
        rows.push_back({.kind = Row::Open, .label = names[i], .values = {key}, .act = [i](int) {
                            capture(Mode::Key, i, text("opt_keys_press", {controls::names()[i], controls::key_name(controls::keys().code[i])}));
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
    static constexpr const char* kTags[controls::kSaveState] = {"A", "B", "X", "Y", "L", "R", "ZL", "ZR", "\u2212", "+", "L3", "R3", "\u2191", "\u2193", "\u2190", "\u2192",
                                                                "L\u2191", "L\u2193", "L\u2190", "L\u2192", "R\u2191", "R\u2193", "R\u2190", "R\u2192"};
    const bool sony = controls::is_sony(g_pad);
    const controls::ButtonMap map = controls::buttons(g_pad);
    ui::PadPicture p;
    p.shapes = sony;
    p.note = note;
    for (int i = 0; i < ui::PadPicture::kPlaces; i++) {
        const int slot = map.slot_of(kPlaces[i]);
        p.buttons[i] = {i < 12 ? controls::short_mark(g_pad, kPlaces[i]) : "", slot == controls::kNone ? "\u2014" : slot >= controls::kSaveState ? "..." : controls::easy() && slot == controls::kPlus ? text("menu_button_settings") : slot != controls::kGameMenu ? kTags[slot] : controls::easy() ? "+" : text("pc_menu_tag"),
                        g_down.contains(kPlaces[i])};
    }
    return p;
}

std::string use(int code) {
    const controls::ButtonMap map = controls::buttons(g_pad);
    const int slot = map.slot_of(code);
    std::string s = controls::mark(g_pad, code) + "  \u2192  " + (slot == controls::kNone ? text("cs_nothing") : controls::names(controls::easy())[slot]);
    if (!controls::easy() && slot < controls::kButtons && (code == SDL_GAMEPAD_BUTTON_BACK || slot == controls::kPlus || slot == controls::kGameMenu)) s += " (" + text("cs_select_hold") + ")";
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
    p.first = controls::set_by_letters(g_pad) ? 0 : 1;
    p.cancel = -1;
    g_view.ask(std::move(p), [](int i) {
        if (i < 0) return end();
        controls::keep(g_pad, controls::with_face(g_pad, i == 0));
        pad::maps_changed();
        try_it();
    });
}

static_assert(teach::kPlaces == ui::PadPicture::kPlaces);

ui::Dialog lesson_page() {
    static constexpr const char *kSticks[] = {"left_stick_way", "right_stick_way"}, *kWays[] = {"\u2192", "\u2191"};
    const int step = g_lesson->step(), stick = step - teach::kPlaces;
    ui::PadPicture picture;
    if (stick < 0) picture.buttons[step].lit = true;
    else picture.buttons[stick < 2 ? ui::PadPicture::L3 : ui::PadPicture::R3] = {"", kWays[stick % 2], true};
    ui::Dialog p;
    p.title = text("teach_step", {std::to_string(step + 1), std::to_string(teach::kSteps)});
    p.text = (stick < 0 ? controls::place({}, kPlaces[step]) : text(kSticks[stick / 2], {kWays[stick % 2]})) + "\n" + text("teach_step_text");
    p.art = [picture](ui::Canvas& c, ui::Rect to) { picture.draw(c, to); };
    p.art_height = kLesson;
    p.buttons = {{text("opt_cancel"), Button::Cancel}, {text("teach_skip"), Button::Normal}};
    p.first = 1;
    return p;
}

void show_lesson();

void next_step() {
    if (g_lesson->step() < teach::kSteps) return g_view.asking() ? g_view.say(lesson_page()) : show_lesson();
    g_view.dismiss();
    const teach::Lesson done = *std::exchange(g_lesson, std::nullopt);
    g_mode = Mode::None;
    if (done.table().empty()) return ask("teach_title", text("teach_too_few"), {{text("opt_ok"), Button::Close}}, [](int) { end(); });
    done.keep();
    pad::taught(done.id());
    g_pad = pad::about(done.id());
    try_it();
}

void show_lesson() {
    g_view.ask(lesson_page(), [](int i) {
        if (i != 1) return end();
        g_lesson->skip();
        next_step();
    });
}

void begin_lesson(SDL_JoystickID id) {
    g_mode = Mode::Lesson;
    g_lesson.emplace(id);
    show_lesson();
}

void wait_for_lesson() {
    g_mode = Mode::Wait;
    g_let_go = false;
}

void wait_for_press() {
    if (teach::open_to_lessons().empty()) return ask("teach_title", text("teach_none"), {{text("opt_ok"), Button::Close}}, nullptr);
    wait_for_lesson();
    ask("teach_title", text("teach_begin"), {{text("opt_cancel"), Button::Cancel}}, [](int) { end(); });
}

std::string percent(int n) { return text("opt_volume_percent", {std::to_string(n)}); }

void draw_sticks(ui::Canvas& c, ui::Rect to) {
    const controls::Sticks set = controls::sticks(g_page.pad);
    ui::StickPicture picture;
    for (int i = 0; i < 2; i++) {
        const controls::Zone& zone = i ? set.right : set.left;
        const controls::Push raw = pad::stick_of(g_page.pad.id, i), game = controls::scaled(raw.x, raw.y, zone);
        const auto far = [](const controls::Push& p) { return percent((int)std::lround(std::min(1.0f, std::hypot(p.x, p.y)) * 100)); };
        picture.sticks[i] = {raw.x, raw.y, (float)zone.dead / 100, (float)zone.full / 100, text(i ? "stick_right" : "stick_left"), text("stick_shows", {far(raw), far(game)})};
    }
    picture.draw(c, to);
}

Row stick_row(const char* label, bool right, bool full) {
    const auto number = [right, full](controls::Sticks& s) -> int& { return full ? (right ? s.right : s.left).full : (right ? s.right : s.left).dead; };
    const int least = full ? controls::kFullLeast : 0, most = full ? 100 : controls::kDeadMost;
    controls::Sticks now = controls::sticks(g_page.pad), usual;
    Row row{.kind = Row::Choice, .label = text(label), .hint = text(label + std::string("_hint")), .at = (number(now) - least) / controls::kStickStep,
            .act = [number, least](int i) {
                controls::Sticks s = controls::sticks(g_page.pad);
                number(s) = least + i * controls::kStickStep;
                controls::keep(g_page.pad, s);
                pad::maps_changed();
            }, .wrap = false, .usual = (number(usual) - least) / controls::kStickStep};
    for (int n = least; n <= most; n += controls::kStickStep) row.values.push_back(percent(n));
    return row;
}

std::vector<Row> sticks_page() {
    const controls::Pad& pad = page_for_last(true);
    return {title("opt_sticks"), {.kind = Row::Note, .label = (pad.name.empty() ? "" : text("cs_buttons_for", {pad.name}) + "\n\n") + text("sticks_note"), .art = draw_sticks, .art_height = kSticks},
            heading("stick_left"), stick_row("stick_dead", false, false), stick_row("stick_full", false, true),
            heading("stick_right"), stick_row("stick_dead", true, false), stick_row("stick_full", true, true)};
}

Row wii_controllers() {
    Row row = toggle("pc_wii", "pc_wii_hint", "wii_controllers", false);
    row.act = [was = row.at](int on) {
        options::set("wii_controllers", on);
        if (on != was) ask("pc_wii", text("record_thread_restart"), {{text("gpu_driver_later"), Button::Normal}, {text("res_restart_now"), Button::Main}}, [](int i) {
            if (i == 1) want(Wish::Restart);
        });
    };
    return row;
}

std::vector<Row> controller_page() {
    const controls::Pad& pad = page_for_last(false);
    const bool usual = controls::buttons(pad) == controls::usual_buttons();
    Row buttons = page("opt_buttons", text("opt_buttons_hint"), buttons_page);
    buttons.values = {text(usual ? "opt_buttons_default" : "opt_buttons_custom")};
    Row sticks = page("opt_sticks", text("opt_sticks_hint"), sticks_page);
    sticks.values = {text(controls::sticks(pad) == controls::Sticks{} ? "opt_buttons_default" : "opt_buttons_custom")};
    return {title("opt_page_controller"),
            {.kind = Row::Open, .label = text("cs_title"), .hint = text("cs_menu_hint"), .act = [](int) {
                 g_pad = pad::last();
                 if (g_pad.key.empty()) return ask("cs_title", text("cs_no_controller"), {{text("opt_ok"), Button::Close}}, nullptr);
                 controls::set_asked(g_pad);
                 layout();
             }},
            buttons, sticks, {.kind = Row::Open, .label = text("teach_title"), .hint = text("teach_hint"), .act = [](int) { wait_for_press(); }}, wii_controllers()};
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
    if (options::number("rumble", 1))
        rows.push_back({.kind = Row::Choice, .label = text("opt_rumble_strength"), .values = {text("rumble_weak"), text("rumble_normal"), text("rumble_strong")}, .at = std::clamp(options::number("rumble_strength", 1), 0, 2),
                        .act = [](int i) {
                            options::set("rumble_strength", i);
                            pad::test_rumble();
                        }, .usual = 1});
    if (options::number("rumble", 1) && pad::can_rumble())
        rows.push_back({.kind = Row::Open, .label = text("opt_rumble_test"), .act = [](int) { pad::test_rumble(); }});
    if (!controls::easy()) {
        const controls::Pad pad = pad::last();
        const controls::ButtonMap map = controls::buttons(pad);
        rows.push_back({.kind = Row::Note, .label = text("pc_controller_note", {controls::mark(pad, map.code[controls::kPlus]), controls::mark(pad, map.code[controls::kGameMenu])})});
    }
    rows.push_back(heading("opt_group_keys"));
    Row keys = page("opt_keys", text("opt_keys_hint"), keys_page);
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

void offer_lesson(SDL_JoystickID unknown, std::function<void()> then) {
    g_end = std::move(then);
    wait_for_lesson();
    ask("cs_offer_title", text("teach_offer", {teach::name(unknown)}), {{text("cs_offer_never"), Button::Normal}, {text("cs_offer_later"), Button::Normal}}, [key = teach::key(unknown)](int i) {
        controls::Pad pad;
        pad.key = key;
        if (i == 0) controls::set_asked(pad);
        end();
    }, 1);
}

bool event(const SDL_Event& e) {
    if (g_mode == Mode::None) return false;
    if (e.type >= SDL_EVENT_GAMEPAD_AXIS_MOTION && e.type <= SDL_EVENT_GAMEPAD_BUTTON_UP) {
        if (g_mode == Mode::Lesson) return e.gbutton.which == g_lesson->id();
        if (g_mode == Mode::Wait) return !options::word("pad_teach@" + teach::key(e.gbutton.which)).empty();
    }
    if (g_mode == Mode::Key) {
        const int code = e.type == SDL_EVENT_KEY_DOWN && !e.key.repeat ? (int)e.key.scancode : e.type == SDL_EVENT_MOUSE_BUTTON_DOWN ? controls::kMouse + e.button.button : e.type == SDL_EVENT_MOUSE_WHEEL ? pad::wheel_code(e.wheel) : controls::kNone;
        if (code == SDL_SCANCODE_ESCAPE) captured();
        else if (code != controls::kNone && controls::key_assignable(code)) {
            choose_key(code);
            return true;
        }
        if (e.type == SDL_EVENT_KEY_DOWN || e.type == SDL_EVENT_MOUSE_WHEEL) return true;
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
        else if (p.down && g_captured == controls::kNone) {
            g_captured = p.code;
            g_captured_on = p.pad;
        } else if (!p.down && p.code == g_captured && p.pad == g_captured_on) {
            choose_button(pad::about(p.pad), p.code);
        }
    }
    if (g_mode == Mode::Wait) {
        const SDL_JoystickID id = teach::pressed();
        if (id && g_let_go) begin_lesson(id);
        else g_let_go |= !id;
    } else if (g_mode == Mode::Lesson) {
        if (g_lesson->gone()) {
            g_view.dismiss();
            end();
        } else if (g_lesson->tick()) next_step();
    }
    if (g_mode == Mode::None && g_page.shown() && pad::last().id != g_page.pad.id) g_view.refill();
    if (g_mode == Mode::Try && g_holding != controls::kNone && SDL_GetTicks() - g_held_since >= kHold) {
        const bool done = std::exchange(g_holding, controls::kNone) == SDL_GAMEPAD_BUTTON_START;
        g_view.dismiss();
        done ? end() : layout();
    }
}

void reset() {
    g_mode = Mode::None;
    g_lesson.reset();
    g_end = nullptr;
    g_page = {};
}

bool sticks_shown() { return g_page.sticks && g_page.shown(); }

}  // namespace desktop::controls_menu
