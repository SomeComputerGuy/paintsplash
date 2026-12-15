#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>

#include "dynres_core.h"
#include "interp.h"
#include "platform.h"
#include "runtime.h"
#include "vk.h"

namespace gfx {
namespace {

using clk = std::chrono::steady_clock;

std::atomic<float> g_min{[] {
    const char* e = getenv("WWHD_DYN_RES_MIN");
    float v = e ? (float)atof(e) : 0.0f;
    return v >= 0.25f && v <= 4.0f ? v : 0.0f;
}()};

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
bool dynamic_resolution_on() { return g_min > 0; }
float dynamic_resolution_busy() { return g_share; }

namespace {
std::atomic<bool> g_bench{false};
std::mutex g_bench_mu;
double g_bench_gpu_ns = 0, g_bench_cpu_ns = 0, g_bench_worst = 0;
int g_bench_frames = 0;
std::atomic<int> g_bench_total{0};  // frames shown since the benchmark started (not reset by a sample)
clk::time_point g_bench_t0{}, g_bench_last{};
}  // namespace

// a command buffer's GPU time (vk_profile.cpp, render thread)
void dynres_gpu_interval(double startNs, double endNs) {
    if (!dynamic_resolution_on() && !benchmark_on()) return;
    std::lock_guard<std::mutex> lk(g_busy_mu);
    double before = g_busy.busyNs;
    g_busy.add(startNs, endNs);
    double added = g_busy.busyNs - before;
    if (added > 0 && g_bench.load(std::memory_order_relaxed)) {
        std::lock_guard<std::mutex> bk(g_bench_mu);
        g_bench_gpu_ns += added;
    }
}

void set_benchmark(bool on) {
    g_bench = on;
    LOG("[bench] %s", on ? "on" : "off");
}
bool benchmark_on() { return g_bench.load(std::memory_order_relaxed); }
int benchmark_frames() { return g_bench_total.load(std::memory_order_relaxed); }

void benchmark_frame() {
    if (!g_bench.load(std::memory_order_relaxed)) return;
    clk::time_point now = clk::now();
    std::lock_guard<std::mutex> lk(g_bench_mu);
    if (g_bench_last != clk::time_point{})
        g_bench_worst = std::max(g_bench_worst, std::chrono::duration<double, std::milli>(now - g_bench_last).count());
    g_bench_last = now;
    if (g_bench_t0 == clk::time_point{}) g_bench_t0 = now;
    g_bench_frames++;
    g_bench_total++;
    g_bench_cpu_ns += (double)platform::last_busiest_ns();
}

void benchmark_sample(float out[6]) {
    std::lock_guard<std::mutex> lk(g_bench_mu);
    clk::time_point now = clk::now();
    int n = g_bench_frames;
    out[0] = (float)n;
    out[1] = g_bench_t0 == clk::time_point{} ? 0.0f : (float)std::chrono::duration<double>(now - g_bench_t0).count();
    out[2] = n ? (float)(g_bench_gpu_ns / n / 1e6) : 0.0f;
    out[3] = n ? (float)(g_bench_cpu_ns / n / 1e6) : 0.0f;
    out[4] = (float)g_bench_worst;
    static uint64_t skipped_before = 0;
    uint64_t skipped = skipped_compiling();
    out[5] = (float)(skipped - skipped_before);
    skipped_before = skipped;
    g_bench_gpu_ns = g_bench_cpu_ns = g_bench_worst = 0;
    g_bench_frames = 0;
    g_bench_t0 = now;
}

std::atomic<int> g_mem_threshold{-1};  // Android's low-memory line in MB (MainActivity), -1 not known
void set_memory_threshold(int mb) { g_mem_threshold = mb; }

namespace {
// /proc/meminfo's field in MB, -1 when not readable
int meminfo_mb(const char* field) {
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
int mem_line() {
    static const int v = getenv("WWHD_DYN_RES_MEM_MB") ? atoi(getenv("WWHD_DYN_RES_MEM_MB")) : low_ram() ? 64 : 384;
    return v;
}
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
        const int h = headroom(now), line = mem_line();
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
        w.targetFps = 30.0 * interp::frames_per_step();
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
