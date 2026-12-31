#include "last_session.h"

#include <SDL3/SDL.h>
#include <sys/stat.h>

#include <ctime>
#include <filesystem>
#include <utility>

#include "../runtime.h"
#include "../savestate.h"
#include "../state_save_mark.h"
#include "../ui/texts.h"
#include "menu.h"
#include "options.h"

namespace desktop::last_session {
namespace {

constexpr Uint64 kRunsFine = 20000;

bool g_waiting = false, g_left = false;
int64_t g_progress = 0;
uint64_t g_key = 0;
Uint64 g_loaded = 0;

// folders too: a save brought in keeps the times of its files
int64_t newest_file(const std::string& folder) {
    int64_t newest = 0;
    std::error_code e;
    for (std::filesystem::recursive_directory_iterator it(folder, e), end; !e && it != end; it.increment(e)) {
        struct stat st{};
        if (!stat(it->path().string().c_str(), &st)) newest = std::max<int64_t>(newest, st.st_mtime);
    }
    return newest;
}

int newest_state(ss::SlotInfo& found) {
    int slot = 0;
    for (int n = 1; n <= ss::kAllSlots; n++) {
        const ss::SlotInfo s = ss::slot_info(n);
        if (!s.used || s.created <= 0 || n == ss::kBeforeSlot) continue;
        const bool known = s.save_key && g_key;
        if (known ? s.save_key != g_key : s.created < g_progress || s.created > time(nullptr)) continue;
        if (slot && (s.order > 0 && found.order > 0 ? s.order < found.order : s.created < found.created)) continue;
        slot = n;
        found = s;
    }
    return g_progress && found.created <= time(nullptr) ? slot : 0;
}

}  // namespace

void prepare(const std::string& save) {
    if (!options::number("leave_state", 0)) return;
    g_progress = newest_file(save);
    g_key = ss::save_key(save);
    g_waiting = true;
    ss::set_start_hold(true);
}

void tick() {
    if (g_loaded && SDL_GetTicks() - g_loaded > kRunsFine) {
        g_loaded = 0;
        options::set("start_trying", "");
    }
    if (!g_waiting || ss::start_hold_state() != 2) return;
    g_waiting = false;
    ss::SlotInfo state;
    const int slot = newest_state(state);
    const std::string made = std::to_string(state.created);
    if (slot && made != options::word("start_skip")) {
        const bool crashed = made == options::word("start_trying");
        if (!crashed && state.compatible) {
            options::set("start_trying", made);
            g_loaded = SDL_GetTicks();
            LOG("[boot] going on from state %d", slot);
            return ss::request_load(slot);
        }
        if (crashed) options::set("start_skip", made);
        menu::tell(ui::text("start_last_unusable"));
    }
    ss::set_start_hold(false);
}

void leave() {
    if (std::exchange(g_left, true)) return;
    if (g_loaded) options::set("start_trying", "");
    if (options::number("leave_state", 0)) ss::save_on_leave();
}

void stay() { g_left = false; }

}  // namespace desktop::last_session
