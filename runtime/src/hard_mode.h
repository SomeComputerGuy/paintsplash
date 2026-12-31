#pragma once
#include <cstdint>
#include <string>
#include <string_view>

struct Cpu;

// challenges of our own for the enemies and Mario's HP, and the cheat that is their opposite
namespace hard_mode {
std::string patch();
bool set_option(std::string_view name, int value);
void on_swap();
bool cannot_be_blocked(uint32_t attack, uint32_t target);
double damage(uint32_t attacker, uint32_t target, double amount);
uint32_t text(uint32_t layout);
void battle_ends(Cpu* c);
}
