#pragma once
#include <cstdint>

namespace game_menu {
extern const char* const kPatch;

bool toggle();
uint32_t select();
void set_easy(bool on);
}
