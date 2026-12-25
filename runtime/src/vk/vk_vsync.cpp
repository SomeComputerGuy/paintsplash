#include "vk_vsync.h"

#include <android/choreographer.h>
#include <android/looper.h>
#include <dlfcn.h>

#include <algorithm>
#include <atomic>
#include <mutex>
#include <thread>

#include "fg_pace.h"
#include "platform.h"
#include "runtime.h"

namespace gfx::refresh_clock {
namespace {

using PostVsync = void (*)(AChoreographer*, void (*)(const AChoreographerFrameCallbackData*, void*), void*);
using PreferredTimeline = size_t (*)(const AChoreographerFrameCallbackData*);
using TimelineTime = int64_t (*)(const AChoreographerFrameCallbackData*, size_t);

constexpr uint32_t kEveryMs = 100;

std::mutex g_mutex;
Clock g_clock;
std::atomic<bool> g_want{false};
std::atomic<ALooper*> g_looper{nullptr};
bool g_posted = false, g_seen = false;
int g_learn = 0;
int64_t g_last_frame = 0, g_measured = 0;
PostVsync g_post_vsync = nullptr;
PreferredTimeline g_preferred = nullptr;
TimelineTime g_expected = nullptr, g_deadline = nullptr;
FgTypical<61> g_took;

void post(AChoreographer* c, uint32_t delayMs);

void tick(int64_t frameTime) {
    const int64_t d = frameTime - g_last_frame;
    if (g_last_frame && g_learn > 0 && d > 2'000'000 && d < 100'000'000) g_measured = g_measured ? std::min(g_measured, d) : d;
    g_last_frame = frameTime;
    if (g_learn > 0) g_learn--;
}

void on_vsync(const AChoreographerFrameCallbackData* data, void*) {
    const size_t i = g_preferred(data);
    const int64_t shown = g_expected(data, i), deadline = g_deadline(data, i);
    std::lock_guard<std::mutex> lk(g_mutex);
    if (shown > 0) g_clock.at = shown;
    if (shown > deadline && deadline > 0) g_clock.lead = std::min(shown - deadline, 3 * std::max<int64_t>(g_clock.period, 16'000'000));
}

void on_frame(int64_t frameTime, void* c) {
    g_posted = false;
    {
        std::lock_guard<std::mutex> lk(g_mutex);
        tick(frameTime);
        if (!g_clock.period && !g_learn) g_clock.period = g_measured;
        if (!g_post_vsync && !g_seen) g_clock.at = frameTime;
    }
    if (!g_want.load()) return;
    if (g_post_vsync) g_post_vsync((AChoreographer*)c, on_vsync, nullptr);
    post((AChoreographer*)c, g_learn > 0 ? 0 : kEveryMs);
}

void on_rate(int64_t period, void*) {
    if (period <= 0) return;
    std::lock_guard<std::mutex> lk(g_mutex);
    if (g_clock.period != period) {
        LOG("[fg] display refresh: %.2f ms", period / 1e6);
        g_took = {};
        g_clock.lead = 0;
    }
    g_clock.period = period;
}

void post(AChoreographer* c, uint32_t delayMs) {
    g_posted = true;
    AChoreographer_postFrameCallbackDelayed64(c, on_frame, c, delayMs);
}

void run() {
    platform::set_thread_name("paintsplash-vsync");
    ALooper* looper = ALooper_prepare(0);
    ALooper_acquire(looper);
    AChoreographer* c = AChoreographer_getInstance();
    if (!c) return;
    if (void* lib = dlopen("libandroid.so", RTLD_NOW)) {
        g_preferred = (PreferredTimeline)dlsym(lib, "AChoreographerFrameCallbackData_getPreferredFrameTimelineIndex");
        g_expected = (TimelineTime)dlsym(lib, "AChoreographerFrameCallbackData_getFrameTimelineExpectedPresentationTimeNanos");
        g_deadline = (TimelineTime)dlsym(lib, "AChoreographerFrameCallbackData_getFrameTimelineDeadlineNanos");
        if (g_preferred && g_expected && g_deadline) g_post_vsync = (PostVsync)dlsym(lib, "AChoreographer_postVsyncCallback");
    }
    AChoreographer_registerRefreshRateCallback(c, on_rate, nullptr);
    g_looper = looper;
    for (;;) {
        if (g_want.load() && !g_posted) {
            {
                std::lock_guard<std::mutex> lk(g_mutex);
                g_learn = 6;
                g_last_frame = 0;
                g_measured = 0;
            }
            post(c, 0);
        }
        ALooper_pollOnce(-1, nullptr, nullptr, nullptr);
    }
}

}  // namespace

void want(bool on) {
    if (g_want.exchange(on) == on) return;
    if (on) {
        std::lock_guard<std::mutex> lk(g_mutex);
        g_clock.at = 0;
        g_seen = false;
    }
    static std::once_flag once;
    if (on) std::call_once(once, [] { std::thread(run).detach(); });
    if (ALooper* l = g_looper.load()) ALooper_wake(l);
}

bool read(Clock& out) {
    std::lock_guard<std::mutex> lk(g_mutex);
    out = g_clock;
    if (out.at <= 0 || out.period < 2'000'000) return false;
    if (!out.lead) out.lead = out.period + 3'000'000;
    return true;
}

void shown_at(int64_t ns) {
    if (g_post_vsync || ns <= 0) return;
    std::lock_guard<std::mutex> lk(g_mutex);
    g_clock.at = ns;
    g_seen = true;
}

void took(int64_t ns) {
    if (g_post_vsync || ns <= 0) return;
    std::lock_guard<std::mutex> lk(g_mutex);
    g_took.add(ns);
    if (g_took.n >= g_took.kKeep && g_clock.period) g_clock.lead = std::clamp(g_took.typical(), g_clock.period / 2, 3 * g_clock.period);
}

}  // namespace gfx::refresh_clock
