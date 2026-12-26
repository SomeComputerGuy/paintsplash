#pragma once
#include <cstdint>

struct Cpu;

namespace game_functions {
constexpr const char* kReplaced =
    "0274A510\n"
    "0267FD70\n0267FA34\n026806C0\n";
}

extern "C" {
uint32_t hook_0274A510(Cpu* c);
uint32_t hook_0267FD70(Cpu* c);
uint32_t hook_0267FA34(Cpu* c);
uint32_t hook_026806C0(Cpu* c);
}
