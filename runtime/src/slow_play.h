// Calm play that misses the chosen frame rate for a while because of the graphics settings: the menus then offer "Find the best settings".
#pragma once
#include <cstdint>

namespace slow_play {

bool on_swap(uint32_t state);  // true while the offer stands

}  // namespace slow_play
