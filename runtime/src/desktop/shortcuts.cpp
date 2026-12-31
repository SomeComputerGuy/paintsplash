#include "shortcuts.h"

#include "../audio_out.h"
#include "../savestate.h"
#include "../ui/texts.h"
#include "controls.h"
#include "desktop.h"
#include "menu_audio.h"
#include "options.h"
#include "overlay.h"

namespace desktop::shortcuts {

using ui::text;

void run(int slot) {
    static bool silent = false;
    if (!windows::shown() || ss::start_hold_state()) return;
    switch (slot) {
    case controls::kSaveState: ss::request_save(ss::kQuickSlot); break;
    case controls::kLoadState:
        if (ss::slot_info(ss::kQuickSlot).used) ss::request_load(ss::kQuickSlot, nullptr, true);
        else overlay::say(text("opt_quick_slot") + ": " + text("opt_slot_empty"));
        break;
    case controls::kMute:
        silent = !silent;
        audio::set_muted(silent);
        menu_audio::set_muted(silent);
        overlay::say(text(silent ? "sound_off" : "sound_on"));
        break;
    case controls::kPerf: options::set("perf_hud", !options::number("perf_hud", 0)); break;
    case controls::kFullscreen: windows::set_fullscreen(!windows::fullscreen()); break;
    case controls::kSecondWindow: windows::switch_second(); break;
    default: break;
    }
}

}  // namespace desktop::shortcuts
