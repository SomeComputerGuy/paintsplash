#include "slow_play.h"

#include <algorithm>
#include <chrono>
#include <cmath>

#include "game_state.h"
#include "native_rate.h"
#include "runtime.h"

namespace slow_play {

bool on_swap(uint32_t state) {
    using namespace game_state;
    using Clock = std::chrono::steady_clock;
    using Seconds = std::chrono::duration<double>;
    constexpr uint32_t kPlay = kPlaying | kReady, kNoPlay = kTitle | kMenu | kFading | kFastScene | kFastHint | kFilm;
    constexpr double kWindow = 10, kMostDropped = 0.25;  // seconds; of the pictures in them
    static Clock::time_point last, from, until;
    static int dropped = 0;
    static bool offered = false;
    if ((state & kPlay) != kPlay || (state & kNoPlay)) {
        last = until = {};
        return false;
    }
    const Clock::time_point now = Clock::now();
    if (offered) return now < until;
    const int rate = native_rate::pictures(30);
    if (last == Clock::time_point{} || Seconds(now - from).count() >= kWindow) from = now, dropped = 0;
    // a single stall counts little, however long it is
    if (last != Clock::time_point{}) dropped += (int)std::clamp(std::round(Seconds(now - last).count() * rate) - 1, 0.0, 3.0);
    last = now;
    if (dropped <= rate * kWindow * kMostDropped) return false;
    LOG("[slow] %d pictures dropped in %.1f s, %d a second wanted", dropped, Seconds(now - from).count(), rate);
    offered = true;
    until = now + std::chrono::seconds(12);
    return true;
}

}  // namespace slow_play
