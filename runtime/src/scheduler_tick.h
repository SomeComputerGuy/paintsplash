// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <atomic>
#include <chrono>
#include <cstdint>
#include <condition_variable>
#include <mutex>

namespace threads {
class SchedulerTick {
    std::mutex mutex;
    std::condition_variable cv;
    std::atomic<unsigned> ready{0};
    std::atomic<bool> still{false};
    uint64_t generation = 0;
public:
    bool has_ready_contender() const { return ready.load() != 0; }
    void ready_delta(int delta) {
        if (ready.fetch_add(delta) == 0 && delta > 0) notify();
    }
    void set_still(bool on) {
        still.store(on);
        notify();
    }
    void notify() {
        { std::lock_guard<std::mutex> lock(mutex); ++generation; }
        cv.notify_one();
    }
    bool wait_idle(bool timed_stats = false) {
        if (ready.load()) return false;
        std::unique_lock<std::mutex> lock(mutex);
        if (ready.load()) return false;
        auto before = generation;
        if (still.load() || !timed_stats) cv.wait(lock, [&] { return ready.load() || generation != before; });
        else cv.wait_for(lock, std::chrono::milliseconds(100), [&] { return ready.load() || generation != before; });
        return true;
    }
};
}
