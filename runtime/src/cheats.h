#pragma once
#include <string>

namespace cheats {
std::string patch();
void enable(bool on);
void keep_coins(bool on);
void paint_cards(bool on);
bool paints_cards();
void on_swap();
}
