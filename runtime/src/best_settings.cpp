#include "best_settings.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <mutex>
#include <thread>

#include "best_search.h"
#include "platform.h"
#include "real60.h"
#include "runtime.h"
#include "vk/resscale_core.h"
#include "vk/still_picture.h"
#include "vk/vk.h"
#include "vk/vk_window.h"

namespace best_settings {
namespace {

using Clock = std::chrono::steady_clock;

constexpr int kWarm = 8000, kSettle = 300, kSample = 1000, kSlice = 100, kLongest = 100000, kShaders = 15000;

struct Stopped {};

std::thread g_thread;
std::atomic<bool> g_stop{false};
std::mutex g_mutex;
Report g_report;
Clock::time_point g_began;

double since_ms(Clock::time_point t) { return std::chrono::duration<double, std::milli>(Clock::now() - t).count(); }

void progress(int percent) {
    std::lock_guard<std::mutex> lk(g_mutex);
    g_report.percent = std::max(g_report.percent, std::min(percent, 99));
    const double passed = since_ms(g_began) / 1000;
    g_report.left = (int)std::lround(g_report.percent < 15 ? std::max(5.0, 50 - passed) : std::max(1.0, passed * (100 - g_report.percent) / g_report.percent));
}

void use(const std::string& option, int v) {
    if (option == kTv) gfx::set_resolution_scale((float)v / 100);
    else if (option == kPad) gfx::set_drc_resolution_scale((float)v / 100);
    else if (option == kShadows) gfx::set_shadows(v);
    else if (option == "depth_of_field") gfx::set_depth_of_field(v);
    else if (option == "edge_smoothing") gfx::set_edge_smoothing(v);
    else if (option == "aniso") gfx::set_aniso(v);
    else if (option == kSharp) gfx::set_sharp_shadows(v);
}
void use(const Values& v) {
    for (const auto& [option, value] : v) use(option, value);
}

World world(bool two) {
    World w;
    w.target = real60::pictures(30);
    w.two = two;
    uint32_t x = 0, y = 0;
    gfx::tv_physical(x, y);
    w.tv_display = gfx::resscale::auto_scale(1280, 720, x, y, true) * 100;
    gfx::drc_physical(x, y);
    w.pad_display = gfx::resscale::auto_scale(854, 480, x, y, true) * 100;
    const gfx::Play p = gfx::last_play();
    w.between = p.between;
    w.played = {p.current, p.fps, p.game_ms, p.scale * 100.0, p.between_fixed_ms, p.between_sized_ms};
    LOG("[best] %d pictures a second wanted; play%s: %.1f, the game's thread %.2f ms a picture, lowest resolution %.2fx, in between %.2f ms + %.2f at 1x", w.target,
        p.current ? "" : " with other settings", p.fps, p.game_ms, p.scale, p.between_fixed_ms, p.between_sized_ms);
    return w;
}

// The picture the game stands still at, drawn with the settings asked for
class Pictures : public Bench {
public:
    Load measure(const Values& v, bool heat, int from, int to) override {
        use(v);
        const int warm = heat ? kWarm : 0;
        const Clock::time_point began = Clock::now();
        const auto slice = [&] {
            if (g_stop) throw Stopped{};
            still_picture::Times t = still_picture::draw_for(kSlice);
            const double all = std::max(warm, kSettle) + kSample;
            progress(from + (int)((to - from) * std::min(1.0, since_ms(began) / all)));
            memory_.pictures = (double)t.bytes / (1 << 20);
            memory_.scale = t.scale * 100;
            return t;
        };
        std::vector<float> ms;
        double gpu = 0, whole_for = 0, sampled = 0;
        while (sampled < kSample || ms.size() < 10) {
            if (since_ms(began) > kShaders + warm) {
                LOG("[best] parts of the picture are still missing: not measured");
                return {.whole = false};
            }
            const Clock::time_point t0 = Clock::now();
            const still_picture::Times t = slice();
            const double took = since_ms(t0);
            if (!t.whole) {
                whole_for = gpu = sampled = 0;
                ms.clear();
                continue;
            }
            whole_for += took;
            if (whole_for < kSettle || since_ms(began) < warm) continue;
            sampled += took;
            ms.insert(ms.end(), t.ms.begin(), t.ms.end());
            gpu += t.gpuMs;
        }
        std::nth_element(ms.begin(), ms.begin() + ms.size() / 2, ms.end());
        const Load l{ms[ms.size() / 2], gpu / (double)ms.size()};
        std::string words;
        for (const auto& [name, value] : v) words += " " + name + " " + std::to_string(value);
        LOG("[best]%s: %.2f ms a picture, graphics chip %.2f, %zu pictures", words.c_str(), l.ms, l.gpu, ms.size());
        return l;
    }
    Memory memory() override {
        memory_.room = gfx::memory_room();
        memory_.line = gfx::memory_line();
        LOG("[best] memory: %d MB free, %d stay free, the pictures take %.0f at %.0f %%", memory_.room, memory_.line, memory_.pictures, memory_.scale);
        return memory_;
    }
    bool shown(const Values& v) override { return !v.at(kSharp) || !v.at(kShadows) || !gfx::sharp_shadows_left_out(); }
    bool late() override { return since_ms(g_began) > kLongest * 0.75; }

private:
    Memory memory_;
};

}  // namespace

const std::vector<std::string>& options() {
    static const std::vector<std::string> all = [] {
        std::vector<std::string> v = {kTv, kPad};
        for (const Look& l : kLooks) v.push_back(l.option);
        return v;
    }();
    return all;
}

bool start(const Values& now, bool two_displays) {
    stop();
    for (const std::string& o : options())
        if (!now.contains(o)) return false;
    g_stop = false;
    g_began = Clock::now();
    {
        std::lock_guard<std::mutex> lk(g_mutex);
        g_report = {.state = State::Running};
    }
    g_thread = std::thread([now, two_displays] {
        platform::set_thread_name("best settings");
        Report r{.state = State::Failed};
        const World w = world(two_displays);
        const std::optional<State> known = Search::from_play(w);
        const float dynamic = gfx::dynamic_resolution_min();
        if (!known) gfx::set_dynamic_resolution_min(0);
        if (known) {
            r.state = *known;
        } else if (const still_picture::Begun b = still_picture::begin(); b == still_picture::Begun::NoMemory) {
            r.state = State::Memory;
        } else if (b == still_picture::Begun::Yes) {
            try {
                Pictures pictures;
                r = Search(now, w, pictures).run();
            } catch (const Stopped&) {
                r = {};
            }
            use(now);
            still_picture::end();
        }
        if (!known) gfx::set_dynamic_resolution_min(dynamic);
        LOG("[best] over after %.0f s, state %d", since_ms(g_began) / 1000, (int)r.state);
        std::lock_guard<std::mutex> lk(g_mutex);
        g_report = r;
    });
    return true;
}

void stop() {
    static std::mutex one;
    std::lock_guard<std::mutex> lk(one);
    g_stop = true;
    if (g_thread.joinable()) g_thread.join();
}

Report report() {
    std::lock_guard<std::mutex> lk(g_mutex);
    return g_report;
}

}  // namespace best_settings
