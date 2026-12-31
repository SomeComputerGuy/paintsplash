#pragma once
#include <cstdint>

struct Cpu;

namespace game_functions {
constexpr const char* kReplaced =
    "0274A510\n02379C08\n0237B3D8\n0236420C\n"
    "0267FD70\n0267FA34\n026806C0\n"
    "0259D500\n0259D674\n"
    "0269BC08\n0269C92C\n0269BF24\n0269BD08\n0269C994\n023B824C\n"
    "026A70A8\n026A7570\n"
    "0274C924\n023B66FC\n026AAB50\n0259FBF0\n"
    "021EAA98\n0269A260\n";
}

extern "C" {
uint32_t hook_0274A510(Cpu* c);
uint32_t hook_02379C08(Cpu* c);
uint32_t hook_0237B3D8(Cpu* c);
uint32_t hook_0236420C(Cpu* c);
uint32_t hook_0267FD70(Cpu* c);
uint32_t hook_0267FA34(Cpu* c);
uint32_t hook_026806C0(Cpu* c);
uint32_t hook_0259D500(Cpu* c);
uint32_t hook_0259D674(Cpu* c);
uint32_t hook_0269BC08(Cpu* c);
uint32_t hook_0269C92C(Cpu* c);
uint32_t hook_0269BF24(Cpu* c);
uint32_t hook_0269BD08(Cpu* c);
uint32_t hook_0269C994(Cpu* c);
uint32_t hook_023B824C(Cpu* c);
uint32_t hook_026A70A8(Cpu* c);
uint32_t hook_026A7570(Cpu* c);
uint32_t hook_0274C924(Cpu* c);
uint32_t hook_023B66FC(Cpu* c);
uint32_t hook_026AAB50(Cpu* c);
uint32_t hook_0259FBF0(Cpu* c);
uint32_t hook_021EAA98(Cpu* c);
uint32_t hook_0269A260(Cpu* c);
}
