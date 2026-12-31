#pragma once
#include <cstdint>
#include <string>
#include <string_view>

namespace cheats {
std::string patch();
void set_option(std::string_view name, int value);
int shop_price(uint32_t item);
bool enabled();
bool level_can_be_left(uint32_t field);
bool paints_cards();
bool keeps_cards();
bool keeps_hp();
bool keeps_coins();
bool keeps_paint();
bool disables_kamek();
bool replicas_are_real();
bool things_unlimited();
bool spin_gives_things();
bool attacks_are_perfect();
uint32_t mario_unit();
uint32_t item_table_addr();
bool is_unpainted_of(uint32_t painted_id, uint32_t* plain_id_out);
void on_swap();
}
