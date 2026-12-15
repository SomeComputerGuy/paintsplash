// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>
#include <utility>

namespace gfx {
class BackgroundCheckpoint {
    std::mutex mutex_;
    std::condition_variable wake_;
    std::condition_variable idle_;
    std::thread worker_;
    std::function<void()> work_;
    bool pending_ = false, stopped_ = false, running_ = false;
    void run() {
        std::unique_lock lock(mutex_);
        for (;;) {
            wake_.wait(lock, [&] { return pending_ || stopped_; });
            if (!pending_) return;
            pending_ = false;
            running_ = true;
            lock.unlock();
            try { work_(); } catch (...) {
            }
            lock.lock();
            running_ = false;
            idle_.notify_all();
        }
    }

public:
    explicit BackgroundCheckpoint(std::function<void()> callback) : work_(std::move(callback)) {}
    ~BackgroundCheckpoint() { stop(); }
    BackgroundCheckpoint(const BackgroundCheckpoint&) = delete;
    BackgroundCheckpoint& operator=(const BackgroundCheckpoint&) = delete;
    void request() {
        std::lock_guard lock(mutex_);
        if (stopped_) return;
        if (!worker_.joinable()) worker_ = std::thread([this] { run(); });
        pending_ = true;
        running_ = true;
        wake_.notify_one();
    }
    void wait_idle() {
        std::unique_lock lock(mutex_);
        idle_.wait(lock, [&] { return !pending_ && !running_; });
    }
    void stop() {
        {
            std::lock_guard lock(mutex_);
            stopped_ = true;
        }
        wake_.notify_one();
        if (worker_.joinable()) worker_.join();
    }
};
}
