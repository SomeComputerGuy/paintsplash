#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <utility>

#include "dynres_core.h"
#include "platform.h"
#include "real60.h"
#include "runtime.h"
#include "vk.h"

namespace gfx {
namespace {

using clk = std::chrono::steady_clock;

std::atomic<float> g_min{0};
std::atomic<bool> g_held{false};

dynres::Controller g_ctl;
dynres::MemoryGuard g_mem;
dynres::BusyUnion g_busy;
std::mutex g_busy_mu;
bool g_started = false;
clk::time_point g_window{}, g_mem_at{};
int g_frames = 0;
int g_logged_cap = 0;
std::atomic<float> g_share{-1};

double since(clk::time_point now, clk::time_point t) {
    return t == clk::time_point{} ? 1e9 : std::chrono::duration<double>(now - t).count();
}

}  // namespace

void set_dynamic_resolution_min(float m) { g_min = m >= 0.25f && m <= 4.0f ? m : 0.0f; }
float dynamic_resolution_min() { return g_min; }
bool dynamic_resolution_on() { return g_min > 0 && !g_held; }
void hold_dynamic_resolution(bool on) { g_held = on; }
float dynamic_resolution_busy() { return g_share; }

// a command buffer's GPU time (vk_profile.cpp, render thread)
void dynres_gpu_interval(double startNs, double endNs) {
    if (!dynamic_resolution_on()) return;
    std::lock_guard<std::mutex> lk(g_busy_mu);
    g_busy.add(startNs, endNs);
}

std::atomic<int> g_mem_threshold{-1};  // Android's low-memory line in MB (MainActivity), -1 not known

namespace {
// /proc/meminfo's field in MB, -1 when not readable
int meminfo_mb(const char* field) {
#if defined(_WIN32) || defined(__APPLE__)
    return (int)((strcmp(field, "MemTotal") ? platform::available_memory() : platform::total_memory()) >> 20);
#else
    FILE* f = fopen("/proc/meminfo", "r");
    if (!f) return -1;
    char line[128];
    int mb = -1;
    const size_t n = strlen(field);
    while (fgets(line, sizeof line, f))
        if (!strncmp(line, field, n) && line[n] == ':') {
            mb = (int)(atol(line + n + 1) >> 10);
            break;
        }
    fclose(f);
    return mb;
#endif
}
// devices with little memory (under 4 GB; Tegra X1 3 GB) start at 1x at most (2x went over the line in the
// first area load, 1x played fine) and have a lower line: they play with ~150 MB of room at the title (Tegra X1
// TV), so 384 held them at the minimum (user 2026-11-02); the cap goes up as below once there is room
bool low_ram() {
    static const bool v = [] {
        int t = meminfo_mb("MemTotal");
        return t > 0 && t < 3800;
    }();
    return v;
}
}  // namespace
int memory_line() {
    static const int v = getenv("PAINTSPLASH_DYN_RES_MEM_MB") ? atoi(getenv("PAINTSPLASH_DYN_RES_MEM_MB")) : low_ram() ? 64 : 384;
    return v;
}
// what is free above the low-memory line, read now; -1 when not known
int memory_room() {
    const int thr = g_mem_threshold.load(std::memory_order_relaxed), avail = thr < 0 ? -1 : meminfo_mb("MemAvailable");
    return avail < 0 ? memory_headroom() : std::max(0, avail - thr);
}
static std::atomic<int> g_room_at_start{-1};
void set_memory_threshold(int mb) {
    if (g_mem_threshold.exchange(mb) < 0) g_room_at_start = memory_room();
}
int memory_taken() { return g_room_at_start < 0 ? 0 : std::max(0, g_room_at_start - memory_room()); }
namespace {
// the room above the low-memory line: Java's reading (every 2 s) or, fresher, MemAvailable read here every
// 250 ms against Java's line, the lower of both (a load can eat 300 MB in 4 s: Tegra X1, 2026-11-02)
int g_fast_h = -1;
clk::time_point g_fast_at{};
int headroom(clk::time_point now) {
    int h = memory_headroom();
    const int thr = g_mem_threshold.load(std::memory_order_relaxed);
    if (thr < 0) return h;
    if (since(now, g_fast_at) >= 0.25) {
        g_fast_at = now;
        const int avail = meminfo_mb("MemAvailable");
        g_fast_h = avail >= 0 ? std::max(0, avail - thr) : -1;
    }
    if (g_fast_h < 0) return h;
    return h < 0 ? g_fast_h : std::min(h, g_fast_h);
}
}  // namespace

float dynres_scale(float setting) {
    static bool held = false;
    if (g_held) {
        held = true;
        return setting;
    }
    if (std::exchange(held, false)) {
        g_window = g_mem_at = clk::now();
        g_frames = 0;
        g_ctl.settle = true;
        std::lock_guard<std::mutex> lk(g_busy_mu);
        g_busy = {};
    }
    const float minAbs = g_min;
    if (minAbs <= 0 || !gpu_timestamps()) {
        if (g_started) {
            g_started = false;
            g_ctl.reset(0);
            g_mem = dynres::MemoryGuard{};
            g_logged_cap = 0;
            g_share = -1;
            std::lock_guard<std::mutex> lk(g_busy_mu);
            g_busy = {};
        }
        return setting;
    }
    const int lowest = dynres::lowest_level(std::min(minAbs, setting) / setting);
    clk::time_point now = clk::now();
    if (!g_started) {
        g_started = true;
        g_ctl.reset(lowest);
        g_mem = dynres::MemoryGuard{};
        g_logged_cap = 0;
        g_mem_at = now;
        g_window = now;
        g_frames = 0;
        {
            std::lock_guard<std::mutex> lk(g_busy_mu);
            g_busy = {};
        }
        if (low_ram()) {
            const int l = dynres::MemoryGuard::one_x_level(setting, g_ctl.lowest);
            if (l > 0) {
                g_mem.start_capped(l);
                g_ctl.force(l);
                LOG("[dynres] under 4 GB of memory: starts at %.2fx at most (setting %.2fx)", setting * dynres::kLevels[l], setting);
            }
        }
    }
    g_ctl.set_lowest(lowest);
    g_mem.cap = std::clamp(g_mem.cap, 0, lowest);
    g_mem.floor = std::clamp(g_mem.floor, 0, lowest);
    const float before = g_ctl.factor();
    {
        const double dt = std::chrono::duration<double>(now - g_mem_at).count();
        g_mem_at = now;
        const int h = headroom(now), line = memory_line();
        const int was = g_ctl.level;
        const int to = g_mem.step(dt, h, line, was, g_ctl.lowest);
        if (to != was) {
            g_ctl.force(to);
            LOG("[dynres] %.2fx -> %.2fx (memory low: %d MB above the low-memory line, under %d%s; upper limit %.2fx)",
                setting * dynres::kLevels[was], setting * dynres::kLevels[to], h, line,
                h < line / 2 ? ", far under: lowest" : "", setting * dynres::kLevels[g_mem.cap]);
        }
        g_ctl.upperLimit = g_mem.tight(h, line) ? g_ctl.level : g_mem.cap;
        if (g_mem.cap < g_logged_cap)
            LOG("[dynres] memory back (%d MB above the low-memory line): upper limit %.2fx", h, setting * dynres::kLevels[g_mem.cap]);
        g_logged_cap = g_mem.cap;
    }
    g_frames++;
    const double el = std::chrono::duration<double>(now - g_window).count();
    if (el >= 0.5) {
        double busyNs;
        {
            std::lock_guard<std::mutex> lk(g_busy_mu);
            busyNs = g_busy.take();
        }
        dynres::Window w;
        w.seconds = el;
        w.busyMs = busyNs / 1e6;
        w.frames = g_frames;
        w.targetFps = 30.0 * real60::pictures(1);
        if (real60::on()) w.budgetMs = dynres::kMostOfPicture * 1000 / real60::pictures(30);
        g_window = now;
        g_frames = 0;
        const dynres::Decision d = g_ctl.decide(w);
        if (w.busyMs > 0 && w.seconds > 0) g_share = (float)std::min(1.0, w.busyMs / (w.seconds * 1000.0));
        if (d.changed)
            LOG("[dynres] %.2fx -> %.2fx (game %.1f fps of %.0f, GPU busy %.0f%%, next step up after at least %.0f s)",
                setting * before, setting * g_ctl.factor(), d.fps, w.targetFps, d.share * 100, g_ctl.hold);
    }
    return setting * g_ctl.factor();
}

int dynamic_resolution_level() { return g_ctl.level; }
int dynamic_resolution_lowest() { return g_ctl.lowest; }
float dynamic_resolution_level_factor(int level) {
    return dynres::kLevels[std::clamp(level, 0, dynres::kLevelCount - 1)];
}
}  // namespace gfx
