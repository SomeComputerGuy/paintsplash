// More than a quarter of the pictures dropped within ten seconds of play: the menus then offer "Find the best settings", once per start.
#pragma once
#include <cstdint>

namespace slow_play {

bool on_swap(uint32_t state);  // true while the offer stands

}  // namespace slow_play
