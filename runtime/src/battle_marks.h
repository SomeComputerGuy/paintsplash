#pragma once
#include <cstdint>
#include <string>

struct Cpu;

namespace battle_marks {
extern const char* const kPatch;

void set(const std::string& names);
void update(Cpu* c, bool buttons_used);
}
