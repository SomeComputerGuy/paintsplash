#include "slow_play.h"

#include <algorithm>
#include <atomic>
#include <chrono>

#include "game_state.h"
#include "real60.h"
#include "runtime.h"
#include "vk/vk_window.h"

namespace slow_play {
namespace {
using Clock = std::chrono::steady_clock;
using namespace game_state;

// Seconds of calm play. In the first ones of a session the game's pages and effects still come from the disk and the compiler.
constexpr int kFirst = 180, kLate = 60, kRecovers = 2, kOffer = 12;
constexpr double kFarBelow = 0.75;  // of the wanted pictures
constexpr uint32_t kCalm = kPlaying | kReady;
constexpr uint32_t kNotCalm = kTitle | kMenu | kBattle | kCutout | kFading | kLooking | kCardsLeaving | kFastScene | kFastHint | kFilm;

std::atomic<bool> g_shown{false}, g_again{false};
}  // namespace

bool on_swap(uint32_t state) {
    static Clock::time_point next, until;
    static int played = 0, late = 0;
    static unsigned setup = 0;
    const Clock::time_point now = Clock::now();
    if (g_again.exchange(false)) late = 0, until = {};
    if ((state & kCalm) != kCalm || (state & kNotCalm)) {
        until = {};
        return false;
    }
    if (now < next) return now < until;
    next = now + std::chrono::seconds(1);
    const gfx::Play p = gfx::last_play();
    if (std::exchange(setup, p.setup) != p.setup) late = 0, until = {};
    if (!p.current) return now < until;
    played++;
    if (gfx::prepares_effects()) return now < until;
    const double wanted = real60::pictures(30);
    // with a processor that is too slow, lighter graphics would not help (best_search.h)
    const bool missed = p.steady < wanted * kFarBelow && p.game_ms <= 1000 / wanted;
    late = missed ? late + 1 : std::max(0, late - kRecovers);
    if (late >= kLate && played >= kFirst && !g_shown) {
        LOG("[slow] %.1f of %.0f pictures a second, the game's thread %.1f ms a picture", p.steady, wanted, p.game_ms);
        late = 0;
        until = now + std::chrono::seconds(kOffer);
    }
    return now < until;
}

void shown() { g_shown = true; }
void start_over() { g_again = true; }

}  // namespace slow_play
