// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <algorithm>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

#include "../deep_thread.h"
#include "../platform.h"

namespace gfx {

class CompileWorkers {
public:
    void start(unsigned threads) {
        for (unsigned i = 0; i < threads; i++) pthread_detach(platform::deep_thread([this] { run(false); }));
        for (unsigned i = 0; i < threads; i++) pthread_detach(platform::deep_thread([this] { run(true); }));
    }
    void more(unsigned threads) {
        for (unsigned i = 0; i < threads; i++) pthread_detach(platform::deep_thread([this] { run(false); }));
    }
    void push(std::function<void()> fn, const void* what, bool urgent, bool inOrder) {
        std::lock_guard<std::mutex> lk(m_);
        if (!urgent) background_.push_back({std::move(fn), what});
        else if (inOrder) urgent_.push_back({std::move(fn), what});
        else urgent_.push_front({std::move(fn), what});
        (urgent ? urgentCv_ : backgroundCv_).notify_one();
    }
    void needed_now(const void* what) {
        std::lock_guard<std::mutex> lk(m_);
        auto queued = std::find_if(background_.begin(), background_.end(), [&](const Job& j) { return j.what == what; });
        if (queued != background_.end()) {
            urgent_.push_front(std::move(*queued));
            background_.erase(queued);
            urgentCv_.notify_one();
            return;
        }
        for (Running* r : running_)
            if (r->what == what && !r->raised) {
                r->raised = true;
                platform::set_background_priority(r->thread, false);
            }
    }

private:
    struct Job {
        std::function<void()> fn;
        const void* what;
    };
    struct Running {
        int thread;
        const void* what = nullptr;
        bool raised = false;
    };
    void run(bool background) {
        platform::set_thread_name(background ? "shader ahead" : "shader compile");
        Running self{platform::thread_id()};
        platform::set_background_priority(self.thread, background);
        std::deque<Job>& jobs = background ? background_ : urgent_;
        std::condition_variable& cv = background ? backgroundCv_ : urgentCv_;
        std::unique_lock<std::mutex> lk(m_);
        if (background) running_.push_back(&self);
        for (;;) {
            cv.wait(lk, [&] { return !jobs.empty(); });
            Job job = std::move(jobs.front());
            jobs.pop_front();
            self.what = job.what;
            lk.unlock();
            job.fn();
            job.fn = nullptr;
            lk.lock();
            self.what = nullptr;
            if (std::exchange(self.raised, false)) platform::set_background_priority(self.thread, true);
        }
    }
    std::mutex m_;
    std::condition_variable urgentCv_, backgroundCv_;
    std::deque<Job> urgent_, background_;
    std::vector<Running*> running_;
};

}
