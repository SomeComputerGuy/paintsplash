#pragma once
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

namespace native_rate {

std::string patch();
std::vector<uint32_t> called();  // functions of the game that we call ourselves: the recompiler must keep them, also when our patch replaces their only call
inline std::atomic<int> wanted_parts{1};
inline int rate_to_parts(int fps) { return fps >= 240 ? 8 : fps >= 180 ? 6 : fps >= 120 ? 4 : fps >= 90 ? 3 : fps >= 60 ? 2 : 1; }
// Native 90 and 180 only where every picture stands equally long
inline bool even(int fps, float hz) {
    const int n = (int)(hz / fps + 0.5f);
    return n > 0 && std::abs(hz - n * fps) <= 0.02f * hz;
}
inline int env_parts() {
    static const int p = [] {
        const char* e = std::getenv("PAINTSPLASH_NATIVE_FPS");
        return e && *e ? rate_to_parts(std::atoi(e)) : 0;
    }();
    return p;
}
inline int parts() {
    const int e = env_parts();
    return e ? e : wanted_parts.load(std::memory_order_relaxed);
}
inline bool on() { return parts() > 1; }
inline void set_rate(int fps) { wanted_parts.store(rate_to_parts(fps), std::memory_order_relaxed); }
constexpr int kStepParts = 24;
int take_step();  // how long the picture just made is, in 24ths of a whole step
float share();  // of a whole step of Native 30: what the step of the game just done was long
bool behind();  // battle speed: another step has to follow before the next picture is shown
inline int pictures(int at30) { return parts() * at30; }

}
