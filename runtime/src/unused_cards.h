#pragma once
#include <cstdint>
#include <string>

namespace unused_cards {
inline constexpr bool kOnByDefault = false;

std::string patch();
void enable(bool on);
bool was_in_deck(uint32_t number);  // while the deck is written after a battle; counts each card once
}
