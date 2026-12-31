#pragma once
#include <atomic>
#include <chrono>
#include <cstdint>

struct Cpu;
namespace input { struct PadState; }

namespace fast_scene {
extern const char* const kPatch;
inline std::atomic<bool> g_races{false}, g_stopped{false}, g_between{false};
inline std::atomic<int> g_unshown{0};  // battle speed: steps before each shown one
inline bool races() { return g_races.load(std::memory_order_relaxed) && !g_stopped.load(std::memory_order_relaxed); }  // held button: as fast as the device can, silent
inline bool on() { return races() || g_unshown.load(std::memory_order_relaxed); }  // each step has its full length, whatever the clock says
inline bool hurries() { return races() && !g_between.load(std::memory_order_relaxed); }
void set_battle_speed(int times);
bool runs();
bool hints();
bool film_hints();
bool ends_film();
void stop();
void read(input::PadState& pad);
void on_swap(Cpu* c);
void wait_for_sound(std::chrono::steady_clock::time_point latest);
}
