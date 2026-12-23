#include "settings_button.h"

#include <chrono>

#include "drc_lists.h"
#include "drc_screen.h"
#include "game_state.h"
#include "release.h"
#include "runtime.h"

namespace settings_button {
namespace {
using namespace game_state;
constexpr double kHold = 0.4;
constexpr uint32_t kMapFree = 4, kMapMenu = 5, kMapEnter = 8, kMapLeave = 9;
const release::Data kScenes{0x100B5ED0};

bool ok(uint32_t p) { return p >= mem::kMem2Start && p <= mem::kMem2End - 0x400 && !(p & 3); }

uint32_t follow(uint32_t p, uint32_t at) { return ok(p) ? ld32(p + at) : 0; }

Seen read(uint32_t state) {
    Seen s{.scene = scene(), .state = state, .otherCamera = drc_screen::other_now() || drc_lists::open()};
    if (s.scene == 'C') s.map = follow(follow(follow(follow(follow(ld32(kScenes), 0x4C), 0x48), 0x10), 0x48), 4);
    return s;
}
}

char scene() {
    const uint32_t name = follow(follow(ld32(kScenes), 0x44), 0);
    return name >= 0x10000000 && name < mem::kMem2End - 0x40 ? (char)ld8(name) : 0;
}

bool Rule::step(const Seen& s, double now) {
    const bool map = s.scene == 'C', level = s.scene == 'D', menu = s.state & kMenu;
    const bool changed = s.scene != scene_;
    scene_ = s.scene;
    const bool hide = changed || !(map || level) || (s.state & (kBattle | kCutout)) || (map && (s.map == kMapEnter || s.map == kMapLeave)) || (level && !menu && s.otherCamera);
    if (hide) {
        since_ = -1;
        return on_ = false;
    }
    const bool show = menu || (map ? s.map == kMapFree || s.map == kMapMenu : (s.state & kReady) != 0);
    if (!show) since_ = -1;
    else if (since_ < 0) since_ = now;
    else if (now - since_ >= kHold) on_ = true;
    return on_;
}

bool on_swap(uint32_t state) {
    static Rule rule;
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    return rule.step(read(state), std::chrono::duration<double>(now).count());
}
}
