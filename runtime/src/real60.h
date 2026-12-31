#pragma once
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

namespace real60 {

std::string patch();
std::vector<uint32_t> called();  // functions of the game that we call ourselves: the recompiler must keep them, also when our patch replaces their only call
inline std::atomic<int> wanted_parts{1};
inline int rate_to_parts(int fps) { return fps >= 240 ? 8 : fps >= 120 ? 4 : fps >= 60 ? 2 : 1; }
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
inline void set_parts(int p) { wanted_parts.store(p >= 8 ? 8 : p >= 4 ? 4 : p >= 2 ? 2 : 1, std::memory_order_relaxed); }
inline void set_rate(int fps) { set_parts(rate_to_parts(fps)); }
int take_step();
float share();  // of a whole step of Native 30: what the step of the game just done was long
bool behind();  // battle speed: another step has to follow before the next picture is shown
inline int pictures(int at30) { return parts() * at30; }

}
