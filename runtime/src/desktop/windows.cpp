#include <SDL3/SDL.h>
#ifdef __APPLE__
#include <SDL3/SDL_metal.h>
#include <dlfcn.h>
#include <objc/message.h>
#else
#include <SDL3/SDL_vulkan.h>
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <future>
#include <optional>
#include <sstream>
#include <utility>
#include <vector>

#include "../cut_top.h"
#include "../game_state.h"
#include "../gx2/gx2.h"
#include "../input.h"
#include "../one_picture.h"
#include "../runtime.h"
#include "../vk/native_window.h"
#include "../vk/vk_window.h"
#include "desktop.h"
#include "display_mode.h"
#include "level_page.h"
#include "lossless.h"
#include "options.h"
#include "pointer.h"
#include "wayland_startup.h"
#include "windows_hdr.h"

struct ANativeWindow {
    SDL_Window* sdl = nullptr;
#ifdef __APPLE__
    SDL_MetalView view = nullptr;
#endif
    std::atomic<bool> covered{false};
    std::atomic<int> width{0}, height{0};
};
int32_t ANativeWindow_getWidth(ANativeWindow* w) { return w->width; }
int32_t ANativeWindow_getHeight(ANativeWindow* w) { return w->height; }

namespace gfx::native_window {

static std::atomic<float> g_display_rate{60};
double display_rate() { return g_display_rate; }

#ifdef __APPLE__
const char* vulkan_library() {
    static const std::string file = [] {
        const char* base = SDL_GetBasePath();
        return std::string(base ? base : "") + "../Frameworks/libMoltenVK.dylib";
    }();
    return file.c_str();
}

std::vector<const char*> instance_extensions() { return {VK_KHR_SURFACE_EXTENSION_NAME, VK_EXT_METAL_SURFACE_EXTENSION_NAME}; }

VkResult create_surface(VkInstance instance, ANativeWindow* window, VkSurfaceKHR* surface) {
    VkMetalSurfaceCreateInfoEXT info{VK_STRUCTURE_TYPE_METAL_SURFACE_CREATE_INFO_EXT};
    info.pLayer = SDL_Metal_GetLayer(window->view);
    return vkCreateMetalSurfaceEXT(instance, &info, nullptr, surface);
}

bool mailbox_never_tears() { return false; }
bool hidden_takes_fifo() { return false; }
int64_t slept() { return (int64_t)(clock_gettime_nsec_np(CLOCK_MONOTONIC_RAW) - clock_gettime_nsec_np(CLOCK_UPTIME_RAW)); }
#else
const char* vulkan_library() {
#ifdef _WIN32
    return "vulkan-1.dll";
#else
    return "libvulkan.so.1";
#endif
}

std::vector<const char*> instance_extensions() {
    Uint32 n = 0;
    const char* const* names = SDL_Vulkan_GetInstanceExtensions(&n);
    if (!names) fatal("no Vulkan window: %s", SDL_GetError());
    return {names, names + n};
}

bool mailbox_never_tears() { return !strcmp(SDL_GetCurrentVideoDriver(), "wayland"); }
bool hidden_takes_fifo() { return desktop::wayland_startup::has_fifo(); }
int64_t slept() { return 0; }

VkResult create_surface(VkInstance instance, ANativeWindow* window, VkSurfaceKHR* surface) {
    if (SDL_Vulkan_CreateSurface(window->sdl, instance, nullptr, surface)) return VK_SUCCESS;
    LOG("[window] no Vulkan surface: %s", SDL_GetError());
    return VK_ERROR_INITIALIZATION_FAILED;
}
#endif

bool covered(ANativeWindow* window) { return window->covered; }

VkExtent2D extent(ANativeWindow* window, const VkSurfaceCapabilitiesKHR& caps) {
    if (caps.currentExtent.width != UINT32_MAX) return caps.currentExtent;
    return {std::clamp((uint32_t)window->width.load(), caps.minImageExtent.width, caps.maxImageExtent.width),
            std::clamp((uint32_t)window->height.load(), caps.minImageExtent.height, caps.maxImageExtent.height)};
}

}  // namespace gfx::native_window

namespace desktop::windows {
namespace {

constexpr Uint64 kSizeSettles = 250, kChoiceSettles = 1000, kPointerRests = 3000;
constexpr int kPadWidth = 854, kPadHeight = 480;
constexpr const char* kHandedOver = "PAINTSPLASH_WINDOWS";
constexpr SDL_WindowFlags kNotNormal = SDL_WINDOW_FULLSCREEN | SDL_WINDOW_MAXIMIZED | SDL_WINDOW_MINIMIZED | SDL_WINDOW_HIDDEN;

ANativeWindow g_game, g_pad;
Options g_options;
bool g_shown = false, g_pad_picture = false, g_lent = false, g_kept_shown = false;
std::atomic<uint32_t> g_state{0};
Uint32 g_state_event = 0;
Uint64 g_resized = 0, g_pointer_moved = 0, g_match_at = 0;
SDL_Window* g_touching = nullptr;

#ifdef __APPLE__
constexpr SDL_WindowFlags kGraphics = SDL_WINDOW_METAL;
#else
constexpr SDL_WindowFlags kGraphics = SDL_WINDOW_VULKAN;
#endif

SDL_WindowFlags flags() {
    const bool hidden = strcmp(SDL_GetCurrentVideoDriver(), "wayland") != 0;
    return kGraphics | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY | (hidden ? SDL_WINDOW_HIDDEN : 0);
}

#ifdef __APPLE__
// SDL 3.4.22 keeps the values of the display the window was made on
id screen_of(const ANativeWindow& w) {
    void* const window = SDL_GetPointerProperty(SDL_GetWindowProperties(w.sdl), SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, nullptr);
    return ((id(*)(id, SEL))objc_msgSend)((id)window, sel_registerName("screen"));
}
float screen_value(id screen, const char* name) { return (float)((double (*)(id, SEL))objc_msgSend)(screen, sel_registerName(name)); }
#endif

void tell_hdr(const ANativeWindow& w) {
    bool on = false;
    float white = 0, peak = 0;
#ifdef __APPLE__
    const id screen = screen_of(w);
    if (!screen) return;  // not shown now
    // the first value is what the display is able to, the second what it shows now: it rises from 1 once an HDR picture is there
    on = screen_value(screen, "maximumPotentialExtendedDynamicRangeColorComponentValue") > 1;
    white = 200;
    peak = white * screen_value(screen, "maximumExtendedDynamicRangeColorComponentValue");
#else
    const SDL_PropertiesID window = SDL_GetWindowProperties(w.sdl);
    on = SDL_GetBooleanProperty(window, SDL_PROP_WINDOW_HDR_ENABLED_BOOLEAN, false);
#ifdef _WIN32
    white = 80 * SDL_GetFloatProperty(window, SDL_PROP_WINDOW_SDR_WHITE_LEVEL_FLOAT, 1);
    windows_hdr::read(SDL_GetPointerProperty(window, SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr), &w == &g_pad, on, white, peak);
#else
    // X11: the driver's formats decide alone. In the Steam Deck's Game Mode gamescope's layer leaves HDR out of them when the display has none or SteamOS has it off.
    // Wayland: 203 cd/m2 is the white of an HDR picture, the desktop shows it as bright as the white of other windows
    if (!strcmp(SDL_GetCurrentVideoDriver(), "x11")) {
        on = true;
    } else {
        white = 203;
        peak = white * SDL_GetFloatProperty(window, SDL_PROP_WINDOW_HDR_HEADROOM_FLOAT, 0);
    }
#endif
#endif
    gfx::set_hdr_display(on, on ? white : 0, on ? peak : 0, &w == &g_pad);
}

void tell_hdr() {
    for (const ANativeWindow* w : {&g_game, &g_pad})
        if (w->sdl) tell_hdr(*w);
}

void read_size(ANativeWindow& w) {
    int width = 0, height = 0;
    SDL_GetWindowSizeInPixels(w.sdl, &width, &height);
    w.width = width;
    w.height = height;
}

SDL_DisplayID display_without(SDL_Window* other) {
    const SDL_DisplayID taken = other ? SDL_GetDisplayForWindow(other) : 0;
    SDL_DisplayID* all = SDL_GetDisplays(nullptr);
    SDL_DisplayID found = 0;
    for (int i = 0; all && all[i] && !found; i++)
        if (all[i] != taken) found = all[i];
    SDL_free(all);
    return found;
}

bool several_displays() {
    int n = 0;
    SDL_free(SDL_GetDisplays(&n));
    return n > 1;
}

bool on_a_display(const SDL_Rect& window) {
    SDL_DisplayID* all = SDL_GetDisplays(nullptr);
    bool found = false;
    for (int i = 0; all && all[i] && !found; i++) {
        SDL_Rect display;
        found = SDL_GetDisplayBounds(all[i], &display) && SDL_HasRectIntersection(&window, &display);
    }
    SDL_free(all);
    return found;
}

bool on_x11() { return !strcmp(SDL_GetCurrentVideoDriver(), "x11"); }

void match_display() {
    g_match_at = 0;
    const SDL_DisplayID display = SDL_GetDisplayForWindow(g_game.sdl);
    const std::optional<SDL_DisplayMode> mode = display_mode::wanted(display);
    if (display_mode::same(SDL_GetWindowFullscreenMode(g_game.sdl), mode ? &*mode : nullptr)) return;
    if (mode) LOG("[window] full screen: %dx%d at %.2f Hz", mode->w, mode->h, mode->refresh_rate);
    else LOG("[window] full screen: the desktop's resolution");
    if (!SDL_SetWindowFullscreenMode(g_game.sdl, mode ? &*mode : nullptr)) LOG("[window] not possible: %s", SDL_GetError());
}

bool matched() { return g_game.sdl && fullscreen() && SDL_GetWindowFullscreenMode(g_game.sdl); }

void full_screen(ANativeWindow& w, bool on) {
    if (on && &w == &g_game) match_display();
    const bool switches_back = !on && &w == &g_game && matched() && on_x11();
    const bool done = SDL_SetWindowFullscreen(w.sdl, on);
    if (switches_back) {
        SDL_SyncWindow(w.sdl);
        // window managers push the window into the smaller screen
        if (const Frame& f = g_options.game; f.placed() && !f.maximised) {
            SDL_SetWindowSize(w.sdl, f.width, f.height);
            SDL_SetWindowPosition(w.sdl, f.x, f.y);
        }
    }
    if (done || !on || !SDL_GetWindowFullscreenMode(w.sdl)) return;
    LOG("[window] the display does not switch: %s", SDL_GetError());
    SDL_SetWindowFullscreenMode(w.sdl, nullptr);
    SDL_SetWindowFullscreen(w.sdl, true);
}

// Windows and X11 minimise a window that switched the display once another one is used: not for our own second window or a file dialog
void choose_minimising() { SDL_SetHint(SDL_HINT_VIDEO_MINIMIZE_ON_FOCUS_LOSS, g_options.count == 2 || g_kept_shown ? "0" : "auto"); }

// a switched display may move the others: where the second window is then says nothing
Frame pad_frame() {
    Frame f = g_options.pad.of(g_pad.sdl);
    if (matched()) f.x = g_options.pad.x, f.y = g_options.pad.y;
    return f;
}

void destroy(ANativeWindow& w) {
#ifdef __APPLE__
    if (w.view) SDL_Metal_DestroyView(w.view);
    w.view = nullptr;
#endif
    if (w.sdl) SDL_DestroyWindow(w.sdl);
    w.sdl = nullptr;
}

bool create(ANativeWindow& w, const char* title, const Frame& frame, SDL_Window* other) {
    w.sdl = frame.open(title, flags(), display_without(other));
    if (!w.sdl) {
        LOG("[window] cannot open a window: %s", SDL_GetError());
        return false;
    }
#ifdef __APPLE__
    if (!(w.view = SDL_Metal_CreateView(w.sdl))) {
        LOG("[window] cannot draw in a window: %s", SDL_GetError());
        destroy(w);
        return false;
    }
#endif
    // Wayland tells on which of several displays a window is once it is shown
    if (&w == &g_game && ((flags() & SDL_WINDOW_HIDDEN) || !several_displays())) match_display();
    frame.apply(w.sdl);
    read_size(w);
    return true;
}

void layout() {
    const uint32_t state = g_state;
    const bool off_tv = state & game_state::kOffTv;
    g_pad_picture = off_tv || (g_options.count == 1 && (state & (game_state::kMenu | game_state::kChoosing | game_state::kCutout)));
    const gfx::ScreenRect whole{0, 0, (float)g_game.width, (float)g_game.height}, none{0, 0, -1, -1};
    const bool pad = g_pad_picture;
    keep_answering([=] { gfx::set_layout(pad ? none : whole, pad ? whole : gfx::ScreenRect{}, pad, off_tv); });
    pointer::place(state, g_pad_picture || (state & game_state::kCutTop) || (g_options.count == 2 && (state & game_state::kCutLine)));
}

void state_changed(uint32_t state) {
    g_state = state;
    SDL_Event e{};
    e.type = g_state_event;
    SDL_PushEvent(&e);
}

void send_physical() {
    const SDL_DisplayMode* own = matched() ? SDL_GetDesktopDisplayMode(SDL_GetDisplayForWindow(g_game.sdl)) : nullptr;
    if (own) gfx::set_tv_physical((uint32_t)std::lround(own->w * own->pixel_density), (uint32_t)std::lround(own->h * own->pixel_density));
    else gfx::set_tv_physical(g_game.width, g_game.height);
    if (g_options.count == 1) gfx::set_drc_physical(g_game.width, g_game.height);
    else gfx::set_drc_physical(g_pad.sdl ? g_pad.width.load() : kPadWidth, g_pad.sdl ? g_pad.height.load() : kPadHeight);
}

void resized(ANativeWindow& w) {
    read_size(w);
    g_resized = SDL_GetTicks();
    keep_answering([&w] { &w == &g_game ? gfx::set_window(&w) : gfx::set_drc_window(&w); });
    layout();
}

ANativeWindow* window_of(SDL_WindowID id) {
    if (g_game.sdl && SDL_GetWindowID(g_game.sdl) == id) return &g_game;
    if (g_pad.sdl && SDL_GetWindowID(g_pad.sdl) == id) return &g_pad;
    return nullptr;
}

bool point_in(const ANativeWindow& w, float a, float x, float y, float& u, float& v, int shape = 0) {
    const float density = SDL_GetWindowPixelDensity(w.sdl), W = w.width, H = w.height;
    if (W <= 0 || H <= 0 || a <= 0) return false;
    const float width = shape == 1 ? W : shape == 2 ? std::max(W, H * a) : std::min(W, H * a), height = shape == 1 ? H : width / a;
    u = (x * density - (W - width) / 2) / width;
    v = (y * density - (H - height) / 2) / height;
    const bool inside = u >= 0 && u <= 1 && v >= 0 && v <= 1;
    u = std::clamp(u, 0.0f, 1.0f);
    v = std::clamp(v, 0.0f, 1.0f);
    return inside;
}

// where the level map is in that window
bool page_point(const ANativeWindow& w, float x, float y, float& u, float& v) {
    if (&w == &g_pad) return point_in(w, 16 / 9.0f, x, y, u, v);
    return &w == &g_game && level_page::over() && point_in(w, 1, x, y, u, v, 1);
}

void release_touch() {
    level_page::touch(-1, -1, 0);
    if (!g_touching) return;
    g_touching = nullptr;
    pointer::finger(false);
    input::set_touch(false, 0, 0);
}

void mouse(SDL_WindowID id, float x, float y, int down) {
    ANativeWindow* w = window_of(id);
    const bool cut = (g_state & game_state::kCutLine) && (g_state & game_state::kCutTop);
    const bool over = w == &g_game && level_page::over() && !g_touching;
    if (!w || (w == &g_game && !over && !g_pad_picture && !cut)) return release_touch();
    float u, v;
    if (w == &g_pad || over) {
        const bool on_page = page_point(*w, x, y, u, v);
        if (((on_page || down <= 0) && level_page::touch(u, v, down)) || over) return;
    }
    const bool inside = point_in(*w, gfx::drc_picture_aspect(), x, y, u, v, w == &g_game ? gfx::picture_shape() : 0);
    if (down > 0 && inside) g_touching = w->sdl;
    if (g_touching != w->sdl) return;
    if (down == 0) g_touching = nullptr;
    pointer::finger(down != 0);
    input::set_touch(down != 0, u, v);
}

bool on_page(const SDL_TouchFingerEvent& e) { return level_page::held() && window_of(e.windowID) == (level_page::over() ? &g_game : &g_pad) && SDL_GetTouchDeviceType(e.touchID) == SDL_TOUCH_DEVICE_DIRECT; }

// all fingers on the level map; SDL's mouse follows only the first one
void page_fingers(const SDL_TouchFingerEvent& e) {
    if (!on_page(e)) return;
    ANativeWindow* w = window_of(e.windowID);
    int n = 0, wide = 0, high = 0;
    SDL_Finger** const fingers = SDL_GetTouchFingers(e.touchID, &n);
    SDL_GetWindowSize(w->sdl, &wide, &high);
    std::vector<ui::LevelHud::Point> all((size_t)std::max(n, 0));
    for (int i = 0; i < n; i++) page_point(*w, fingers[i]->x * (float)wide, fingers[i]->y * (float)high, all[i].x, all[i].y);
    SDL_free(fingers);
    if (!all.empty()) level_page::fingers(all);
    else mouse(e.windowID, e.x * (float)wide, e.y * (float)high, 0);
}

bool fingers_down() {
    int n = 0;
    bool down = false;
    SDL_TouchID* const all = SDL_GetTouchDevices(&n);
    for (int i = 0; i < n; i++) {
        int fingers = 0;
        SDL_free(SDL_GetTouchFingers(all[i], &fingers));
        down |= fingers > 0 && SDL_GetTouchDeviceType(all[i]) == SDL_TOUCH_DEVICE_DIRECT;
    }
    SDL_free(all);
    return down;
}

void toggle_fullscreen(SDL_WindowID id) {
    ANativeWindow* w = window_of(id);
    if (!w) return;
    const bool on = !(SDL_GetWindowFlags(w->sdl) & SDL_WINDOW_FULLSCREEN);
    full_screen(*w, on);
    if (w == &g_game) options::set("fullscreen", on);
}

void open_pad_window() {
    if (!create(g_pad, "Paint Splash - GamePad", g_options.pad, g_game.sdl)) {
        g_options.count = 1;
        return;
    }
    SDL_ShowWindow(g_pad.sdl);
    tell_hdr();
    keep_answering([] { gfx::set_drc_window(&g_pad); });
}

void choose_count(int count) {
    options::set("two_windows", count == 2);
    if (!g_lent) set_count(count);
}

void options_for_count() {
    choose_minimising();
    one_picture::want(g_options.count == 1);
    cut_top::want(g_options.count == 2 && options::number("cut_top", 1));
}

}  // namespace

// an animation or a change of state shows sizes in between: only one that stays is the player's
void Frame::follow(SDL_Window* window) {
    const SDL_WindowFlags now = SDL_GetWindowFlags(window);
    if (now & (SDL_WINDOW_HIDDEN | SDL_WINDOW_MINIMIZED)) return;
    fullscreen = now & SDL_WINDOW_FULLSCREEN;
    if (fullscreen) {
        // SDL on X11 forgets it when a window is shown for the first time in full screen on another display
        if (!std::exchange(told, true) && maximised && !strcmp(SDL_GetCurrentVideoDriver(), "x11")) SDL_MaximizeWindow(window);
        seen = {};
        return;
    }
    told = false;
    if (now & SDL_WINDOW_MAXIMIZED) {
        maximised = true;
        seen = {};
        return;
    }
    SDL_Rect r;
    SDL_GetWindowPosition(window, &r.x, &r.y);
    SDL_GetWindowSize(window, &r.w, &r.h);
    if (!SDL_RectsEqual(&r, &seen)) {
        seen = r;
        since = SDL_GetTicks();
    } else if (SDL_GetTicks() - since >= kSizeSettles) {
        x = r.x, y = r.y, width = r.w, height = r.h;
        maximised = false;
    }
}

Frame Frame::of(SDL_Window* window) const {
    Frame f = *this;
    if (!window || SDL_GetWindowFlags(window) & SDL_WINDOW_HIDDEN) return f;
    f.follow(window);
    f.told = false;
    if (!(SDL_GetWindowFlags(window) & kNotNormal)) {
        f.x = f.seen.x, f.y = f.seen.y, f.width = f.seen.w, f.height = f.seen.h;
        f.maximised = false;
        return f;
    }
    SDL_Rect display;
    const SDL_Point middle{f.x + f.width / 2, f.y + f.height / 2};
    const SDL_DisplayID id = SDL_GetDisplayForWindow(window);
    const bool known = SDL_GetDisplayBounds(id, &display);
    if (const SDL_DisplayMode* own = SDL_GetDesktopDisplayMode(id)) display.w = own->w, display.h = own->h;
    if (known && !(f.placed() && SDL_PointInRect(&middle, &display))) {
        f.x = display.x + (display.w - f.width) / 2;
        f.y = display.y + (display.h - f.height) / 2;
    }
    return f;
}

// made in its place, never moved there: on Windows a move to a display with another scaling changes the size
SDL_Window* Frame::open(const char* title, SDL_WindowFlags flags, SDL_DisplayID otherwise) const {
    SDL_Point at{x, y};
    if (!placed() || !on_a_display({x, y, width, height})) at.x = at.y = otherwise ? SDL_WINDOWPOS_CENTERED_DISPLAY(otherwise) : SDL_WINDOWPOS_UNDEFINED;
    const SDL_PropertiesID p = SDL_CreateProperties();
    SDL_SetStringProperty(p, SDL_PROP_WINDOW_CREATE_TITLE_STRING, title);
    SDL_SetNumberProperty(p, SDL_PROP_WINDOW_CREATE_X_NUMBER, at.x);
    SDL_SetNumberProperty(p, SDL_PROP_WINDOW_CREATE_Y_NUMBER, at.y);
    SDL_SetNumberProperty(p, SDL_PROP_WINDOW_CREATE_WIDTH_NUMBER, width);
    SDL_SetNumberProperty(p, SDL_PROP_WINDOW_CREATE_HEIGHT_NUMBER, height);
    SDL_SetNumberProperty(p, SDL_PROP_WINDOW_CREATE_FLAGS_NUMBER, (Sint64)flags);
    SDL_Window* window = SDL_CreateWindowWithProperties(p);
    SDL_DestroyProperties(p);
    return window;
}

void Frame::apply(SDL_Window* window) const {
    if (maximised) SDL_MaximizeWindow(window);
    if (fullscreen) SDL_SetWindowFullscreen(window, true);
}

void hand_over(const Options& o) {
    if (options::exchanged()) return (void)unsetenv(kHandedOver);  // other settings decide about the windows too
    std::string all = std::to_string(o.count);
    for (const Frame& f : {o.game, o.pad})
        for (const int n : {f.width, f.height, f.x, f.y, (int)f.maximised, (int)f.fullscreen}) all += " " + std::to_string(n);
    setenv(kHandedOver, all.c_str(), 1);
}

void take_over(Options& options) {
    const char* all = getenv(kHandedOver);
    if (!all) return;
    std::istringstream in(all);
    Options o;
    in >> o.count;
    for (Frame* f : {&o.game, &o.pad}) in >> f->width >> f->height >> f->x >> f->y >> f->maximised >> f->fullscreen;
    if (!in || o.count < 1 || o.count > 2) return;
    options = o;
    options.handed_over = true;
}

void keep_answering(const std::function<void()>& change) {
    const auto done = std::async(std::launch::async, change);
    while (done.wait_for(std::chrono::milliseconds(1)) != std::future_status::ready) SDL_PumpEvents();
}

Graphics graphics(std::string& name) {
#ifdef __APPLE__
    void* library = dlopen(gfx::native_window::vulkan_library(), RTLD_NOW | RTLD_LOCAL);
    const auto proc = library ? (PFN_vkGetInstanceProcAddr)dlsym(library, "vkGetInstanceProcAddr") : nullptr;
    if (!proc) return Graphics::None;
#else
    if (!SDL_Vulkan_LoadLibrary(gfx::native_window::vulkan_library()) && !SDL_Vulkan_LoadLibrary(nullptr)) return Graphics::None;
    const auto proc = (PFN_vkGetInstanceProcAddr)SDL_Vulkan_GetVkGetInstanceProcAddr();
#endif
    const auto create = (PFN_vkCreateInstance)proc(nullptr, "vkCreateInstance");
    const std::vector<const char*> extensions = gfx::native_window::instance_extensions();
    const VkInstanceCreateInfo info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, nullptr, 0, nullptr, 0, nullptr, (uint32_t)extensions.size(), extensions.data()};
    VkInstance instance = VK_NULL_HANDLE;
    if (!create || create(&info, nullptr, &instance) != VK_SUCCESS) return Graphics::None;
    const auto devices = (PFN_vkEnumeratePhysicalDevices)proc(instance, "vkEnumeratePhysicalDevices");
    uint32_t n = 0;
    devices(instance, &n, nullptr);
    std::vector<VkPhysicalDevice> all(n);
    if (n) devices(instance, &n, all.data());
    all.resize(n);
    Graphics found = Graphics::None;
    for (VkPhysicalDevice d : all) {
        VkPhysicalDeviceProperties p{};
        ((PFN_vkGetPhysicalDeviceProperties)proc(instance, "vkGetPhysicalDeviceProperties"))(d, &p);
        if (p.deviceType != VK_PHYSICAL_DEVICE_TYPE_CPU) found = Graphics::Card;
        else if (found == Graphics::None) {
            found = Graphics::Software;
            name = p.deviceName;
        }
    }
    ((PFN_vkDestroyInstance)proc(instance, "vkDestroyInstance"))(instance, nullptr);
    return found;
}

bool open(const Options& options) {
    g_options = options;
    g_state_event = SDL_RegisterEvents(1);
    SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, "1");
    SDL_SetHint(SDL_HINT_VIDEO_WAYLAND_MODE_SCALING, "aspect");
    if (!create(g_game, "Paint Splash", options.game, nullptr)) return false;
    tell_hdr();
    gfx::set_window(&g_game);
    options_for_count();
    send_physical();
    layout();
    game_state::set_listener(state_changed);
    pointer::open();
    return true;
}

void set_count(int count) {
    if (count == g_options.count) return;
    release_touch();
    g_options.count = count;
    if (count == 2) choose_minimising();
    if (count == 2 && g_shown) {
        open_pad_window();
    } else if (g_pad.sdl) {
        layout();  // an open menu is in the other window before this one goes
        keep_answering([] { gfx::set_drc_window(nullptr); });
        g_options.pad = pad_frame();
        destroy(g_pad);
        gfx::set_hdr_display(false, 0, 0, true);
    }
    options_for_count();
    send_physical();
    layout();
}

void show() {
    g_shown = true;
    SDL_ShowWindow(g_game.sdl);
    if (g_options.count == 2) open_pad_window();
    send_physical();
    match_display_soon(kChoiceSettles);
    g_pointer_moved = SDL_GetTicks();
}

bool shown() { return g_shown; }
void options_changed() { options_for_count(); }
int count() { return g_options.count; }
bool wide() {
    const SDL_DisplayMode* own = matched() ? SDL_GetDesktopDisplayMode(SDL_GetDisplayForWindow(g_game.sdl)) : nullptr;
    return own ? std::lround(own->w * 9 / 16.0f) == own->h : std::lround(g_game.width * 9 / 16.0f) == g_game.height;
}
bool fullscreen() { return SDL_GetWindowFlags(g_game.sdl) & SDL_WINDOW_FULLSCREEN; }

void set_fullscreen(bool on) {
    full_screen(g_game, on);
    options::set("fullscreen", on);
}

void switch_second() {
    if (!g_lent) choose_count(g_options.count == 1 ? 2 : 1);
}

Options place() {
    Options o = g_options;
    o.count = options::number("two_windows", o.count == 2) ? 2 : 1;  // changed in the settings, the windows follow when these are closed
    o.game = o.game.of(g_game.sdl);
    o.pad = pad_frame();
    return o;
}

float refresh_rate() { return display_mode::rate(SDL_GetCurrentDisplayMode(g_game.sdl ? SDL_GetDisplayForWindow(g_game.sdl) : SDL_GetPrimaryDisplay())); }

std::vector<float> refresh_rates() {
    std::vector<float> all = matched() ? display_mode::rates(*SDL_GetWindowFullscreenMode(g_game.sdl)) : std::vector<float>{};
    all.insert(all.begin(), refresh_rate());
    return all;
}

void match_display_soon(Uint64 ms) { g_match_at = SDL_GetTicks() + ms; }

void keep_shown(bool on) {
    g_kept_shown = on;
    choose_minimising();
}

void look_for_cover() {
#ifdef __APPLE__
    for (ANativeWindow* w : {&g_game, &g_pad}) {
        const bool covered = w->sdl && (SDL_GetWindowFlags(w->sdl) & (SDL_WINDOW_OCCLUDED | SDL_WINDOW_MINIMIZED));
        if (w->covered.exchange(covered) != covered && w == &g_game) LOG("[window] %s", covered ? "covered: the game goes on without it" : "seen again");
    }
#else
    const SDL_WindowFlags flags = SDL_GetWindowFlags(g_game.sdl);
    // minimised in a switched display it takes no picture: each one would fail and ask for a new swapchain.
    // KDE takes only 30 pictures a second of a minimised window with VSync, and the game would wait for them
    const bool covered = ((flags & SDL_WINDOW_MINIMIZED) && matched()) || ((flags & SDL_WINDOW_OCCLUDED) && gfx::native_window::hidden_takes_fifo());
    if (g_game.covered.exchange(covered) != covered) LOG("[window] %s", covered ? "minimised: the game goes on without it" : "seen again");
#endif
}

SDL_Window* game() { return g_game.sdl; }

bool pad_size(int& width, int& height) {
    if (!g_pad.sdl) return false;
    width = g_pad.width;
    height = g_pad.height;
    return width > 0 && height > 0;
}

bool game_size(int& width, int& height) {
    width = g_game.width;
    height = g_game.height;
    return g_game.sdl && width > 0 && height > 0;
}

SDL_Renderer* renderer(SDL_Window* window) {
    const SDL_PropertiesID p = SDL_CreateProperties();
    SDL_SetPointerProperty(p, SDL_PROP_RENDERER_CREATE_WINDOW_POINTER, window);
    if (gfx::native_window::mailbox_never_tears()) SDL_SetPointerProperty(p, SDL_PROP_RENDERER_CREATE_VULKAN_INSTANCE_POINTER, gfx::R.instance);
    SDL_Renderer* r = SDL_CreateRendererWithProperties(p);
    SDL_DestroyProperties(p);
    return r;
}

#ifdef __APPLE__
void try_out() {
    static struct : gfx::DrcPage {
        std::atomic<bool> asked{false};
        std::atomic<int> width{0}, height{0};
        bool changed() override {
            if (!asked.exchange(true)) gfx::show_page();
            return true;
        }
        void prepare() override {}
        bool covers() const override { return true; }
        void draw(VkCommandBuffer, VkRenderPass, VkFormat, VkExtent2D size) override {
            width = (int)size.width;
            height = (int)size.height;
        }
    } page;
    const auto on_main = [](SDL_MainThreadCallback f) { SDL_RunOnMainThread(f, nullptr, true); };
    while (!g_shown) SDL_Delay(100);
    SDL_Delay(2000);
    on_main([](void*) {
        lend();
        gfx::set_page(&page);
    });
    SDL_Delay(1000);
    on_main([](void*) {
        int w = 0, h = 0;
        SDL_GetWindowSizeInPixels(g_game.sdl, &w, &h);
        LOG("[selftest] settings %dx%d in a window of %dx%d", page.width.load(), page.height.load(), w, h);
        gfx::set_page(nullptr);
        take_back();
    });
    const auto speed = [](const char* window) {
        const uint64_t before = gfx::frames_finished(), began = SDL_GetTicksNS();
        SDL_Delay(4000);
        const uint64_t frames = gfx::frames_finished() - before;
        LOG("[selftest] %s: covered %d, %.1f frames a second", window, (int)g_game.covered.load(), frames * 1e9 / (SDL_GetTicksNS() - began));
    };
    SDL_Delay(1000);
    speed("visible");
    on_main([](void*) { SDL_MinimizeWindow(g_game.sdl); });
    SDL_Delay(2000);
    speed("minimised");
    on_main([](void*) { SDL_RestoreWindow(g_game.sdl); });
}
#endif

SDL_Window* lend() {
    release_touch();
    g_lent = true;
    SDL_ShowCursor();
    return g_game.sdl;
}

void take_back() {
    g_lent = false;
    g_pointer_moved = SDL_GetTicks();
}

void close() {
    game_state::set_listener(nullptr);
    pointer::close();
    keep_answering([] {
        gfx::set_drc_window(nullptr);
        gfx::set_window(nullptr);
    });
    destroy(g_pad);
    destroy(g_game);
}

bool event(const SDL_Event& e) {
    if (e.type == g_state_event) {
        layout();
        return true;
    }
    switch (e.type) {
    case SDL_EVENT_QUIT: return false;
    case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
        if (window_of(e.window.windowID) == &g_pad) {
            choose_count(1);
            return true;
        }
        return window_of(e.window.windowID) != &g_game;
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
        if (ANativeWindow* w = window_of(e.window.windowID)) resized(*w);
        return true;
    case SDL_EVENT_WINDOW_DISPLAY_CHANGED:
        if (window_of(e.window.windowID) == &g_game) match_display_soon(kChoiceSettles);
        return true;
    case SDL_EVENT_WINDOW_FOCUS_LOST:
        if (!g_touching || SDL_GetWindowID(g_touching) == e.window.windowID) release_touch();
        return true;
    case SDL_EVENT_MOUSE_MOTION:
        g_pointer_moved = SDL_GetTicks();
        SDL_ShowCursor();
        if (e.motion.which == SDL_TOUCH_MOUSEID && level_page::held()) return true;
        if (g_touching || level_page::held()) mouse(e.motion.windowID, e.motion.x, e.motion.y, -1);
        return true;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
        if (e.button.which == SDL_TOUCH_MOUSEID && !e.button.down && level_page::held() && fingers_down()) return true;
        if (e.button.button == SDL_BUTTON_LEFT) mouse(e.button.windowID, e.button.x, e.button.y, e.button.down);
        return true;
    case SDL_EVENT_FINGER_DOWN:
    case SDL_EVENT_FINGER_MOTION:
    case SDL_EVENT_FINGER_UP: page_fingers(e.tfinger); return true;
    case SDL_EVENT_FINGER_CANCELED:
        if (on_page(e.tfinger)) level_page::touch(-1, -1, 0);
        return true;
    case SDL_EVENT_MOUSE_WHEEL: {
        float u, v;
        const ANativeWindow* w = window_of(e.wheel.windowID);
        if (w && page_point(*w, e.wheel.mouse_x, e.wheel.mouse_y, u, v)) level_page::wheel(u, v, e.wheel.direction == SDL_MOUSEWHEEL_FLIPPED ? -e.wheel.y : e.wheel.y);
        return true;
    }
    case SDL_EVENT_KEY_DOWN:
        if (e.key.repeat) return true;
        if (e.key.scancode == SDL_SCANCODE_F11 || (e.key.scancode == SDL_SCANCODE_RETURN && (e.key.mod & SDL_KMOD_ALT))) toggle_fullscreen(e.key.windowID);
        else if (e.key.scancode == SDL_SCANCODE_F10) switch_second();
        return true;
    default: return true;
    }
}

gfx::HdrOffer hdr_offer() {
    tell_hdr();
    if (wayland_startup::hdr_after_restart()) return gfx::HdrOffer::Yes;
    const gfx::HdrOffer offer = gfx::hdr_offer();
    return offer == gfx::HdrOffer::NoDriver && getenv("GAMESCOPE_WAYLAND_DISPLAY") ? gfx::HdrOffer::NoDisplay : offer;
}

void tick() {
    if (const float hz = refresh_rate(); gfx::native_window::g_display_rate.exchange(hz) != hz) {
        LOG("[window] the display shows %.2f pictures a second", hz);
        if (options::number("frame_rate", 0)) lossless::apply();
    }
    if (gfx::hdr_running()) tell_hdr();
    const Uint64 now = SDL_GetTicks();
    if (g_match_at && now >= g_match_at && g_game.sdl) match_display();
    if (g_resized && now - g_resized >= kSizeSettles) {
        g_resized = 0;
        send_physical();
    }
    if (g_shown && !g_lent && now - g_pointer_moved >= kPointerRests && !g_touching) SDL_HideCursor();
    if (g_game.sdl) g_options.game.follow(g_game.sdl);
    if (g_pad.sdl) {
        const SDL_Point at{g_options.pad.x, g_options.pad.y};
        g_options.pad.follow(g_pad.sdl);
        if (matched()) g_options.pad.x = at.x, g_options.pad.y = at.y;
    }
}

}  // namespace desktop::windows
