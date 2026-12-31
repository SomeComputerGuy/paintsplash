// Calm play that stays far below the chosen frame rate although the game's own thread is fast enough: the menus then offer "Find the best settings".
#pragma once
#include <cstdint>

namespace slow_play {

bool on_swap(uint32_t state);  // true while the offer stands
void shown();       // the player sees the offer: the only one until the program ends
void start_over();  // the slow seconds so far no longer count

}  // namespace slow_play
