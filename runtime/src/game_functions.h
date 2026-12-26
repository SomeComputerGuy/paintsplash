#pragma once
#include <cstdint>

struct Cpu;

namespace game_functions {
constexpr const char* kReplaced =
    "0274A510\n";
}

extern "C" {
uint32_t hook_0274A510(Cpu* c);
}
