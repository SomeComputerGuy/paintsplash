// SPDX-License-Identifier: MPL-2.0
#include "frame_log.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>
#ifdef __linux__
#include <dirent.h>
#endif

#include "runtime.h"

namespace frame_log {
namespace {
struct Times { unsigned long long ran = 0, waited = 0, turns = 0; };
struct Thread { std::string name; Times t; };

#ifdef __linux__
bool read_line(const std::string& path, char* to, int size) {
    FILE* f = fopen(path.c_str(), "re");
    if (!f) return false;
    const bool ok = fgets(to, size, f) != nullptr;
    fclose(f);
    if (ok) to[strcspn(to, "\n")] = 0;
    return ok;
}
#endif

std::vector<Thread> since_last() {
    std::vector<Thread> out;
#ifdef __linux__
    static std::unordered_map<std::string, Times> before;
    std::unordered_map<std::string, Times> now;
    DIR* d = opendir("/proc/self/task");
    if (!d) return out;
    while (dirent* e = readdir(d)) {
        const std::string id = e->d_name, dir = "/proc/self/task/" + id;
        char line[128], name[64] = "?";
        Times t;
        if (id[0] == '.' || !read_line(dir + "/schedstat", line, sizeof line) || sscanf(line, "%llu %llu %llu", &t.ran, &t.waited, &t.turns) != 3) continue;
        read_line(dir + "/comm", name, sizeof name);
        const Times was = before[id];
        now[id] = t;
        if (t.ran >= was.ran) out.push_back({name, {t.ran - was.ran, t.waited - was.waited, t.turns - was.turns}});
    }
    closedir(d);
    before.swap(now);
    std::sort(out.begin(), out.end(), [](const Thread& a, const Thread& b) { return a.t.ran > b.t.ran; });
#endif
    return out;
}
}

void report(double frames) {
    static std::chrono::steady_clock::time_point last;
    const auto now = std::chrono::steady_clock::now();
    const double wall = std::chrono::duration<double, std::milli>(now - last).count();
    const bool first = last == std::chrono::steady_clock::time_point{} || wall > frames * 1000;
    last = now;
    const auto ms = [frames](std::atomic<int64_t>& sum) { return sum.exchange(0) / 1e6 / frames; };
    const double done = ms(g_draw_done), vsync = ms(g_vsync), scan = ms(g_scan), finished = ms(g_finished), gpu = ms(g_gpu), display = ms(g_display), window = ms(g_window), commands = ms(g_commands);
    const double spins = g_spins.exchange(0) / frames, sleeps = g_sleeps.exchange(0) / frames;
    const std::vector<Thread> threads = since_last();
    if (first) return;
    LOG("[frame] %.0f pictures, ms each: %.2f in all, GX2DrawDone %.2f, vsync wait %.2f, scan copy wait %.2f, handed over to finished %.2f, graphics chip %.2f, drawing waits for commands %.2f, for the window %.2f, for the display thread %.2f; "
        "event waits %.1f short, %.1f slept",
        frames, wall / frames, done, vsync, scan, finished, gpu, commands, window, display, spins, sleeps);
    std::string s;
    for (const Thread& t : threads) {
        if (t.t.ran / 1e6 / frames < 0.2) break;
        char item[128];
        snprintf(item, sizeof item, "%s%s %.2f + %.2f (%.0f)", s.empty() ? "" : ", ", t.name.c_str(), t.t.ran / 1e6 / frames, t.t.waited / 1e6 / frames, t.t.turns / frames);
        s += item;
    }
    if (!s.empty()) LOG("[frame] ms on a processor + ms waiting for one (times) a picture: %s", s.c_str());
}
}
