// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <atomic>
#include <chrono>
#include <cstdint>

#include "platform.h"

namespace frame_log {
inline std::atomic<int64_t> g_draw_done{0}, g_vsync{0}, g_scan{0}, g_finished{0}, g_gpu{0}, g_display{0}, g_window{0}, g_commands{0};
inline std::atomic<int64_t> g_gpu_all{0};  // as g_gpu, for the GPU's clock in the log (desktop/gpu_clock.cpp)
inline std::atomic<uint64_t> g_spins{0}, g_sleeps{0};

class Timed {
    std::atomic<int64_t>* sum;
    std::chrono::steady_clock::time_point began;
public:
    explicit Timed(std::atomic<int64_t>& to) : sum(platform::detailed_log() ? &to : nullptr) {
        if (sum) began = std::chrono::steady_clock::now();
    }
    ~Timed() {
        if (sum) *sum += std::chrono::nanoseconds(std::chrono::steady_clock::now() - began).count();
    }
    Timed(const Timed&) = delete;
    Timed& operator=(const Timed&) = delete;
};

void report(double frames);
}
