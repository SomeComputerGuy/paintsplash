#pragma once
#include <cstdint>
#include <string>

struct Cpu;

namespace game_menu {
extern const char* const kPatch;

bool toggle();
uint32_t select();
void set_easy(bool on);
enum class Input { Touch, Pad, Keys };
void used(Input input, const std::string& key = "");
std::u16string sign();
void update(Cpu* c);
}
