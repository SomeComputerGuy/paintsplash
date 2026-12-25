#include "crash_page.h"

#include <filesystem>

#include "../build_info.h"
#include "../ui/texts.h"
#include "options.h"

namespace desktop {
namespace {

constexpr const char *kSeen = "start_crash_seen", *kRunning = "start_running", *kFailed = "start_failed";
constexpr Uint64 kRunsFine = 20000;
Uint64 g_shown = 0;

std::string newest_log(const std::string& folder) {
    std::string newest = options::word(kSeen), found;
    std::error_code e;
    for (std::filesystem::directory_iterator it(folder, e), end; !e && it != end; it.increment(e)) {
        const std::string name = it->path().filename().string();
        if (!name.starts_with("paintsplash_") || !name.ends_with(".log") || name <= newest) continue;
        newest = name;
        found = it->path().string();
    }
    if (!found.empty()) options::set(kSeen, newest);
    return found;
}

}  // namespace

AfterCrash ask_after_crash(Stage& stage, const windows::Options& options, const std::string& game, const std::string& logs) {
    const std::string log = newest_log(logs);
    const bool cut_off = options::number(kRunning, 0) != 0;
    if (cut_off) {
        options::set(kRunning, "");
        options::set(kFailed, options::number(kFailed, 0) + 1);
    }
    if (log.empty() && !cut_off) return AfterCrash::Start;
    stage.use_look(game);
    if (!stage.is_open() && !stage.open(options)) return AfterCrash::Start;
    ui::Dialog question;
    question.title = ui::text("crash_title");
    question.text = (log.empty() ? ui::text("crash_safe_mode") + ": " + ui::text("opt_safe_restart_hint") : ui::text("pc_crash_text", {log})) + "\n\n" + ui::text("crash_reset_text");
    question.buttons = {{ui::text("crash_start_game"), ui::Button::Main}, {ui::text("crash_safe_mode")}, {ui::text("crash_reset")}, {ui::text("crash_github"), ui::Button::Normal, "crash_github.png"}};
    question.cancel = -1;
    if (options::number(kFailed, 0) > 1) question.first = 2;
    for (;;) {
        const int chosen = stage.ask(question);
        if (chosen == Stage::kClosed) return AfterCrash::Leave;
        if (chosen == 0) return AfterCrash::Start;
        if (chosen == 1) return AfterCrash::Safe;
        if (chosen == 2) {
            for (const char* name : {"res_scale", "res_scale_drc", "dyn_res", "frame_rate", "fg_quality", "fg_flow"}) options::forget(name);
            options::set(kFailed, "");
            return AfterCrash::Reset;
        }
        if (chosen != 3) continue;
        const std::string address = "https://github.com/SomeComputerGuy/paintsplash/issues/new?title=Crash%20on%20" + std::string(SDL_GetPlatform()) + "%20(" + build::version() + ")";
        SDL_OpenURL(address.c_str());
        question.first = 3;
    }
}

void start_begins() { options::set(kRunning, 1); }

void start_goes_on(bool shown) {
    if (!shown || !options::number(kRunning, 0)) return;
    if (!g_shown) g_shown = SDL_GetTicks();
    if (SDL_GetTicks() - g_shown > kRunsFine) start_over();
}

void start_over() {
    if (options::number(kRunning, 0)) options::set(kRunning, "");
    if (!options::is_plain() && options::number(kFailed, 0)) options::set(kFailed, "");
}

}  // namespace desktop
