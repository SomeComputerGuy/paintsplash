#pragma once
#include <cstdint>
#include <string>

struct Cpu;

namespace card_piles {
inline constexpr bool kOnByDefault = false;

std::string patch();
void enable(bool on);
uint32_t text(uint32_t layout);  // what the tag of a pile says, 0: not one of ours
void battle_ends(Cpu* c);
}
