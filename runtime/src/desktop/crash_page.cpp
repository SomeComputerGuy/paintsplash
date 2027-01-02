#include "crash_page.h"

#include <filesystem>

#include "../build_info.h"
#include "../ui/texts.h"
#include "file_check.h"
#include "game_log.h"
#include "options.h"
#include "profiles.h"

namespace desktop {
namespace {

constexpr const char *kSeen = "start_crash_seen", *kRunning = "start_running", *kFailed = "start_failed";
constexpr int kStop = 0;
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

int check_files(Stage& stage, const std::string& game) {
    FileCheck check(game);
    const int pressed = stage.ask(check.running(), [&](ui::Dialog& d) {
        d.text = check.running().text;
        return !check.finished();
    });
    return pressed == Stage::kClosed ? pressed : pressed == kStop ? Stage::kNothing : stage.ask(check.result());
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
    question.text = (log.empty() ? ui::text("crash_safe_mode") + ": " + ui::text("opt_safe_restart_hint") : ui::text("crash_text_report") + "\n\n" + ui::text("crash_text")) + "\n\n" + ui::text("crash_reset_text");
    question.buttons = {{ui::text("crash_start_game"), ui::Button::Main}, {ui::text("crash_safe_mode")}, {ui::text("crash_reset")}, {ui::text("opt_check_files")}, {ui::text("crash_github"), ui::Button::Normal, "crash_github.png"}, {ui::text("opt_quit"), ui::Button::Red}};
    question.cancel = -1;
    if (options::number(kFailed, 0) > 1) question.first = 2;
    for (;;) {
        const int chosen = stage.ask(question);
        if (chosen == Stage::kClosed || chosen == 5) return AfterCrash::Leave;
        if (chosen == 0) return AfterCrash::Start;
        if (chosen == 1) return AfterCrash::Safe;
        if (chosen == 2) {
            profiles::reset_picture();
            options::set(kFailed, "");
            return AfterCrash::Reset;
        }
        if (chosen == 3) {
            const int next = check_files(stage, game);
            if (next == Stage::kClosed) return AfterCrash::Leave;
            if (next == FileCheck::kImport) return AfterCrash::Import;
            question.first = 3;
        }
        if (chosen != 4) continue;
        const int next = stage.ask(game_log::show(game_log::collect()()));
        if (next == Stage::kClosed) return AfterCrash::Leave;
        if (next == 1) game_log::new_issue("Crash%20on%20" + std::string(SDL_GetPlatform()) + "%20(" + build::version() + ")");
        question.first = 4;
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
