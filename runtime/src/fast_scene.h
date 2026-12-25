#pragma once
#include <atomic>
#include <chrono>
#include <cstdint>

struct Cpu;
namespace input { struct PadState; }

namespace fast_scene {
extern const char* const kPatch;
inline std::atomic<bool> g_on{false}, g_wanted{false}, g_between{false};
inline bool on() { return g_on.load(std::memory_order_relaxed) && g_wanted.load(std::memory_order_relaxed); }
inline bool hurries() { return on() && !g_between.load(std::memory_order_relaxed); }
bool armed();
bool offered();
void start();
void stop();
bool stop_by_player();
void read(input::PadState& pad);
void on_swap(Cpu* c);
void wait_for_sound(std::chrono::steady_clock::time_point latest);
}
