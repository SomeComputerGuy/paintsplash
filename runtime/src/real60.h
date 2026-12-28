#pragma once
#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace real60 {

std::string patch();
std::vector<uint32_t> called();  // functions of the game that we call ourselves: the recompiler must keep them, also when our patch replaces their only call
inline std::atomic<bool> wanted{false};
inline bool on() { return wanted.load(std::memory_order_relaxed); }
inline void set(bool on) { wanted.store(on, std::memory_order_relaxed); }
int take_step();
inline int pictures(int at30) { return on() ? 2 * at30 : at30; }

}
