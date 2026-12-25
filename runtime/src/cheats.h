#pragma once
#include <cstdint>
#include <string>

namespace cheats {
std::string patch();
void enable(bool on);
void keep_coins(bool on);
void keep_paint(bool on);
void free_shop(bool on);
int shop_price(uint32_t item);
void multiply_scraps(int times);
void paint_cards(bool on);
void paint_real_things(bool on);
void fill_by_hearts(bool on);
void fill_by_mushrooms(bool on);
void keep_hp(bool on);
bool paints_cards();
void keep_kamek_away(bool on);
void free_spin(bool on);
void win_first_strikes(bool on);
void keep_cards(bool on);
bool keeps_cards();
void perfect_attacks(bool on);
bool attacks_are_perfect();
void perfect_blocks(bool on);
void on_swap();
}
