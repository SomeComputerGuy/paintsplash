#include "text_entry.h"

#include <algorithm>
#include <mutex>
#include <optional>
#include <string>
#include <utility>

#include "../android/jni_bridge.h"
#include "../input.h"
#include "rows.h"

namespace desktop::text_entry {
namespace {

#ifdef __APPLE__
constexpr SDL_Keymod kPaste = SDL_KMOD_GUI;
#else
constexpr SDL_Keymod kPaste = SDL_KMOD_CTRL;
#endif

using namespace menu;

struct Request {
    std::u16string initial;
    int limit = 0;
};

std::mutex g_mutex;
std::optional<Request> g_request;
SDL_Window* g_window = nullptr;
std::u32string g_text;
std::string g_composing;
size_t g_caret = 0;
int g_limit = 0;

std::u32string wide(const std::u16string& s) {
    std::u32string out;
    for (size_t i = 0; i < s.size(); i++) {
        const bool pair = s[i] >= 0xD800 && s[i] < 0xDC00 && i + 1 < s.size();
        out += pair ? (char32_t)(0x10000 + ((s[i] - 0xD800) << 10) + (s[i + 1] - 0xDC00)) : (char32_t)s[i];
        i += pair;
    }
    return out;
}

std::u16string narrow(const std::u32string& s) {
    std::u16string out;
    for (char32_t c : s) {
        if (c < 0x10000) out += (char16_t)c;
        else (out += (char16_t)(0xD800 + ((c - 0x10000) >> 10))) += (char16_t)(0xDC00 + ((c - 0x10000) & 0x3FF));
    }
    return out;
}

std::string utf8(const std::u32string& s) {
    std::string out;
    for (char32_t c : s) {
        char part[8] = {};
        *SDL_UCS4ToUTF8(c, part) = 0;
        out += part;
    }
    return out;
}

void answer(bool ok) {
    SDL_StopTextInput(g_window);
    g_window = nullptr;
    g_view.dismiss();
    input::prompt_finished(ok, ok ? narrow(g_text) : u"");
}

ui::Dialog page() {
    ui::Dialog p;
    p.title = text("text_title");
    if (g_limit > 0) p.text = text("text_message", {std::to_string(g_limit)});
    p.field = {utf8(g_text.substr(0, g_caret)), g_composing, utf8(g_text.substr(g_caret))};
    p.buttons = {{text("opt_cancel"), ui::Button::Cancel}, {text("opt_ok"), ui::Button::Close}};
    p.top = true;
    return p;
}

void insert(const std::string& typed) {
    for (char32_t c : ui::wide(typed)) {
        if (c < 0x20 || c == 0x7F) continue;
        if (g_limit > 0 && (int)narrow(g_text + c).size() > g_limit) break;
        g_text.insert(g_caret++, 1, c);
    }
}

bool key(const SDL_KeyboardEvent& e) {
    if (!g_composing.empty()) return true;
    switch (e.key) {
    case SDLK_RETURN:
    case SDLK_KP_ENTER:
        if (!e.repeat) answer(true);
        return true;
    case SDLK_ESCAPE:
        if (!e.repeat) answer(false);
        return true;
    case SDLK_BACKSPACE:
        if (g_caret) g_text.erase(--g_caret, 1);
        break;
    case SDLK_DELETE: g_text.erase(g_caret, g_caret < g_text.size()); break;
    case SDLK_LEFT: g_caret -= g_caret > 0; break;
    case SDLK_RIGHT: g_caret += g_caret < g_text.size(); break;
    case SDLK_HOME: g_caret = 0; break;
    case SDLK_END: g_caret = g_text.size(); break;
    case SDLK_V:
        if (e.mod & kPaste) {
            char* clip = SDL_GetClipboardText();
            insert(clip ? clip : "");
            SDL_free(clip);
        }
        break;
    default: return true;
    }
    g_view.say(page());
    return true;
}

}  // namespace

bool wanted() {
    std::lock_guard<std::mutex> lk(g_mutex);
    return g_request.has_value();
}

void open(SDL_Window* window) {
    {
        std::lock_guard<std::mutex> lk(g_mutex);
        g_text = wide(g_request->initial);
        g_limit = g_request->limit;
        g_request.reset();
    }
    g_caret = g_text.size();
    g_composing.clear();
    g_window = window;
    SDL_StartTextInput(window);
    g_view.ask(page(), [](int i) { answer(i == 1); });
}

bool is_open() { return g_window != nullptr; }

bool event(const SDL_Event& e) {
    if (!g_window) return false;
    if (e.type == SDL_EVENT_KEY_DOWN) return !(e.key.mod & SDL_KMOD_ALT) && key(e.key);
    if (e.type == SDL_EVENT_TEXT_INPUT) insert(e.text.text ? e.text.text : ""), g_composing.clear();
    else if (e.type == SDL_EVENT_TEXT_EDITING) g_composing = e.edit.text ? e.edit.text : "";
    else return false;
    g_view.say(page());
    return true;
}

void drawn() {
    if (!g_window) return;
    const ui::Rect at = g_view.field_at();
    const float density = SDL_GetWindowPixelDensity(g_window);
    const SDL_Rect area{(int)(at.x / density), (int)(at.y / density), (int)(at.w / density), (int)(at.h / density)};
    SDL_SetTextInputArea(g_window, &area, 0);
}

void close() {
    if (g_window) answer(false);
}

}  // namespace desktop::text_entry

namespace jni {

bool request_text_input(const std::u16string& initial, int limit) {
    using namespace desktop::text_entry;
    std::lock_guard<std::mutex> lk(g_mutex);
    g_request = Request{initial, limit};
    return true;
}

}  // namespace jni
