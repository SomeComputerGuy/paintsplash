#pragma once
#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <mutex>
#include <thread>

namespace gfx {

class SlowPipelines {
public:
    bool on() const { return on_.load(std::memory_order_relaxed); }
    float average() const { return average_.load(std::memory_order_relaxed); }
    bool add(float ms) {
        if (ms < kNewMs) return false;
        std::lock_guard<std::mutex> lk(m_);
        count_++;
        average_ = average_ + (std::min(ms, kMostMs) - average_) / (float)std::min(count_, kWindow);
        if (on_ || forced_ >= 0 || count_ < kWindow || average_ < kSlowMs) return false;
        on_ = true;
        return true;
    }

private:
    static constexpr float kNewMs = 2.0f, kSlowMs = 20.0f, kMostMs = 60.0f;
    static constexpr int kWindow = 16;
    std::mutex m_;
    int count_ = 0;
    const int forced_ = getenv("PAINTSPLASH_SLOW_PIPELINES") ? atoi(getenv("PAINTSPLASH_SLOW_PIPELINES")) : -1;
    std::atomic<float> average_{0.0f};
#ifdef __ANDROID__
    static bool few_cores() { return std::thread::hardware_concurrency() <= 4; }
#else
    static bool few_cores() { return false; }
#endif
    std::atomic<bool> on_{forced_ > 0 || (forced_ < 0 && few_cores())};
};
inline SlowPipelines g_slow_pipelines;

}
