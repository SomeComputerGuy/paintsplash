#pragma once
#include <atomic>
#include <cstdint>
#include <string>

namespace real60 {

std::string patch();
inline std::atomic<bool> wanted{false};
inline bool on() { return wanted.load(std::memory_order_relaxed); }
inline std::atomic<bool> slow{false}, failed{false};
inline void set(bool on) {
    if (on) failed = false;
    wanted.store(on, std::memory_order_relaxed);
}
inline bool full() { return on() && !slow.load(std::memory_order_relaxed); }
inline int pictures(int at30) { return full() ? 2 * at30 : at30; }

class Pace {
public:
    bool step(float ticks, int counted);
    bool given_up() const { return short_ >= kTries; }

private:
    static constexpr int kTries = 3;
    int late_ = 0, short_ = 0;
    float lost_ = 0, held_ = 0, rest_ = 0, wait_ = 0;
    bool slow_ = false;
};

}
