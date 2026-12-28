#pragma once
#include <cstdint>
#include <string>
#include <string_view>

namespace cheats {
std::string patch();
void set_option(std::string_view name, int value);
int shop_price(uint32_t item);
bool paints_cards();
bool keeps_cards();
bool replicas_are_real();
bool things_unlimited();
bool spin_gives_things();
bool attacks_are_perfect();
void on_swap();
}
