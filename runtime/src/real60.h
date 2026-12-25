#pragma once
#include <atomic>
#include <cstdint>
#include <string>

namespace real60 {

std::string patch();
inline std::atomic<bool> wanted{false};
inline bool on() { return wanted.load(std::memory_order_relaxed); }
inline void set(bool on) { wanted.store(on, std::memory_order_relaxed); }
int take_step();
inline int pictures(int at30) { return on() ? 2 * at30 : at30; }

}
