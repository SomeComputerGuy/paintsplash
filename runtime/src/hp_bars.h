#pragma once
#include <string>

struct Cpu;

namespace hp_bars {
std::string patch();
void enable(bool on);
void battle_ends(Cpu* c);
}
