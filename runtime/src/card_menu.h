#pragma once
#include <string>

struct Cpu;

namespace card_menu {
std::string patch();
void enable_fast(bool on);
int unseen_steps(Cpu* c);
}
