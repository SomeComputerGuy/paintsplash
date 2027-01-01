#include "steam_overlay.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

#include "../runtime.h"

#if defined(__linux__) && !defined(__ANDROID__)
#include <dlfcn.h>
#define PAINTSPLASH_STEAM_OVERLAY_XCB 1
#endif

namespace desktop::steam_overlay {
namespace {

constexpr uint32_t kSteamAppId = 769;
std::atomic<bool> g_open{false};

bool named_gamescope() {
#if defined(__linux__) && !defined(__ANDROID__)
    auto contains = [](const char* v) {
        return v && std::string_view(v).find("gamescope") != std::string_view::npos;
    };
    if (contains(std::getenv("XDG_CURRENT_DESKTOP"))) return true;
    if (contains(std::getenv("WAYLAND_DISPLAY"))) return true;
    const char* gw = std::getenv("GAMESCOPE_WAYLAND_DISPLAY");
    return gw && *gw;
#else
    return false;
#endif
}

bool wanted() {
    if (!named_gamescope()) return false;
    const char* env = std::getenv("PAINTSPLASH_STEAM_OVERLAY");
    if (!env) return true;
    return std::strcmp(env, "0") != 0 && std::strcmp(env, "off") != 0 && std::strcmp(env, "false") != 0;
}

#ifdef PAINTSPLASH_STEAM_OVERLAY_XCB
struct Focus {
    bool gamescope = false;
    uint32_t app = 0;
    uint32_t app_gfx = 0;
};

constexpr bool steam_has_input(const Focus& f) {
    if (!f.gamescope || (f.app == 0 && f.app_gfx == 0)) return false;
    if (f.app == kSteamAppId) return true;
    return f.app_gfx != 0 && f.app != f.app_gfx;
}

std::vector<std::string> candidate_displays() {
    std::vector<std::string> out;
    auto add = [&](const char* d) {
        if (d && *d && std::find(out.begin(), out.end(), d) == out.end()) out.emplace_back(d);
    };
    add(std::getenv("PAINTSPLASH_GAMESCOPE_DISPLAY"));
    add(std::getenv("DISPLAY"));
    for (const char* d : {":0", ":1", ":2"}) add(d);
    return out;
}

struct xcb_connection_t;
struct xcb_setup_t;
struct xcb_screen_t { uint32_t root; };
struct xcb_screen_iterator_t { xcb_screen_t* data; int rem; int index; };
struct xcb_cookie_t { unsigned int sequence; };
struct xcb_intern_atom_reply_t { uint8_t response_type, pad0; uint16_t sequence; uint32_t length; uint32_t atom; };
struct xcb_get_property_reply_t {
    uint8_t response_type, format; uint16_t sequence; uint32_t length, type, bytes_after, value_len; uint8_t pad0[12];
};

struct Xcb {
    void* lib = nullptr;
    xcb_connection_t* (*connect)(const char*, int*) = nullptr;
    int (*has_error)(xcb_connection_t*) = nullptr;
    void (*disconnect)(xcb_connection_t*) = nullptr;
    const xcb_setup_t* (*get_setup)(xcb_connection_t*) = nullptr;
    xcb_screen_iterator_t (*roots)(const xcb_setup_t*) = nullptr;
    void (*screen_next)(xcb_screen_iterator_t*) = nullptr;
    xcb_cookie_t (*intern_atom)(xcb_connection_t*, uint8_t, uint16_t, const char*) = nullptr;
    xcb_intern_atom_reply_t* (*intern_atom_reply)(xcb_connection_t*, xcb_cookie_t, void**) = nullptr;
    xcb_cookie_t (*get_property)(xcb_connection_t*, uint8_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) = nullptr;
    xcb_get_property_reply_t* (*get_property_reply)(xcb_connection_t*, xcb_cookie_t, void**) = nullptr;
    void* (*property_value)(const xcb_get_property_reply_t*) = nullptr;

    bool load() {
        lib = dlopen("libxcb.so.1", RTLD_NOW | RTLD_LOCAL);
        if (!lib) return false;
        auto sym = [&](auto& fn, const char* name) {
            fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(dlsym(lib, name));
            return fn != nullptr;
        };
        return sym(connect, "xcb_connect") && sym(has_error, "xcb_connection_has_error") &&
               sym(disconnect, "xcb_disconnect") && sym(get_setup, "xcb_get_setup") &&
               sym(roots, "xcb_setup_roots_iterator") && sym(screen_next, "xcb_screen_next") &&
               sym(intern_atom, "xcb_intern_atom") && sym(intern_atom_reply, "xcb_intern_atom_reply") &&
               sym(get_property, "xcb_get_property") && sym(get_property_reply, "xcb_get_property_reply") &&
               sym(property_value, "xcb_get_property_value");
    }
};

struct Root {
    const Xcb& x;
    xcb_connection_t* c = nullptr;
    uint32_t root = 0;
    std::vector<std::pair<std::string, uint32_t>> atoms;

    explicit Root(const Xcb& xcb) : x(xcb) {}
    ~Root() { if (c) x.disconnect(c); }

    bool connect(const char* display) {
        int screen = 0;
        c = x.connect(display, &screen);
        if (!c || x.has_error(c)) return false;
        xcb_screen_iterator_t it = x.roots(x.get_setup(c));
        for (int i = 0; i < screen && it.rem; i++) x.screen_next(&it);
        if (!it.rem || !it.data) return false;
        root = it.data->root;
        return true;
    }

    bool ok() const { return c && !x.has_error(c); }

    uint32_t atom(const char* name) {
        for (auto& [n, a] : atoms)
            if (n == name && a) return a;
        auto* r = x.intern_atom_reply(c, x.intern_atom(c, 1, (uint16_t)std::strlen(name), name), nullptr);
        const uint32_t a = r ? r->atom : 0;
        std::free(r);
        if (a) atoms.emplace_back(name, a);
        return a;
    }

    std::optional<std::vector<uint32_t>> property(const char* name) {
        if (!ok()) return std::nullopt;
        const uint32_t a = atom(name);
        if (!a) return std::nullopt;
        auto* r = x.get_property_reply(c, x.get_property(c, 0, root, a, 0, 0, 64), nullptr);
        if (!r) return std::nullopt;
        std::optional<std::vector<uint32_t>> v;
        if (r->type != 0) {
            v.emplace();
            if (r->format == 32) {
                const auto* p = static_cast<const uint32_t*>(x.property_value(r));
                v->assign(p, p + r->value_len);
            }
        }
        std::free(r);
        return v;
    }
};

void watch() {
    static Xcb x;
    if (!x.load()) {
        LOG("[input] Steam overlay: libxcb.so.1 not available");
        return;
    }
    bool told_missing = false;
    for (;;) {
        Root r(x);
        std::string found;
        for (const std::string& d : candidate_displays()) {
            Root probe(x);
            if (!probe.connect(d.c_str()) || !probe.property("GAMESCOPE_FOCUSABLE_APPS")) continue;
            std::swap(r.c, probe.c);
            r.root = probe.root;
            found = d;
            break;
        }
        if (found.empty()) {
            if (!told_missing)
                LOG("[input] Steam overlay: no gamescope root window found; retrying every 5 s");
            told_missing = true;
            std::this_thread::sleep_for(std::chrono::seconds(5));
            continue;
        }
        LOG("[input] Steam overlay: watching gamescope focus on display %s", found.c_str());
        told_missing = false;
        Focus last{};
        bool first = true;
        while (r.ok()) {
            Focus f;
            f.gamescope = r.property("GAMESCOPE_FOCUSABLE_APPS").has_value();
            if (f.gamescope) {
                auto first_u32 = [&](const char* name) -> uint32_t {
                    const auto v = r.property(name);
                    return v && !v->empty() ? (*v)[0] : 0;
                };
                f.app = first_u32("GAMESCOPE_FOCUSED_APP");
                f.app_gfx = first_u32("GAMESCOPE_FOCUSED_APP_GFX");
            }
            if (!r.ok()) break;
            if (first || f.app != last.app || f.app_gfx != last.app_gfx)
                LOG("[input] Steam overlay: focus app %u, shown app %u", (unsigned)f.app, (unsigned)f.app_gfx);
            first = false;
            last = f;
            g_open.store(steam_has_input(f), std::memory_order_relaxed);
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        g_open.store(false, std::memory_order_relaxed);
        std::this_thread::sleep_for(std::chrono::seconds(1));
    }
}
#endif

}  // namespace

bool open() { return g_open.load(std::memory_order_relaxed); }

bool game_mode() {
    static const bool found = [] {
        if (named_gamescope() || std::getenv("SteamGamepadUI")) return true;
#ifdef PAINTSPLASH_STEAM_OVERLAY_XCB
        // the variables can be lost on the way here, but this is on the display itself
        static Xcb x;
        Root root(x);
        return std::getenv("DISPLAY") && x.load() && root.connect(std::getenv("DISPLAY")) && root.property("GAMESCOPE_XWAYLAND_SERVER_ID").has_value();
#else
        return false;
#endif
    }();
    return found;
}

void start() {
    static std::once_flag once;
    std::call_once(once, [] {
        if (!wanted()) return;
#ifdef PAINTSPLASH_STEAM_OVERLAY_XCB
        std::thread(watch).detach();
#endif
    });
}

}  // namespace desktop::steam_overlay
