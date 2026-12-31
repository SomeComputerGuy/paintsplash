#pragma once
#include <cstdint>
#include <string>

namespace card_shuffle {
constexpr int kNumbers = 10000;
std::string patch();
void enable(bool on);
void set_number(int number);
void new_game(uint32_t flags);
void save_loaded();
int of_this_game();  // its number + 1, 0: not shuffled, -1: no game yet
}
