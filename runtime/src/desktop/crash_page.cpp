#include "crash_page.h"

#include <filesystem>

#include "../build_info.h"
#include "../ui/texts.h"
#include "options.h"

namespace desktop {
namespace {

constexpr const char* kSeen = "start_crash_seen";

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

AfterCrash ask_after_crash(Stage& stage, const windows::Options& options, const std::string& logs) {
    const std::string log = newest_log(logs);
    if (log.empty() || (!stage.is_open() && !stage.open(options))) return AfterCrash::Start;
    ui::SetupPage page;
    page.title = ui::text("crash_title");
    page.text = ui::text("pc_crash_text", {log});
    page.buttons = {{ui::text("crash_start_game"), ui::Button::Main}, {ui::text("crash_safe_mode")}, {ui::text("crash_github")}};
    for (;;) {
        const int chosen = stage.ask(page);
        if (chosen == Stage::kClosed) return AfterCrash::Leave;
        if (chosen == 0) return AfterCrash::Start;
        if (chosen == 1) return AfterCrash::Safe;
        if (chosen != 2) continue;
        const std::string address = "https://github.com/SomeComputerGuy/paintsplash/issues/new?title=Crash%20on%20" + std::string(SDL_GetPlatform()) + "%20(" + build::version() + ")";
        SDL_OpenURL(address.c_str());
        page.first = 2;
    }
}

}  // namespace desktop
