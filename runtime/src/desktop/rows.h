#pragma once
#include <algorithm>
#include <functional>
#include <iterator>
#include <string>
#include <vector>

#include "../ui/settings_view.h"
#include "../ui/texts.h"
#include "menu.h"
#include "options.h"

namespace desktop::menu {

using ui::Row;
using ui::text;

extern ui::SettingsView g_view;
SDL_Window* window();
void want(Wish wish);

inline std::vector<std::string> on_off() { return {text("opt_off"), text("opt_on")}; }

inline Row heading(const char* name) { return {.kind = Row::Heading, .label = text(name)}; }
inline Row title(const char* name) { return {.kind = Row::Title, .label = text(name)}; }

inline Row toggle(const char* label, const char* hint, const char* option, bool usual) {
    return {.kind = Row::Toggle, .label = text(label), .hint = text(hint), .values = on_off(), .at = options::number(option, usual) != 0,
            .act = [option](int on) { options::set(option, on); }};
}

template <size_t N>
Row choice(const char* label, const char* hint, const char* option, const int (&numbers)[N], std::vector<std::string> names, int usual) {
    const int now = options::number(option, usual);
    const auto* at = std::find(std::begin(numbers), std::end(numbers), now);
    return {.kind = Row::Choice, .label = text(label), .hint = text(hint), .values = std::move(names), .at = at == std::end(numbers) ? 0 : (int)(at - numbers),
            .act = [option, &numbers](int i) { options::set(option, numbers[i]); }};
}

inline Row page(const char* label, const std::string& hint, ui::Rows rows) {
    return {.kind = Row::Open, .label = text(label), .hint = hint, .act = [rows](int) { g_view.open(rows); }};
}

inline void ask(const char* head, const std::string& words, std::vector<ui::Button> buttons, std::function<void(int)> answer) {
    ui::SetupPage p;
    p.title = head ? text(head) : "";
    p.text = words;
    p.buttons = std::move(buttons);
    g_view.ask(std::move(p), std::move(answer));
}

inline void sure(const char* head, const std::string& words, const char* go, std::function<void()> then) {
    ask(head, words, {{text("opt_cancel"), ui::Button::Normal}, {text(go), ui::Button::Red}}, [then](int i) {
        if (i == 1) then();
    });
}

inline void tell_now(const std::string& words) { ask(nullptr, words, {{text("opt_back"), ui::Button::Main}}, nullptr); }

}  // namespace desktop::menu
