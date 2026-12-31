#include "slow_play.h"

#include <chrono>

#include "game_state.h"
#include "real60.h"
#include "runtime.h"
#include "vk/vk_window.h"

namespace slow_play {

bool on_swap(uint32_t state) {
    using namespace game_state;
    using Clock = std::chrono::steady_clock;
    constexpr uint32_t kPlay = kPlaying | kReady, kNoPlay = kTitle | kMenu | kFading | kFastScene | kFastHint | kFilm;
    constexpr int kMinute = 60;
    constexpr double kFarBelow = 0.75;
    static Clock::time_point next, until;
    static int slow = 0;  // seconds in a row; stays at a minute, so there is one offer
    if ((state & kPlay) != kPlay || (state & kNoPlay)) {
        until = {};
        return false;
    }
    const Clock::time_point now = Clock::now();
    if (slow == kMinute || now < next) return now < until;
    next = now + std::chrono::seconds(1);
    const gfx::Play p = gfx::last_play();
    if (!p.current) return false;
    slow = p.steady < real60::pictures(30) * kFarBelow ? slow + 1 : 0;
    if (slow < kMinute) return false;
    LOG("[slow] a minute below %.0f %% of %d pictures a second", kFarBelow * 100, real60::pictures(30));
    until = now + std::chrono::seconds(12);
    return true;
}

}  // namespace slow_play
