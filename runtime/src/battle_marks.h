#pragma once
#include <cstdint>

struct Cpu;

namespace battle_marks {
extern const char* const kPatch;

void update(Cpu* c, bool buttons_used);
}
