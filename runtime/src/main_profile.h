// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <ctime>
#include <string>
#include <utility>
#include <vector>

#include "ppc.h"
#include <cstddef>

static_assert(offsetof(Cpu, main_thread) == 172 && offsetof(Cpu, f) == 176, "Cpu layout changed");

namespace mainprof {

inline bool g_on = false;
inline std::atomic<const char*> g_where{nullptr};
inline std::atomic<uint64_t> g_dispatches{0}, g_sends{0}, g_send_full{0}, g_send_full_ns{0};

inline bool on(const Cpu* c) { return __builtin_expect(g_on, 0) && c && c->main_thread; }

struct Mark {
    const char* prev = nullptr;
    bool active;
    Mark(const Cpu* c, const char* name) : active(on(c)) {
        if (active) {
            prev = g_where.load(std::memory_order_relaxed);
            g_where.store(name, std::memory_order_relaxed);
        }
    }
    ~Mark() {
        if (active) g_where.store(prev, std::memory_order_relaxed);
    }
    Mark(const Mark&) = delete;
    Mark& operator=(const Mark&) = delete;
};
inline void bump(std::atomic<uint64_t>& a, uint64_t v = 1) {
    a.store(a.load(std::memory_order_relaxed) + v, std::memory_order_relaxed);
}

void start(Cpu* main);
inline std::atomic<uint64_t> g_held_ns{0}, g_cpu_ns{0};
inline uint64_t own_cpu_ns() {
    timespec t{};
    if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t)) return 0;
    return (uint64_t)t.tv_sec * 1000000000ull + (uint64_t)t.tv_nsec;
}
inline void note_release(uint64_t held_ns) {
    bump(g_held_ns, held_ns);
    g_cpu_ns.store(own_cpu_ns(), std::memory_order_relaxed);
}

struct Window {
    double seconds = 0;
    uint64_t steps = 0;
    uint64_t cpu_ns = 0;
    uint64_t held_ns = 0;
    uint64_t dispatches = 0, sends = 0, send_full = 0, send_full_ns = 0;
    uint32_t samples = 0;
    std::vector<std::pair<std::string, uint32_t>> where;
};
struct Line { std::string name; double ms; };
struct Report {
    bool per_step = false;
    double unit_div = 1;
    double wall_ms = 0, cpu_ms = 0, held_ms = 0;
    double dispatches = 0, sends = 0, send_full = 0, send_full_ms = 0;
    double guest_ms = 0, wait_ms = 0, gx2_ms = 0, file_ms = 0, other_ms = 0;
    std::vector<Line> top;
};
inline bool starts(const std::string& s, const char* p) { return s.compare(0, strlen(p), p) == 0; }
inline bool is_wait(const std::string& s) {
    return starts(s, "wait") || s == "core wait" || (starts(s, "GX2") && (s.find("Wait") != std::string::npos || s == "GX2DrawDone"));
}
inline Report summarize(const Window& w, size_t top_n = 8) {
    Report r;
    r.per_step = w.steps > 0;
    r.unit_div = r.per_step ? double(w.steps) : std::max(w.seconds, 1e-9);
    const double wall_ms = w.seconds * 1000.0;
    r.wall_ms = wall_ms / r.unit_div;
    r.cpu_ms = w.cpu_ns / 1e6 / r.unit_div;
    r.held_ms = w.held_ns / 1e6 / r.unit_div;
    r.dispatches = w.dispatches / r.unit_div;
    r.sends = w.sends / r.unit_div;
    r.send_full = w.send_full / r.unit_div;
    r.send_full_ms = w.send_full_ns / 1e6 / r.unit_div;
    if (!w.samples) return r;
    const double per_sample = r.wall_ms / w.samples;
    for (const auto& [name, n] : w.where) {
        const double ms = n * per_sample;
        if (name.empty()) r.guest_ms += ms;
        else if (is_wait(name)) r.wait_ms += ms;
        else if (starts(name, "GX2")) r.gx2_ms += ms;
        else if (starts(name, "FS")) r.file_ms += ms;
        else r.other_ms += ms;
        if (!name.empty()) r.top.push_back({name, ms});
    }
    std::sort(r.top.begin(), r.top.end(), [](const Line& a, const Line& b) { return a.ms > b.ms || (a.ms == b.ms && a.name < b.name); });
    if (r.top.size() > top_n) r.top.resize(top_n);
    return r;
}

}
