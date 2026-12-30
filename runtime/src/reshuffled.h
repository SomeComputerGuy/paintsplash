#pragma once
#include <cstdint>
#include <string>
#include <string_view>

struct Cpu;

namespace reshuffled {
std::string patch();
void set_option(std::string_view name, int value);
void on_swap();
bool hide_painted_in_shop(uint32_t shop_offer);
bool unpaints_cards();
bool roshambo_no_coins();
bool roshambo_free_entry(Cpu* c);
}
