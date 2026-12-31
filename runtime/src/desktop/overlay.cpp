#include "overlay.h"

#ifdef _WIN32
#include <windows.h>
#endif
#include <unistd.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <thread>

#include "../android/jni_bridge.h"
#include "../button_pictures.h"
#include "../game_state.h"
#include "../ui/font.h"
#include "../vk/vk_window.h"
#include "best_menu.h"
#include "desktop.h"
#include "power.h"
#include "rows.h"
#include "sdl_painter.h"

namespace desktop::overlay {
namespace {

namespace fs = std::filesystem;
using namespace menu;

enum Item { kFps = 1, kFrame = 2, kCpu = 4, kGpu = 8, kCpuHeat = 16, kGpuHeat = 32, kSettings = 128, kBattery = 256, kWatts = 512, kUsual = 255 };
constexpr float kFigures = 1 / 40.0f, kHint = 1 / 18.0f, kFiguresAt = 0.01f, kHintAt = 0.12f, kFastAt = 0.89f;  // speech bubbles are at the top
constexpr ui::Color kBack = 0xA0000000, kEdge = 0xFF000000;
constexpr Uint64 kEvery = 1000, kGameFirst = 400, kTip = 6000, kSaid = 2000;
#ifdef __APPLE__
constexpr SDL_WindowFlags kGraphics = SDL_WINDOW_METAL;
#else
constexpr SDL_WindowFlags kGraphics = SDL_WINDOW_VULKAN;
#endif
const std::string kBetween = " · ";

std::atomic<bool> g_listening{false};

class Bubble {
public:
    ~Bubble() { hide(); }
    void hide() {
        painter_.reset();
        if (renderer_) SDL_DestroyRenderer(renderer_);
        if (window_) SDL_DestroyWindow(window_);
        renderer_ = nullptr;
        window_ = nullptr;
        words_.clear();
    }
    bool pressed(const SDL_MouseButtonEvent& e) const {
        if (!window_) return false;
        const SDL_FPoint at{e.x, e.y};
        return e.windowID == SDL_GetWindowID(window_) || (e.windowID == SDL_GetWindowID(over_) && SDL_PointInRectFloat(&at, &place_));
    }
    explicit Bubble(ui::Face face) : face_(face) {}
    void show(SDL_Window* over, const std::string& words, float share, float at) {
        int w = 0, h = 0;
        SDL_GetWindowSizeInPixels(over, &w, &h);
        const float density = SDL_GetWindowPixelDensity(over);
        if (w <= 0 || h <= 0 || density <= 0 || (words == words_ && over == over_ && w == w_ && h == h_)) return;
        const std::u32string text = ui::wide(words);
        const ui::Font& font = ui::font(face_, text);
        float size = (float)std::min(w, h) * share;
        size *= std::min(1.0f, (float)w * 0.97f / (font.width(text, size) + size));
        const int wide = (int)std::ceil((font.width(text, size) + size) / density), high = (int)std::ceil(size * 1.5f / density);
        const int x = (int)((float)w / density - (float)wide) / 2, y = (int)((float)h * at / density);
        if (!window_ || over != over_) {
            hide();
            window_ = SDL_CreatePopupWindow(over, x, y, wide, high, SDL_WINDOW_TOOLTIP | SDL_WINDOW_TRANSPARENT | SDL_WINDOW_HIGH_PIXEL_DENSITY | kGraphics);
            renderer_ = window_ ? windows::renderer(window_) : nullptr;
            if (renderer_) painter_ = std::make_unique<SdlPainter>(renderer_, true);
            else hide();
        } else {
            SDL_SetWindowSize(window_, wide, high);
            SDL_SetWindowPosition(window_, x, y);
            SDL_SyncWindow(window_);
        }
        words_ = words;
        place_ = {(float)x, (float)y, (float)wide, (float)high};
        over_ = over;
        w_ = w;
        h_ = h;
        if (!renderer_) return;
        int pw = 0, ph = 0;
        SDL_GetRenderOutputSize(renderer_, &pw, &ph);
        canvas_.begin((float)pw, (float)ph);
        canvas_.round({0, 0, (float)pw, (float)ph}, (float)ph * 0.25f, kBack);
        font.draw(canvas_, text, ((float)pw - font.width(text, size)) / 2, ((float)ph - font.height(size)) / 2, size, ui::kWhite, kEdge, 0);
        painter_->paint(canvas_);
    }

private:
    const ui::Face face_;
    SDL_Window *window_ = nullptr, *over_ = nullptr;
    SDL_Renderer* renderer_ = nullptr;
    std::unique_ptr<SdlPainter> painter_;
    ui::Canvas canvas_;
    std::string words_;
    SDL_FRect place_{};
    int w_ = 0, h_ = 0;
};

Bubble g_figures(ui::kPlain), g_hint(ui::kText);
Uint64 g_from = 0, g_next = 0, g_said_until = 0;
std::string g_said;
float g_frames = -1, g_since = 0;

float number(const fs::path& file) {
    std::ifstream in(file);
    float v = -1;
    return in >> v ? v : -1;
}

struct Sources {
    fs::path cpu_heat, gpu_heat;
    std::vector<fs::path> gpu;
};

fs::path heat(const fs::path& monitors, std::initializer_list<const char*> names) {
    std::error_code e;
    for (fs::directory_iterator it(monitors, e), end; !e && it != end; it.increment(e)) {
        std::ifstream in(it->path() / "name");
        std::string name;
        in >> name;
        for (const char* n : names)
            if (name == n && number(it->path() / "temp1_input") > 0) return it->path() / "temp1_input";
    }
    return {};
}

const Sources& sources() {
    static const Sources found = [] {
        Sources s;
        s.cpu_heat = heat("/sys/class/hwmon", {"k10temp", "zenpower", "coretemp"});
        s.gpu_heat = heat("/sys/class/hwmon", {"amdgpu", "nouveau", "xe", "i915"});
        std::error_code e;
        for (fs::directory_iterator it("/sys/class/drm", e), end; !e && it != end; it.increment(e))
            if (const fs::path f = it->path() / "device/gpu_busy_percent"; it->path().filename().string().find('-') == std::string::npos && fs::exists(f, e)) s.gpu.push_back(f);
        return s;
    }();
    return found;
}

float cpu_load() {
    static double last = -1;
    static float load = -1;
    static Uint64 then = 0;
    timespec used{};
    clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &used);
    const double seconds = (double)used.tv_sec + (double)used.tv_nsec / 1e9;
    const Uint64 now = SDL_GetTicks();
    if (last >= 0 && now > then) load = 100000 * (float)(seconds - last) / (float)(now - then) / (float)std::max(1u, std::thread::hardware_concurrency());
    last = seconds;
    then = now;
    return load;
}

float gpu_load() {
    float most = -1;
    for (const fs::path& f : sources().gpu) most = std::max(most, number(f));
    return most;
}

std::string print(const char* format, float v) {
    char b[32];
    snprintf(b, sizeof b, format, v);
    return b;
}

std::string part(const std::string& name, float load, const fs::path& heat, bool shown) {
    std::string out = name;
    if (load >= 0) out += print(" %.0f%%", load);
    if (const float t = shown && !heat.empty() ? number(heat) : -1; t > 0) out += print(" %.0f°C", t / 1000);
    return out == name ? "" : out;
}

int items() {
    int can = kFps | kFrame | kCpu | kSettings;
    if (!sources().cpu_heat.empty()) can |= kCpuHeat;
    if (!sources().gpu.empty()) can |= kGpu;
    if (!sources().gpu_heat.empty()) can |= kGpuHeat;
    if (power::has_battery()) can |= kBattery | kWatts;
    return can;
}

std::string figures() {
    float n[gfx::kPerfStats];
    gfx::perf_stats(n);
    if (g_frames < 0) {
        g_frames = n[5];
        g_since = n[6];
    }
    const int on = options::number("perf_items", kUsual) & items();
    std::vector<std::string> out;
    if (on & kFps) {
        std::string s = print("%.0f", n[0]);
        if (const std::string shown = print("%.0f", n[3]); shown != s) s += "→" + shown;
        s += " fps";
        if (n[6] - g_since >= 1) s += print(" avg %.1f", (n[5] - g_frames) / (n[6] - g_since));
        out.push_back(s);
    }
    if (on & kFrame) out.push_back(print("%.1f ms", n[1]) + print(" max %.1f", n[2]));
    if (on & (kFrame | kSettings)) {
        std::string s = print("%.0f×", n[8]) + print("%.0f", n[9]);
        if (std::fabs(n[7] - 1) > 0.005f) s += print(" %.2f×", n[7]);
        if (n[10] > 0) s += print(" dyn ≥%.2f×", n[10]) + (n[11] >= 0 ? print(" %.0f%%", n[11] * 100) : "");
        out.push_back(s);
    }
    const float cpu = cpu_load();
    if (on & (kCpu | kCpuHeat)) out.push_back(part("CPU", on & kCpu ? cpu : -1, sources().cpu_heat, on & kCpuHeat));
    if (on & (kGpu | kGpuHeat)) out.push_back(part("GPU", on & kGpu ? gpu_load() : -1, sources().gpu_heat, on & kGpuHeat));
    if (on & (kBattery | kWatts)) {
        const power::Battery b = power::battery();
        std::string s;
        if (on & kBattery && b.percent >= 0) s = print(" %.0f%%", (float)b.percent);
        if (on & kWatts && b.watts >= 0) s += print(" %.1f W", b.watts);
        if (!s.empty()) out.push_back("Bat" + s);
    }
    if (on & kSettings) {
        if (options::number("fsr", 0)) out.push_back("FSR 1");
        if (!options::number("edge_smoothing", 1)) out.push_back("FXAA off");
        else if (options::number("smaa", 0)) out.push_back("SMAA");
        if (!options::number("depth_of_field", 1)) out.push_back("DoF off");
        if (const int b = options::number("bloom_strength", 100); b < 100) out.push_back("Bloom " + (b ? std::to_string(b) + "%" : "off"));
        if (const int shadows = options::number("shadows", 2); shadows < 2) out.push_back(shadows == 1 ? "Near shadows only" : "Shadows off");
        if (const int s = options::number("sharpening", 0)) out.push_back("Sharpened " + std::to_string(s) + "%");
        if (std::ranges::any_of(std::array{"saturation", "brightness", "contrast", "gamma"}, [](const char* n) { return options::number(n, 100) != 100; })) out.push_back("Own colours");
        if (options::number("sharp_shadows", 0)) out.push_back("Sharp shadows");
        if (options::number("aniso", 0)) out.push_back("Aniso 16×");
        if (options::number("fast_shaders", 0)) out.push_back("Fast shaders");
    }
    std::string line;
    for (const std::string& s : out)
        if (!s.empty()) line += (line.empty() ? "" : kBetween) + s;
    return line;
}

std::vector<Row> page_rows() {
    static constexpr std::pair<int, const char*> kItems[] = {{kFps, "perf_fps"}, {kFrame, "perf_frame"}, {kCpu, "perf_cpu"}, {kGpu, "perf_gpu"},
                                                             {kCpuHeat, "perf_temp_cpu"}, {kGpuHeat, "perf_temp_gpu"}, {kBattery, "perf_battery"}, {kWatts, "perf_watts"}, {kSettings, "perf_settings"}};
    const bool shown = options::number("perf_hud", 0);
    std::vector<Row> rows = {title("opt_perf"), {.kind = Row::Toggle, .label = text("perf_show"), .values = on_off(), .at = shown, .act = [](int on) { options::set("perf_hud", on); }, .usual = 0}};
    for (const auto& [bit, name] : kItems)
        if (items() & bit)
            rows.push_back({.kind = Row::Toggle, .label = text(name), .values = on_off(), .at = (options::number("perf_items", kUsual) & bit) != 0,
                            .act = [bit = bit](int on) {
                                const int now = options::number("perf_items", kUsual);
                                options::set("perf_items", on ? now | bit : now & ~bit);
                            }, .enabled = shown, .indent = true, .usual = (kUsual & bit) != 0});
    return rows;
}

void hold_hint(SDL_Window* game, const char* words, button_pictures::Slot slot, float at) {
    const std::string mark = pad::button(slot, "");
    if (mark.empty()) g_hint.hide();
    else g_hint.show(game, text(words, {mark == "R" && ui::has_game_fonts() ? "\uE084" : mark}), kHint, at);
}

bool g_offers = false, g_offer_seen = false;  // it stands; its line is the one shown

bool offer_stands() {
    static bool before = false;
    const bool slow = game_state::now() & game_state::kSlow;
    if (slow != std::exchange(before, slow)) g_offers = slow && options::number("slow_hint", 1) && !power::holds_back() && best_menu::first_offer();
    return g_offers;
}

}  // namespace

Row row() {
    Row r = page("opt_perf", text("opt_perf_hint"), page_rows);
    r.values = {on_off()[options::number("perf_hud", 0) != 0]};
    return r;
}

void tick(SDL_Window* game) {
#ifdef _WIN32
    // Wine: Direct3D for a note and the game's Vulkan wait for each other for good
    static const bool wine = GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version") != nullptr;
    if (wine) return;
#endif
    const Uint64 now = SDL_GetTicks();
    if (!g_from) {
        g_from = now + kGameFirst;
        g_next = g_from + 2 * kEvery;
    }
    if (now < g_from) return;
    const bool title = (game_state::now() & (game_state::kTitle | game_state::kFading)) == game_state::kTitle;
    static Uint64 tip_until = 0;
    if (title && !tip_until) tip_until = now + kTip;
    if (game_state::now() & game_state::kFilm && options::number("fast_scene_used", 0)) options::set("fast_scene_used", 0);
    g_offer_seen = false;
    if (now < g_said_until) g_hint.show(game, g_said, kHint, kFastAt);
    else if (g_listening) hold_hint(game, "mic_hold", button_pictures::kA, kHintAt);
    else if (game_state::now() & game_state::kFastScene) {
        if (!options::number("fast_scene_used", 0)) options::set("fast_scene_used", 1);
        g_hint.show(game, text("fast_scene_on"), kHint, kFastAt);
    } else if (title && now < tip_until && options::number("fullscreen", -1) < 0 && !windows::fullscreen()) g_hint.show(game, text("pc_fullscreen_tip", {fullscreen_key()}), kHint, kHintAt);
    else if (game_state::now() & game_state::kFastHint && !options::number("fast_scene_used", 0)) hold_hint(game, game_state::now() & game_state::kFilm ? "film_hint" : "fast_scene_hint", button_pictures::kR, kFastAt);
    else if (offer_stands()) {
        g_offer_seen = true;
        g_hint.show(game, text("slow_hint", {pad::settings_button(), text("opt_best")}), kHint, kFastAt);
    } else g_hint.hide();
    if (!options::number("perf_hud", 0)) return g_figures.hide();
    if (now < g_next) return;
    g_next = now + kEvery;
    if (const std::string line = figures(); line.empty()) g_figures.hide();
    else g_figures.show(game, line, kFigures, kFiguresAt);
}

void hide() {
    g_figures.hide();
    g_hint.hide();
    g_offers = g_offer_seen = false;
    g_from = g_next = 0;
    g_frames = -1;
}

void say(const std::string& words) {
    g_said = words;
    g_said_until = SDL_GetTicks() + kSaid;
}

bool listening() { return g_listening; }

bool offers() { return g_offer_seen; }

bool event(const SDL_Event& e) {
    if (!g_offer_seen || e.type != SDL_EVENT_MOUSE_BUTTON_DOWN || !g_hint.pressed(e.button)) return false;
    best_menu::offer();
    return true;
}

}  // namespace desktop::overlay

void jni::mic_listening(bool on) { desktop::overlay::g_listening = on; }
