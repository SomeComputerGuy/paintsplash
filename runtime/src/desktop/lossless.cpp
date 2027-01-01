#include "lossless.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <filesystem>

#include "../native_rate.h"
#include "../vk/lsfg.h"
#include "../vk/vk_window.h"
#include "chooser.h"
#include "desktop.h"
#include "rows.h"

namespace desktop::lossless {
namespace {

namespace fs = std::filesystem;
using namespace menu;

constexpr int kFlows[] = {25, 50, 75, 100};
constexpr uintmax_t kLargest = 64 << 20;
const std::vector<SDL_DialogFileFilter> kDll = {{"Lossless.dll", "dll"}, {"*", "*"}};

fs::path g_dll;
bool g_tested = false;

int rate() { return chosen() % kNative; }
bool on() { return rate() > kRate && there(); }

void take(const std::string& file) {
    std::error_code e;
    std::string problem;
    bool tested = false;
    if (fs::file_size(file, e) > kLargest || e) problem = "Lossless.dll";
    else problem = gfx::fg::check_dll(file, &tested);
    if (problem.empty()) {
        const fs::path part = g_dll.string() + ".new";
        fs::create_directories(g_dll.parent_path(), e);
        if (fs::copy_file(file, part, fs::copy_options::overwrite_existing, e)) fs::rename(part, g_dll, e);
        if (e) {
            std::error_code ignored;
            fs::remove(part, ignored);
            return tell_now(text("files_not_written"), "fg_title");
        }
    }
    if (!problem.empty()) return ask("fg_title", text("fg_bad_dll", {problem}), {{text("opt_ok"), ui::Button::Close}}, nullptr);
    g_tested = tested;
    if (windows::refresh_rate() * 1.1f >= 60) options::set("frame_rate", on() ? chosen() : kRate + 2);
    g_view.refill();
    ask("fg_title", text(tested ? "fg_dll_ok" : "fg_dll_untested"), {{text("opt_ok"), ui::Button::Close}}, nullptr);
}

Row choose() {
    return {.kind = Row::Open, .label = text("opt_fg_choose_dll"), .hint = text(!there() ? "fg_not_installed" : g_tested ? "fg_dll_tested_hint" : "fg_dll_untested_hint"), .act = [](int) {
                chooser::open(window(), text("opt_fg_choose_dll"), kDll, browse::Want::File, [](const std::vector<std::string>& files) { take(files[0]); },
                              {{"Steam", browse::home() / ".local/share/Steam/steamapps/common"}});
            }};
}

std::vector<Row> rows() {
    std::vector<Row> rows = {title("fg_title")};
    if (!there()) {
        rows.push_back({.kind = Row::Note, .label = text("fg_about")});
        rows.push_back(choose());
        return rows;
    }
    if (const std::string error = gfx::fg::last_error(); on() && !error.empty()) rows.push_back({.kind = Row::Note, .label = text("fg_error", {error})});
    if (!on()) rows.push_back({.kind = Row::Note, .label = text("fg_needs_rate")});
    std::vector<std::string> flows;
    for (int f : kFlows) flows.push_back(std::to_string(f) + "%");
    static const int kNetworks[] = {0, 1};
    for (Row r : {choice("opt_fg_network", "opt_fg_network_hint", "fg_quality", kNetworks, {text("fg_performance"), text("fg_quality")}, 0),
                  choice("opt_fg_flow", "opt_fg_flow_hint", "fg_flow", kFlows, flows, 50), toggle("opt_fg_ui", "opt_fg_ui_hint", "fg_ui_detection", true)}) {
        r.enabled = on();
        rows.push_back(std::move(r));
    }
    rows.push_back(choose());
    rows.push_back({.kind = Row::Delete, .label = text("opt_fg_remove_dll"), .values = {text("delete_save_go")}, .act = [](int) {
                        sure("opt_fg_remove_dll", text("opt_fg_remove_confirm"), "opt_fg_remove_dll", [] {
                            if (rate() > kRate) options::set("frame_rate", 0);
                            std::error_code e;
                            fs::remove(g_dll, e);
                            g_view.refill();
                        });
                    }});
    return rows;
}

}  // namespace

void use(const std::string& data) {
    g_dll = fs::path(data) / "lsfg" / "Lossless.dll";
    if (there()) gfx::fg::check_dll(g_dll.string(), &g_tested);
}

bool there() {
    std::error_code e;
    return fs::is_regular_file(g_dll, e);
}

int native_fps(int rate) { return rate >= kNative240 ? 240 : rate >= kNative180 ? 180 : rate >= kNative90 ? 90 : rate >= kNative120 ? 120 : rate >= kNative ? 60 : 30; }

int pictures(int rate) {
    const int times = rate % kNative;
    return native_fps(rate) * (times == 1 ? 2 : std::max(times > kRate ? times - kRate : times % kRate, 1));
}

int chosen() { return chosen(windows::refresh_rate()); }

int chosen(float hz) {
    int wanted = options::number("frame_rate", 0);
    if (native_fps(wanted) == 240) {
        if (hz * 1.1f >= 240) return wanted;
        wanted = kNative180;
    }
    if (const int fps = native_fps(wanted); fps % 90 == 0) {
        if (native_rate::even(fps, hz)) return wanted;
        if (native_rate::even(90, hz)) return kNative90;
        wanted = fps > 120 ? kNative120 : kNative;
    }
    if (wanted > kNative120 && hz * 1.1f >= 120 && hz * 1.1f < 240) return kNative120;
    if (wanted > kNative && hz * 1.1f < 120) return hz * 1.1f < 60 ? 0 : kNative;
    if (!native_rate::even(90, hz)) wanted = wanted == 3 ? 1 : wanted == kRate + 3 ? kRate + 2 : wanted;
    if (wanted != 1 && wanted != 3 && wanted != 4) return wanted;
    return hz < kSlowDisplay ? 0 : hz * 1.1f < 30 * wanted ? 1 : wanted;
}

int shown() {
    const int asked = options::number("frame_rate", 0);
    return std::ranges::any_of(windows::refresh_rates(), [&](float hz) { return chosen(hz) == asked; }) ? asked : chosen();
}

bool generated() { return on() || (rate() > 0 && rate() < kRate); }

void apply() {
    const int fps = windows::refresh_rate() * 1.1f < 60 ? 30 : native_fps(chosen());
    native_rate::set_rate(fps);
    // nearly as many pictures as refreshes: without VSync the two drift past each other and pictures show twice in bursts. Not on a slower display, which would hold the game back
    gfx::set_vsync_by_rate(fps >= 90 && windows::refresh_rate() >= fps * 0.998f);
    gfx::request_frame_generation(on(), g_dll.string().c_str(), options::number("fg_quality", 0), options::number("fg_flow", 50) / 100.0f, std::max(rate() - kRate, 2), options::number("fg_ui_detection", 1));
    gfx::request_builtin_frame_generation(rate() < kRate ? rate() : 0);
}

ui::Row row() {
    Row r = page("fg_title", text(!there() ? "fg_not_installed" : g_tested ? "fg_dll_tested_hint" : "fg_dll_untested_hint"), rows);
    r.indent = true;
    if (const int times = shown() % kNative - kRate; there()) r.values = {times <= 0 ? text("opt_off") : !gfx::fg::last_error().empty() ? text("fg_not_working") : "×" + std::to_string(times)};
    return r;
}

bool dropped(const std::vector<std::string>& files) {
    if (files.size() != 1 || g_view.asking() || SDL_strcasecmp(fs::path(files[0]).extension().string().c_str(), ".dll")) return false;
    take(files[0]);
    return true;
}

}  // namespace desktop::lossless
