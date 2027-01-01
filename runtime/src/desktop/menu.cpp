#include "menu.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <future>
#include <map>
#include <memory>
#include <mutex>

#include "../android/jni_bridge.h"
#include "../platform.h"
#include "../native_rate.h"
#include "../game_state.h"
#include "../input.h"
#include "../runtime.h"
#include "../savestate.h"
#include "../ui/assets.h"
#include "../ui/font.h"
#include "../ui/settings_view.h"
#include "../ui/texts.h"
#include "../vk/vk_window.h"
#include "../best_settings.h"
#include "best_menu.h"
#include "chooser.h"
#include "controls_menu.h"
#include "desktop.h"
#include "file_check.h"
#include "files_menu.h"
#include "folders_menu.h"
#include "last_session.h"
#include "level_page.h"
#include "lossless.h"
#include "manual.h"
#include "menu_painter.h"
#include "menu_audio.h"
#include "mods.h"
#include "mods_menu.h"
#include "options.h"
#include "overlay.h"
#include "places.h"
#include "profiles.h"
#include "rows.h"
#include "speaker_menu.h"
#include "update_menu.h"


int fs_save_failures();

namespace desktop::menu {

ui::SettingsView g_view;

namespace {

using Button = ui::Button;
namespace fs = std::filesystem;

constexpr int kFrame = 33, kStick = 20000, kRest = 8000, kPictureWidth = 336;
constexpr Uint64 kRepeatAfter = 400, kRepeatEvery = 110, kPictureLater = 1500;
constexpr int kMinutes[] = {0, 2, 5, 10}, kBloom[] = {0, 25, 50, 75, 100}, kAround[] = {70, 75, 80, 85, 90, 95, 100, 105, 110, 115, 120, 125, 130}, kSaturations[] = {0, 25, 50, 75, 90, 100, 110, 125, 150, 175, 200}, kShadows[] = {0, 1, 2}, kFsr[] = {0, 1}, kScales[] = {0, 50, 75, 100, 150, 200, 300, 400};
constexpr int kBoosts = 15, kModsTab = 5;
struct Language {
    const char *code, *name;
};
constexpr Language kLanguages[] = {{"en", "English"}, {"fr", "Français"}, {"de", "Deutsch"}, {"it", "Italiano"}, {"es", "Español"},
                                   {"ja", "日本語"}, {"ru", "Русский"}, {"nl", "Nederlands"}, {"pt", "Português"}};

std::vector<std::string> g_dropped;
std::string g_game, g_folder, g_languages;
std::function<void()> g_pending;  // what the settings say once they are open
std::future<std::shared_ptr<const ui::GameArt>> g_loading;
std::future<std::vector<ui::Peeker>> g_peekers;
std::shared_ptr<const ui::GameArt> g_art;
SDL_Window* g_window = nullptr;
MenuPainter g_painter;
std::map<std::string, std::shared_future<ui::ImagePtr>> g_pictures;
std::unique_ptr<FileCheck> g_check;
Wish g_wish = Wish::None;
bool g_world_map = false, g_wanted = false, g_leaving = false, g_mouse_down = false, g_pictures_open = false, g_saving_place = false, g_same_page = true, g_wide = false;
Uint64 g_drawn = 0, g_start = 0, g_repeat_at = 0, g_refill_at = 0, g_saving = 0;
ui::Input g_repeat{};
int g_axis = 0, g_tab = 0, g_result = 0, g_saving_slot = 0;

std::string slot_name(int slot) {
    return slot == ss::kBeforeSlot ? text("opt_before_slot") : slot == ss::kQuickSlot ? text("opt_quick_slot") : slot == ss::kLastSlot ? text("opt_last_slot") : slot > ss::kSlots ? text("opt_auto_slot", {std::to_string(slot - ss::kSlots)}) : text("opt_slot", {std::to_string(slot)});
}

std::string result_text(const ss::LastResult& r) {
    static const char* const names[] = {"", "state_saved", "state_loaded", "state_no_memory", "state_not_saved", "state_not_written", "state_not_loaded",
                                         "why_no_memory", "why_busy", "why_not_written"};
    const std::string s = text(names[(int)r.result], {slot_name(r.slot)});
    return r.result < ss::Result::UnkeptNoMemory ? s : text("state_not_kept", {s});
}

ui::ImagePtr slot_picture(const std::string& state) {
    std::error_code e;
    const fs::path file = fs::path(state).replace_extension("png");
    const auto time = fs::last_write_time(file, e);
    if (e) return nullptr;
    const std::string key = file.string() + "@" + std::to_string((long long)time.time_since_epoch().count());
    auto it = g_pictures.find(key);
    if (it == g_pictures.end()) {
        std::erase_if(g_pictures, [&](const auto& p) { return p.first.starts_with(file.string() + "@"); });
        it = g_pictures.emplace(key, std::async(std::launch::async, [file] { return ui::picture_file(file.string(), kPictureWidth); }).share()).first;
    }
    if (it->second.wait_for(std::chrono::seconds(0)) == std::future_status::ready) return it->second.get();
    g_pictures_open = true;
    return nullptr;
}

void save_state(int n) {
    g_saving = SDL_GetTicks();
    g_saving_slot = n;
    ask_titled(slot_name(n), text("state_saving"), {}, nullptr);
    ss::request_save(n);
}

Row slot(int n) {
    const ss::SlotInfo info = ss::slot_info(n);
    std::string about = !info.used ? text("opt_slot_empty") : info.area.empty() ? info.when : info.when + " · " + info.area;
    const bool loads = info.used && info.compatible;
    if (info.used && !loads) about = text(info.other_packs ? "opt_slot_packs" : "opt_slot_incompatible", {about});
    return {.kind = Row::Slot, .label = slot_name(n), .hint = about, .values = {text("opt_slot_save"), text("opt_slot_load")},
            .act = [n, used = info.used](int load) {
                if (load) {
                    ss::request_load(n);
                    g_leaving = true;
                } else if (!used) save_state(n);
                else ask_titled(slot_name(n), text("state_overwrite", {std::to_string(n)}), {{text("opt_cancel"), Button::Cancel}, {text("opt_slot_save"), Button::Main}}, [n](int i) {
                    if (i == 1) save_state(n);
                });
            },
            .picture = info.used ? slot_picture(info.path) : nullptr, .first = n <= ss::kSlots, .second = loads};
}

std::vector<Row> delete_states() {
    std::vector<Row> rows = {title("opt_delete_state")};
    for (int n = 1; n <= ss::kAllSlots; n++) {
        const ss::SlotInfo info = ss::slot_info(n);
        if (!info.used) continue;
        const std::string about = info.area.empty() ? info.when : info.when + " · " + info.area;
        rows.push_back({.kind = Row::Delete, .label = slot_name(n), .hint = about, .values = {text("delete_save_go")}, .act = [n, about](int) {
                            sure("delete_state_title", slot_name(n) + "\n" + about + "\n\n" + text("delete_state_text"), "delete_save_go", [n] {
                                if (!ss::delete_state(n)) tell_now(text("delete_state_failed"));
                                g_view.refill();
                            });
                        }});
    }
    if (rows.size() == 1) rows.push_back({.kind = Row::Note, .label = text("opt_slot_empty")});
    return rows;
}

std::vector<Row> states() {
    std::vector<Row> rows = {title("opt_page_states")};
    bool any = false;
    for (int n = 1; n <= ss::kAllSlots; n++) {
        const bool used = ss::slot_info(n).used;
        any |= used;
        if (n <= ss::kSlots || used) rows.push_back(slot(n));
    }
    if (any) rows.push_back({.kind = Row::Open, .label = text("opt_delete_state"), .act = [](int) { g_view.open(delete_states); }});
    return rows;
}

void leave_menu();

Row reset_settings() {
    return {.kind = Row::Delete, .label = text("opt_reset_settings"), .hint = text("opt_reset_settings_hint"), .values = {text("reset_settings_go")}, .act = [](int) {
                sure("reset_settings_title", text("reset_settings_text"), "reset_settings_go", [] {
                    options::clear();
                    g_wish = Wish::Restart;
                });
            }};
}

void reset_page(const ui::Rows& page) {
    std::map<std::string, int> done;
    for (;;) {  // the last one first: what belongs to an option stands below it and goes with it
        const std::vector<Row> rows = page();
        const auto next = std::find_if(rows.rbegin(), rows.rend(), [&](const Row& r) { return r.changed() && done[r.label] < 2; });
        if (next == rows.rend()) break;
        done[next->label]++;
        next->act(next->usual);
    }
    g_view.refill();
}

void ask_reset(const ui::Rows& page) {
    std::string names;
    for (const Row& r : page())
        if (r.changed()) names += "\n" + r.label;
    if (names.empty()) return tell_now(text("reset_page_none"), "opt_reset_page");
    sure("reset_page_title", text("reset_page_text") + "\n" + names, "reset_settings_go", [page] { reset_page(page); });
}

std::vector<Row> saves() {
    std::vector<Row> rows;
    if (windows::count() == 1 && (game_state::now() & game_state::kCanLeave))
        rows = {heading("opt_group_level"), {.kind = Row::Open, .label = text("opt_world_map"), .hint = text("opt_world_map_hint", {pad::button(controls::kPlus)}), .act = [](int) {
                    g_world_map = true;
                    leave_menu();
                }}};
    std::vector<Row> usual = {heading("opt_group_saving"), page("opt_page_states", "", states),
            choice("opt_auto_state", "opt_auto_state_hint", "auto_state", kMinutes, ui::text_list("auto_state_modes"), 0),
            toggle("opt_leave_state", "opt_leave_state_hint", "leave_state", false), files_menu::kept_saves(), files_menu::new_game(), files_menu::back_up(), files_menu::restore(), heading("opt_group_delete"),
            files_menu::delete_save()};
    rows.insert(rows.end(), usual.begin(), usual.end());
    return rows;
}

std::string scale_name(int percent, int lines) {
    if (!percent) return text("res_auto");
    const std::string view = std::to_string(lines * percent / 100) + "p";
    return percent == 100 ? text("res_original", {view}) : view;
}

Row resolution(const char* label, const char* option, int lines) {
    std::vector<std::string> names;
    for (int s : kScales) names.push_back(scale_name(s, lines));
    return choice(label, "opt_resolution_hint", option, kScales, std::move(names), 0);
}

std::vector<Row> resolutions() {
    Row dynamic = toggle("opt_dyn_res", "opt_dyn_res_hint", "dyn_res", false);
    dynamic.indent = true;
    if (!gfx::dynamic_resolution_possible()) {
        dynamic.hint = text("opt_dyn_res_none");
        dynamic.at = 0;
        dynamic.enabled = false;
    }
    const Row larger = choice("opt_enlarging", "opt_enlarging_hint", "fsr", kFsr, {text("opt_enlarging_usual"), "FSR 1"}, 0);
    // one picture is drawn at the TV picture's resolution
    if (!options::number("two_windows", windows::count() == 2)) return {title("opt_page_res"), resolution("opt_resolution", "res_scale", 720), dynamic, larger};
    return {title("opt_page_res"), heading("res_group_tv"), resolution("opt_resolution", "res_scale", 720), dynamic, heading("res_group_pad"), resolution("opt_resolution", "res_scale_drc", 480), heading("res_group_both"), larger};
}

constexpr int kHdrWhites[] = {0, 80, 100, 120, 150, 200, 250, 300, 400, 500};

Row hdr() {
    Row r = toggle("opt_hdr", "opt_hdr_hint", "hdr", false);
    const gfx::HdrOffer offer = windows::hdr_offer();
    if (offer != gfx::HdrOffer::Yes) {
        r.hint = text(offer == gfx::HdrOffer::NoDisplay ? "opt_hdr_no_display" : "opt_hdr_no_driver");
        r.enabled = r.at != 0;
    }
    r.act = [](int on) {
        options::set("hdr", on);
        g_view.refill();
        if ((on != 0) == gfx::hdr_running()) return;
        ask("opt_hdr", text("record_thread_restart"), {{text("gpu_driver_later"), Button::Normal}, {text("res_restart_now"), Button::Main}}, [](int i) {
            if (i == 1) g_wish = Wish::Restart;
        });
    };
    return r;
}

Row refilling(Row r) {
    r.act = [act = std::move(r.act)](int on) {
        act(on);
        g_view.refill();
    };
    return r;
}

// two settings, so that a profile and the search for the best settings can switch it off and on without forgetting which
Row edge_smoothing() {
    const auto place = [](bool on, bool smaa) { return !on ? 0 : smaa ? 2 : 1; };
    return {.kind = Row::Choice, .label = text("opt_edge_smoothing"), .hint = text("opt_edge_smoothing_hint"), .values = {text("opt_off"), text("opt_edge_smoothing_game"), "SMAA"},
            .at = place(options::saved("edge_smoothing", 1), options::saved("smaa", 0)),
            .act = [](int i) {
                options::set("smaa", i == 2);
                options::set("edge_smoothing", i != 0);
            },
            .usual = place(profiles::standard("edge_smoothing", 1), false)};
}

std::vector<Row> quality() {
    std::vector<std::string> bloom;
    for (int b : kBloom) bloom.push_back(b ? std::to_string(b) + "%" : text("opt_off"));
    std::vector<Row> rows = {title("opt_page_quality"), edge_smoothing(),
            toggle("opt_depth_of_field", "opt_depth_of_field_hint", "depth_of_field", true),
            choice("opt_bloom", "opt_bloom_hint", "bloom_strength", kBloom, bloom, 100),
            choice("opt_shadows", "opt_shadows_hint", "shadows", kShadows, {text("opt_off"), text("opt_shadows_near"), text("opt_shadows_all")}, 2),
            refilling(toggle("opt_sharp_shadows", gfx::sharp_shadows_left_out() ? "opt_sharp_shadows_memory" : "opt_sharp_shadows_hint", "sharp_shadows", false)), hdr(),
            toggle("opt_aniso", "opt_aniso_hint", "aniso", false), toggle("opt_fast_shaders", "opt_fast_shaders_hint", "fast_shaders", false)};
    if (options::saved("hdr", 0)) {
        std::vector<std::string> whites;
        for (int w : kHdrWhites) whites.push_back(w ? std::to_string(w) + " cd/m²" : text("res_auto"));
        const auto at = std::find_if(rows.begin(), rows.end(), [](const Row& r) { return r.label == text("opt_aniso"); });
        rows.insert(at, choice("opt_hdr_white", "opt_hdr_white_hint", "hdr_white", kHdrWhites, whites, 0));
    }
    return rows;
}

std::vector<Row> looks() {
    const auto percent = [](const auto& numbers) {
        std::vector<std::string> names;
        for (int n : numbers) names.push_back(std::to_string(n) + "%");
        return names;
    };
    std::vector<std::string> sharp = percent(kBloom);
    sharp[0] = text("opt_off");
    return {title("opt_page_looks"), choice("opt_sharpening", "opt_sharpening_hint", "sharpening", kBloom, sharp, 0),
            choice("opt_saturation", "opt_saturation_hint", "saturation", kSaturations, percent(kSaturations), 100),
            choice("opt_brightness", "opt_brightness_hint", "brightness", kAround, percent(kAround), 100),
            choice("opt_contrast", "opt_contrast_hint", "contrast", kAround, percent(kAround), 100),
            choice("opt_gamma", "opt_gamma_hint", "gamma", kAround, percent(kAround), 100)};
}

Row task_perf() {
    Row r = toggle("opt_cs_task_perf", "opt_cs_task_perf_hint", "cs_task_perf", true);
    r.act = [](int on) {
        options::set("cs_task_perf", on);
        if (!mods::states_lost()) return;
        ask("opt_cs_task_perf", text("cs_task_perf_ask"), {{text("opt_cancel"), Button::Cancel}, {text("opt_ok"), Button::Close}}, [on](int i) {
            if (i == 1) return;
            options::set("cs_task_perf", !on);
            g_view.refill();
        });
    };
    return r;
}

Row extra_thread() {
    Row r = toggle("opt_extra_thread", "opt_extra_thread_hint", "extra_thread", options::usual_extra_thread());
    r.act = [](int on) {
        options::set("extra_thread", on);
        const char* env = getenv("PAINTSPLASH_EXTRA_THREAD");
        if ((on != 0) == (env && atoi(env) != 0)) return;
        ask("opt_extra_thread", text("record_thread_restart"),
            {{text("gpu_driver_later"), Button::Normal}, {text("res_restart_now"), Button::Main}}, [](int i) {
                if (i == 1) g_wish = Wish::Restart;
            });
    };
    return r;
}

std::vector<Row> advanced() {
    Row vsync = toggle("opt_vsync", gfx::vsync_off_tears() ? "pc_vsync_off_hint" : "opt_vsync_hint", "vsync", gfx::vsync_usual());
    vsync.act = [](int on) { options::change({{"vsync", (on != 0) == gfx::vsync_usual() ? "" : std::to_string(on)}}); };  // the usual again: it may change with the frame rate
    if (lossless::generated()) {
        vsync.at = 1;
        vsync.enabled = false;
    }
    std::vector<Row> rows = {title("opt_page_advanced"), vsync, extra_thread(), task_perf(), toggle("opt_detailed_log", "opt_detailed_log_hint", "detailed_log", false), heading("opt_group_delete"),
            {.kind = Row::Delete, .label = text("opt_shaders"), .hint = text("opt_shaders_hint"), .values = {text("delete_save_go")}, .act = [](int) {
                 sure("opt_shaders", text("clear_shaders_text"), "clear_shaders_restart", [] {
                     options::set("forget_shaders", 1);
                     g_wish = Wish::Restart;
                 });
             }}};
    if (!gfx::vsync_matters()) rows.erase(rows.begin() + 1);
    return rows;
}

Row aspect() {
    constexpr int kExpand = 3;
    const int now = options::saved("tv_aspect", 0);
    std::vector<int> modes = {0, kExpand, 1, 2};
    std::vector<std::string> names = ui::text_list("aspect_modes");
    g_wide = windows::wide();
    if (g_wide && now != kExpand) {
        modes.erase(modes.begin() + 1);
        names.erase(names.begin() + 1);
    }
    const auto at = std::find(modes.begin(), modes.end(), now);
    return refilling({.kind = Row::Choice, .label = text(options::number("two_windows", windows::count() == 2) ? "opt_aspect_tv" : "opt_aspect"), .hint = text("opt_aspect_hint"),
                      .values = names, .at = at == modes.end() ? 0 : (int)(at - modes.begin()), .act = [modes](int i) { options::set("tv_aspect", modes[i]); },
                      .usual = (int)(std::find(modes.begin(), modes.end(), profiles::standard("tv_aspect", 0)) - modes.begin())});
}

struct Rate {
    const char* name;
    int value, base, times;
};
constexpr int kNative = lossless::kNative, kNative120 = lossless::kNative120, kLossless = lossless::kRate;
constexpr Rate kRates[] = {{"fps_native", 0, 30, 1}, {"fps_builtin", 1, 30, 2}, {"fps_native", kNative, 60, 1}, {"fps_native", lossless::kNative90, 90, 1}, {"fps_builtin", 3, 30, 3}, {"fps_builtin", 4, 30, 4}, {"fps_builtin", kNative + 1, 60, 2}, {"fps_native", kNative120, 120, 1}, {"fps_native", lossless::kNative180, 180, 1}, {"fps_native", lossless::kNative240, 240, 1}, {"fps_builtin", kNative120 + 1, 120, 2},
                           {"fps_lossless", kLossless + 2, 30, 2}, {"fps_lossless", kLossless + 3, 30, 3}, {"fps_lossless", kLossless + 4, 30, 4}, {"fps_lossless", kNative + kLossless + 2, 60, 2},
                           {"fps_lossless", kNative120 + kLossless + 2, 120, 2}};
std::string rate_name(const Rate& r) { return text(r.name, {std::to_string(r.base * r.times), std::to_string(r.times), std::to_string(r.base)}); }
std::string rate_name() {
    const Rate* r = std::ranges::find(kRates, lossless::chosen(), &Rate::value);
    return rate_name(r == std::end(kRates) ? kRates[0] : *r);
}

std::vector<Row> graphics() {
    std::vector<int> rates;
    std::vector<std::string> names;
    const std::vector<float> hz = windows::refresh_rates();
    const auto too_slow = [&](const Rate& r, float at) { return r.value == 1 ? at < lossless::kSlowDisplay : r.value && (r.base * r.times % 90 ? r.base * r.times > at * 1.1f : !native_rate::even(r.base * r.times, at)); };
    for (const Rate& r : kRates) {
        const bool dll = r.value % kNative > kLossless;
        if (dll && !lossless::there()) continue;
        if (std::ranges::all_of(hz, [&](float at) { return too_slow(r, at); })) continue;
        rates.push_back(r.value);
        names.push_back(rate_name(r));
    }
    const auto at = std::find(rates.begin(), rates.end(), lossless::shown());
    Row rate{.kind = Row::Choice, .label = text("opt_interp"), .hint = text("opt_interp_hint"), .values = names, .at = at == rates.end() ? 0 : (int)(at - rates.begin()),
             .act = [rates](int i) { options::set("frame_rate", rates[i]); }};
    if (const auto usual = std::find(rates.begin(), rates.end(), profiles::standard("frame_rate", 0)); usual != rates.end()) rate.usual = (int)(usual - rates.begin());
    Row two = refilling(toggle("pc_two_windows", "pc_two_windows_hint", "two_windows", windows::count() == 2));
    two.hint = text("pc_two_windows_hint", {second_window_key()});
    two.usual = 0;
    const Row profile{.kind = Row::Choice, .label = text("opt_profile"), .hint = text("opt_profile_hint"), .values = profiles::names(), .at = profiles::chosen(), .act = profiles::choose};
    Row resolution_page = page("opt_page_res", text("opt_page_res_hint"), resolutions);
    resolution_page.values = {scale_name(options::saved("res_scale", 0), 720)};
    std::vector<Row> rows = {heading("opt_group_picture"), profile, best_menu::row(), best_menu::hint_row(), resolution_page,
            aspect(),
            rate, lossless::row(), page("opt_page_quality", text("opt_page_quality_hint"), quality), page("opt_page_looks", text("opt_page_looks_hint"), looks),
            overlay::row(), heading("opt_page_screen"),
            {.kind = Row::Toggle, .label = text("pc_fullscreen"), .hint = fullscreen_key(), .values = on_off(), .at = windows::fullscreen(), .act = [](int on) { windows::set_fullscreen(on); }, .usual = 0},
            toggle("pc_match_display", "pc_match_display_hint", "match_display", false), two};
    if (options::number("two_windows", windows::count() == 2)) rows.push_back(toggle("opt_level_map", "pc_level_map_hint", "level_map", true));
    rows.push_back(heading("opt_group_more"));
    rows.push_back(page("opt_page_advanced", text(gfx::vsync_matters() ? "opt_page_advanced_hint" : "pc_page_advanced_hint"), advanced));
    return rows;
}

void start_check() {
    if (g_check) return;
    g_check = std::make_unique<FileCheck>(g_game);
    g_view.ask(g_check->running(), [](int) { g_check->stop(); });
}

void show_check() {
    if (!g_check) return;
    if (!g_check->finished()) {
        if (g_view.asking() && !g_check->stopped()) g_view.say(g_check->running());
        return;
    }
    const std::unique_ptr<FileCheck> check = std::move(g_check);
    if (check->stopped()) return;
    g_view.dismiss();
    g_view.ask(check->result(), [](int i) {
        if (i != FileCheck::kImport) return;
        if (places::later("import_game")) g_wish = Wish::Restart;
        else tell_now(text("backup_failed", {text("files_not_written")}));
    });
}

Row safe_mode() {
    const bool on = options::is_plain();
    return {.kind = Row::Open, .label = text(on ? "opt_normal_restart" : "opt_safe_restart"), .hint = text(on ? "opt_normal_restart_hint" : "opt_safe_restart_hint"), .act = [on](int) {
                ask(on ? "opt_normal_restart" : "crash_safe_mode", text(on ? "opt_normal_restart_hint" : "opt_safe_restart_hint") + "\n\n" + text("safe_restart_text"),
                    {{text("opt_cancel"), Button::Cancel}, {text("res_restart_now"), Button::Main}}, [on](int i) {
                        if (i == 1) g_wish = on ? Wish::Restart : Wish::Plain;
                    });
            }};
}

void restart_from_here() {
    if (!options::number("leave_state", 0)) {
        g_wish = Wish::Restart;
        return;
    }
    ask_titled(text("opt_restart"), text("quit_saving"), {}, nullptr);
    windows::keep_answering(last_session::leave);
    g_saving_place = true;
}

void watch_place() {
    if (!g_saving_place || ss::leave_outcome() == ss::Result::None) return;
    g_saving_place = false;
    const ss::Result outcome = ss::leave_outcome();
    if (outcome == ss::Result::Saved) {
        g_wish = Wish::Restart;
        return;
    }
    const std::string why = outcome == ss::Result::NotWritten ? text("place_not_saved") : result_text({outcome, ss::kLastSlot});
    ask("opt_restart", why + "\n\n" + text("restart_text"), {{text("opt_cancel"), Button::Cancel}, {text("res_restart_now"), Button::Main}}, [](int i) {
        if (i == 1) g_wish = Wish::Restart;
        else last_session::stay();
    });
}

Row restart() {
    return {.kind = Row::Open, .label = text("opt_restart"), .hint = text("opt_restart_hint"), .act = [](int) {
                ask("opt_restart", text("opt_restart_hint") + (options::number("leave_state", 0) ? "" : "\n\n" + text("restart_text")),
                    {{text("opt_cancel"), Button::Cancel}, {text("res_restart_now"), Button::Main}}, [](int i) {
                        if (i == 1) restart_from_here();
                    });
            }};
}

Row volume(const char* key, const char* label, const char* hint) {
    const int at = std::clamp(options::number(key, 100), 0, 100);
    return {.kind = Row::Slider, .label = text(label), .hint = text(hint), .values = {text("opt_volume_percent", {std::to_string(at)})}, .at = at, .act = [key](int to) { options::set(key, to); }, .usual = 100};
}

std::vector<Row> sound() {
    std::vector<std::string> boosts = {text("opt_off")};
    for (int i = 1; i <= kBoosts; i++) boosts.push_back(text("opt_audio_boost_db", {std::to_string(i)}));
    Row boost{.kind = Row::Choice, .label = text("opt_audio_boost"), .hint = text("opt_audio_boost_hint"), .values = boosts,
              .at = std::clamp(options::number("audio_boost_db", 0), 0, kBoosts), .act = [](int i) { options::set("audio_boost_db", i); }, .wrap = false, .usual = 0};
    return {heading("opt_group_volume"), volume("music_volume", "opt_music_volume", "opt_music_volume_hint"),
            volume("effects_volume", "opt_effects_volume", "opt_effects_volume_hint"),
            volume("background_volume", "opt_background_volume", "opt_background_volume_hint"),
            volume("gamepad_volume", "opt_gamepad_volume", "opt_gamepad_volume_hint"), boost,
            heading("opt_group_speakers"), toggle("opt_surround", "opt_surround_hint", "surround_sound", false), speaker_menu::row()};
}

std::vector<Row> game() {
    std::vector<const Language*> offered;
    for (const Language& l : kLanguages)
        if (g_languages.find(l.code) != std::string::npos) offered.push_back(&l);
    Row language{.kind = Row::Choice, .label = text("opt_language"), .hint = text("opt_language_hint")};
    const std::string now = options::word("language", getenv("PAINTSPLASH_LANGUAGE") ? getenv("PAINTSPLASH_LANGUAGE") : "en");
    for (const Language* l : offered) {
        if (now == l->code) language.at = (int)language.values.size();
        language.values.push_back(l->name);
    }
    language.act = [offered](int i) { options::set("language", offered[i]->code); };
    language.enabled = offered.size() > 1;
    std::vector<Row> rows = {heading("opt_group_text"), language, heading("opt_group_files"),
            {.kind = Row::Open, .label = text("opt_check_files"), .hint = text("opt_check_files_hint"), .act = [](int) { start_check(); }}, folders_menu::row(), heading("opt_group_trouble"), safe_mode(), reset_settings(), heading("opt_group_delete"),
            files_menu::remove_game()};
    if (!options::is_plain())  // in safe mode "Restart normally" is this button
        rows.insert(std::find_if(rows.begin(), rows.end(), [](const Row& r) { return r.label == text("opt_safe_restart"); }), restart());
    const std::vector<Row> updates = update_menu::rows();
    rows.insert(std::find_if(rows.begin(), rows.end(), [](const Row& r) { return r.label == text("opt_group_trouble"); }), updates.begin(), updates.end());
    return rows;
}

void leave_menu() {
    const char* now = getenv("PAINTSPLASH_LANGUAGE");
    if (now && options::word("language", now) != now)
        return ask("opt_language", text("language_restart"), {{text("gpu_driver_later"), Button::Normal}, {text("res_restart_now"), Button::Main}}, [](int i) {
            if (i == 1) g_wish = Wish::Restart;
            else g_leaving = true;
        });
    if (mods_menu::ask_restart([] { g_leaving = true; })) return;
    g_leaving = true;
}

void show(bool bare = false) {
    overlay::hide();
    g_window = windows::lend();
    ss::set_pause(ss::kPauseMenu, true);
    pad::hold(true);
    g_view.tabs = {{text("opt_saves"), with_reset(saves)}, {text("opt_graphics"), with_reset(graphics)}, {text("opt_group_sound"), with_reset(sound)},
                   {text("opt_controls"), with_reset(controls_menu::rows)}, {text("opt_game"), with_reset(game)}, {text("opt_mods"), with_reset(mods_menu::rows)}};
    g_view.quit = text("opt_quit");
    g_view.back = text("opt_back");
    g_view.on_close = leave_menu;
    g_view.on_sound = menu_audio::play;
    g_view.on_quit = [] { sure("opt_quit", text("quit_confirm"), "opt_quit", [] { g_wish = Wish::Quit; }); };
    g_view.on_info = [] { g_view.ask(about(), nullptr); };
    g_view.music_on = menu_audio::menu_music_on();
    g_view.on_music = menu_audio::has_music(g_game) ? std::function<void()>([] {
        menu_audio::toggle_menu_music();
        g_view.music_on = menu_audio::menu_music_on();
    }) : nullptr;
    g_view.bare = bare;
    g_view.start(g_tab);
    g_start = SDL_GetTicks();
    g_axis = 0;
    g_repeat_at = g_refill_at = 0;
    g_result = ss::last_result().serial;
    g_leaving = g_mouse_down = g_world_map = false;
    if (bare) return;
    menu_audio::play(ui::Sound::Open);
    menu_audio::music(true);
}

void draw() {
    int w = 0, h = 0;
    SDL_GetWindowSizeInPixels(g_window, &w, &h);
    if (w <= 0 || h <= 0) return;
    auto page = std::make_shared<ui::Canvas>();
    page->begin((float)w, (float)h);
    g_view.draw(*page, *g_art, (SDL_GetTicks() - g_start) / 1000.0f);
    g_painter.show(std::move(page));
}

void handle(ui::Input key) {
    const size_t depth = g_view.depth();
    const bool asking = g_view.asking();
    g_view.input(key);
    g_same_page = g_view.depth() == depth && g_view.asking() == asking && !g_view.unseen();
}

void press(ui::Input key, bool repeats) {
    handle(key);
    g_repeat = key;
    g_repeat_at = repeats && g_same_page ? SDL_GetTicks() + kRepeatAfter : 0;
}

int key_way(SDL_Scancode key) {
    using ui::Input;
    switch (key) {
    case SDL_SCANCODE_LEFT: return (int)Input::Left;
    case SDL_SCANCODE_RIGHT: return (int)Input::Right;
    case SDL_SCANCODE_UP: return (int)Input::Up;
    case SDL_SCANCODE_DOWN: return (int)Input::Down;
    case SDL_SCANCODE_PAGEUP: return (int)Input::PreviousTab;
    case SDL_SCANCODE_PAGEDOWN: return (int)Input::NextTab;
    case SDL_SCANCODE_RETURN:
    case SDL_SCANCODE_KP_ENTER:
    case SDL_SCANCODE_SPACE: return (int)Input::Ok;
    case SDL_SCANCODE_ESCAPE:
    case SDL_SCANCODE_BACKSPACE: return (int)Input::Back;
    default: break;
    }
    static constexpr struct {
        int slot;
        Input way;
    } kWays[] = {{0, Input::Ok}, {1, Input::Back}, {4, Input::PreviousTab}, {5, Input::NextTab}, {controls::kLeftLeft, Input::Left}, {controls::kLeftRight, Input::Right},
                 {controls::kLeftUp, Input::Up}, {controls::kLeftDown, Input::Down}};
    const int slot = controls::keys().slot_of(key);
    for (const auto& w : kWays)
        if (w.slot == slot) return (int)w.way;
    return -1;
}

void load_unkept(const ss::LastResult& r) {
    ask("act_load_state", result_text(r), {{text("opt_cancel"), Button::Cancel}, {text("load_anyway"), Button::Normal}}, [slot = r.slot](int i) {
        if (i != 1) return;
        ss::request_load(slot);
        g_leaving = true;
    }, 0);
}

void watch_results() {
    static int told = 0;
    if (const int failed = fs_save_failures(); std::exchange(told, failed) != failed) tell(text("game_not_saved"));
    ss::LastResult r = ss::last_result();
    if (g_saving) {
        const Uint64 passed = SDL_GetTicks() - g_saving;
        if (passed < (r.serial == g_result ? 30000 : 700)) return;
        if (r.serial == g_result) r = {ss::Result::NotSaved, g_saving_slot, r.serial};
        g_saving = 0;
        if (r.result == ss::Result::Saved) ask_titled(slot_name(r.slot), result_text(r), {{text("opt_ok"), Button::Close}}, nullptr);
    } else if (r.serial == g_result) return;
    g_result = r.serial;
    if (!is_open() && r.slot == ss::kQuickSlot && (r.result == ss::Result::Loaded || r.result == ss::Result::Saved)) overlay::say(result_text(r));
    if (r.result == ss::Result::Loaded) return;
    if (r.result >= ss::Result::UnkeptNoMemory) when_open([r] { load_unkept(r); });
    else if (r.result != ss::Result::Saved) tell(result_text(r));
    if (!is_open()) return;
    g_view.refill();
    g_refill_at = SDL_GetTicks() + kPictureLater;
}

}  // namespace

void prepare(const std::string& game, const std::string& folder, const std::string& languages) {
    g_game = game;
    g_folder = folder;
    g_languages = languages;
    best_menu::use_names(scale_name, rate_name);
    srand((unsigned)SDL_GetTicksNS());
    menu_audio::prepare(game);
    g_loading = std::async(std::launch::async, [game, folder] {
        platform::set_thread_name("menu art");
        platform::set_background_priority(platform::thread_id(), true);
        return ui::load_game_art(game, folder, true);
    });
    g_peekers = std::async(std::launch::async, [game, folder] {
        platform::set_thread_name("menu figures");
        platform::set_background_priority(platform::thread_id(), true);
        return ui::load_peekers(game, folder + "-figures");
    });
}

void open() { g_wanted = !is_open(); }

ui::Rows with_reset(ui::Rows page) {
    return [page = std::move(page)] {
        std::vector<Row> rows = page();
        if (std::none_of(rows.begin(), rows.end(), [](const Row& r) { return r.usual >= 0; })) return rows;
        const auto data = std::find_if(rows.begin(), rows.end(), [](const Row& r) { return r.kind == Row::Heading && r.label == text("opt_group_delete"); });
        rows.insert(data, Row{.kind = Row::Delete, .label = text("opt_reset_page"), .hint = text("opt_reset_page_hint"), .values = {text("reset_settings_go")}, .act = [page](int) { ask_reset(page); }});
        return rows;
    };
}

void when_open(std::function<void()> say) {
    if (is_open()) return say();
    g_pending = std::move(say);
    g_wanted = true;
}

void tell(const std::string& words) {
    when_open([words] { tell_now(words); });
}

bool is_open() { return g_window != nullptr; }

SDL_Window* window() { return g_window; }

void want(Wish wish) { g_wish = wish; }

Wish event(const SDL_Event& e) {
    if (controls_menu::event(e)) return g_wish;
    const auto point = [&](float x, float y, bool down) {
        const float density = SDL_GetWindowPixelDensity(g_window);
        g_view.pointer(x * density, y * density, down, std::exchange(g_mouse_down, down));
    };
    const SDL_WindowID own = SDL_GetWindowID(g_window);
    switch (e.type) {
    case SDL_EVENT_MOUSE_MOTION:
        if (e.motion.windowID == own) point(e.motion.x, e.motion.y, g_mouse_down);
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
        if (e.button.windowID == own && e.button.button == SDL_BUTTON_LEFT) point(e.button.x, e.button.y, e.button.down);
        break;
    case SDL_EVENT_DROP_FILE:
        if (e.drop.windowID == own) g_dropped.push_back(e.drop.data);
        break;
    case SDL_EVENT_DROP_COMPLETE:
        if (g_dropped.empty()) break;
        if (places::out_of_reach(g_dropped[0])) tell_now(text("pc_out_of_reach", {g_dropped[0]}));
        else if (g_view.tab() == kModsTab) mods_menu::dropped(g_dropped);
        else if (!lossless::dropped(g_dropped)) files_menu::dropped(g_dropped);
        g_dropped.clear();
        break;
    case SDL_EVENT_MOUSE_WHEEL: g_view.wheel(e.wheel.y); break;
    case SDL_EVENT_KEY_DOWN:
        if ((e.key.mod & SDL_KMOD_ALT) || (e.key.repeat && !g_same_page)) break;
        if (const int way = key_way(e.key.scancode); way >= 0 && !(e.key.repeat && (way == (int)ui::Input::Ok || way == (int)ui::Input::Back))) handle((ui::Input)way);
        break;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        switch (e.gbutton.button) {
        case SDL_GAMEPAD_BUTTON_DPAD_LEFT: press(ui::Input::Left, true); break;
        case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: press(ui::Input::Right, true); break;
        case SDL_GAMEPAD_BUTTON_DPAD_UP: press(ui::Input::Up, true); break;
        case SDL_GAMEPAD_BUTTON_DPAD_DOWN: press(ui::Input::Down, true); break;
        case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: press(ui::Input::PreviousTab, false); break;
        case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: press(ui::Input::NextTab, false); break;
        default: {
            const controls::ButtonMap map = pad::map_of(e.gbutton.which);
            const bool ours = chooser::ours();
            const controls::ListButtons on = controls::list_buttons(pad::about(e.gbutton.which));
            if (ours ? e.gbutton.button == on.choose : controls::selects(map, e.gbutton.button)) press(ui::Input::Ok, false);
            else if (ours ? e.gbutton.button == on.back : controls::goes_back(map, e.gbutton.button)) press(ui::Input::Back, false);
            else if ((e.gbutton.button == map.code[controls::kPlus] || e.gbutton.button == SDL_GAMEPAD_BUTTON_GUIDE) && !g_view.asking()) leave_menu();
            break;
        }
        }
        break;
    case SDL_EVENT_GAMEPAD_BUTTON_UP: g_repeat_at = 0; break;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION: {
        if ((e.gaxis.axis != SDL_GAMEPAD_AXIS_LEFTX && e.gaxis.axis != SDL_GAMEPAD_AXIS_LEFTY) || controls_menu::sticks_shown()) break;
        const int side = e.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTX ? 1 : 2;
        if (abs(e.gaxis.value) < kRest && g_axis == side) {
            g_axis = 0;
            g_repeat_at = 0;
        } else if (abs(e.gaxis.value) > kStick && !g_axis) {
            g_axis = side;
            press(side == 1 ? (e.gaxis.value > 0 ? ui::Input::Right : ui::Input::Left) : e.gaxis.value > 0 ? ui::Input::Down : ui::Input::Up, true);
        }
        break;
    }
    default: break;
    }
    return g_wish;
}

Wish tick() {
    if (!g_art && g_loading.valid() && g_loading.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        g_art = g_loading.get();
        ui::use_game_fonts(g_folder);
        const char* language = getenv("PAINTSPLASH_LANGUAGE");
        level_page::start(g_game, g_folder + "-levels", language ? language : "en", g_art);
    }
    if (g_peekers.valid() && g_peekers.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        g_view.peekers = g_peekers.get();
        g_view.peek();
    }
    if (!is_open()) {
        watch_results();
        if (!g_art || !windows::shown() || ss::start_hold_state() != 0) return g_wish;
        if (g_wanted) {
            g_wanted = false;
            show(g_pending != nullptr);
            if (is_open() && g_pending) std::exchange(g_pending, nullptr)();
        } else if (controls::Pad pad; pad::take_new(pad)) {
            show(true);
            if (is_open()) controls_menu::offer(pad, [] { g_leaving = true; });
        } else if (const SDL_JoystickID id = pad::take_unknown()) {
            show(true);
            if (is_open()) controls_menu::offer_lesson(id, [] { g_leaving = true; });
        }
        return g_wish;
    }
    const Uint64 now = SDL_GetTicks();
    if (g_repeat_at && now >= g_repeat_at) {
        handle(g_repeat);
        g_repeat_at = g_same_page ? now + kRepeatEvery : 0;
    }
    const bool unseen = g_view.unseen();
    watch_results();
    watch_place();
    show_check();
    controls_menu::tick();
    files_menu::tick();
    update_menu::tick();
    best_menu::tick();
    speaker_menu::tick();
    const bool opened = !unseen && g_view.unseen();
    if (opened) {
        g_same_page = false;
        g_repeat_at = 0;
    }
    if (g_view.bare && !g_view.asking()) g_leaving = true;
    if (g_pictures_open && std::all_of(g_pictures.begin(), g_pictures.end(), [](const auto& p) { return p.second.wait_for(std::chrono::seconds(0)) == std::future_status::ready; })) {
        g_pictures_open = false;
        g_view.refill();
    }
    if (g_wide != windows::wide()) {
        g_wide = !g_wide;
        g_view.refill();
    }
    if (g_refill_at && now >= g_refill_at) {
        g_refill_at = 0;
        g_view.refill();
    }
    if (g_leaving) close();
    else if (!opened && g_wish == Wish::None && g_painter.taken() && now - g_drawn >= kFrame) {
        g_drawn = now;
        if (!(SDL_GetWindowFlags(g_window) & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_OCCLUDED | SDL_WINDOW_HIDDEN))) draw();
    }
    return g_wish;
}

void close(bool back_to_game) {
    if (!is_open()) return;
    g_check.reset();
    g_tab = g_view.tab();
    g_leaving = false;
    g_saving = 0;
    controls_menu::reset();
    files_menu::reset();
    update_menu::reset();
    best_menu::reset();
    speaker_menu::reset();
    g_dropped.clear();
    g_window = nullptr;
    if (!g_view.bare) menu_audio::play(ui::Sound::Close);
    menu_audio::music(false);
    if (!back_to_game) return best_settings::stop();
    g_painter.show(nullptr);
    windows::take_back();
    windows::set_count(options::number("two_windows", windows::count() == 2) ? 2 : 1);
    pad::hold(false);
    ss::set_pause(ss::kPauseMenu, false);
    if (std::exchange(g_world_map, false)) pad::tap(input::kPlus);
}

}  // namespace desktop::menu

void jni::open_manual(const std::string& link) {
    constexpr std::string_view kLink = ":manual:";
    if (!link.starts_with(kLink)) return;
    auto* page = new std::string(link.substr(kLink.size()));
    const auto show = [](void* p) {
        const std::unique_ptr<std::string> page((std::string*)p);
        const std::string address = desktop::manual::open(*page);
        desktop::menu::tell(!address.empty() && SDL_OpenURL(address.c_str()) ? ui::text("pc_manual", {address}) : ui::text("manual_missing"));
    };
    if (!SDL_RunOnMainThread(show, page, false)) delete page;
}
