#include "best_settings.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>

#include "best_search.h"
#include "platform.h"
#include "real60.h"
#include "runtime.h"
#include "savestate.h"
#include "slow_play.h"
#include "vk/resscale_core.h"
#include "vk/still_picture.h"
#include "vk/vk.h"
#include "vk/vk_window.h"

namespace best_settings {
namespace {

using Clock = std::chrono::steady_clock;

constexpr int kWarm = 8000, kSettle = 300, kSample = 1000, kSlice = 100, kLongest = 100000, kShaders = 15000;

struct Stopped {};

struct Run {
    std::atomic<bool> stop{false};
    Clock::time_point began;
    Report report;
};

std::mutex g_mutex;
std::condition_variable g_changed;
std::shared_ptr<Run> g_run;  // the last one started
int g_alive = 0;             // the one before may still be bringing the picture back

double since_ms(Clock::time_point t) { return std::chrono::duration<double, std::milli>(Clock::now() - t).count(); }

void progress(Run& run, int percent) {
    std::lock_guard<std::mutex> lk(g_mutex);
    Report& r = run.report;
    r.percent = std::max(r.percent, std::min(percent, 99));
    const double passed = since_ms(run.began) / 1000;
    r.left = (int)std::lround(r.percent < 15 ? std::max(5.0, 50 - passed) : std::max(1.0, passed * (100 - r.percent) / r.percent));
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
    w.played = {p.current, p.steady, p.game_ms, p.between_fixed_ms, p.between_sized_ms};
    LOG("[best] %d pictures a second wanted; the last second of play%s: %.1f, the game's thread %.2f ms a picture, lowest resolution %.2fx, in between %.2f ms + %.2f at 1x", w.target,
        p.current ? "" : " (not whole)", p.steady, p.game_ms, p.scale, p.between_fixed_ms, p.between_sized_ms);
    return w;
}

// The picture the game stands still at, drawn with the settings asked for
class Pictures : public Bench {
public:
    explicit Pictures(Run& run) : run_(run) {}
    Load measure(const Values& v, bool heat, int from, int to) override {
        use(v);
        const int warm = heat ? kWarm : 0;
        const Clock::time_point began = Clock::now();
        const auto slice = [&] {
            if (run_.stop) throw Stopped{};
            still_picture::Times t = still_picture::draw_for(kSlice);
            const double all = std::max(warm, kSettle) + kSample;
            progress(run_, from + (int)((to - from) * std::min(1.0, since_ms(began) / all)));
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
        const Load l{.ms = ms[ms.size() / 2], .gpu = gpu / (double)ms.size(), .refused = v.at(kSharp) && v.at(kShadows) && gfx::sharp_shadows_left_out()};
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
    bool late() override { return since_ms(run_.began) > kLongest * 0.75; }

private:
    Run& run_;
    Memory memory_;
};

Report search(Run& run, const Values& now, bool two_displays) {
    if (run.stop) return {};
    run.began = Clock::now();
    const World w = world(two_displays);
    if (!Search::played(w)) return {.state = State::Later};
    const still_picture::Begun b = still_picture::begin();
    if (b != still_picture::Begun::Yes) return {.state = b == still_picture::Begun::NoMemory ? State::Memory : State::Failed};
    Report r;
    try {
        gfx::hold_dynamic_resolution(true);
        Pictures pictures(run);
        r = Search(now, w, pictures).run();
    } catch (const Stopped&) {
    }
    use(now);
    gfx::hold_dynamic_resolution(false);
    still_picture::end();
    return run.stop ? Report{} : r;
}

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
    if (!ss::paused()) return false;
    for (const std::string& o : options())
        if (!now.contains(o)) return false;
    const auto run = std::make_shared<Run>();
    run->report.state = State::Running;
    {
        std::lock_guard<std::mutex> lk(g_mutex);
        if (g_run) g_run->stop = true;
        g_run = run;
        g_alive++;
    }
    g_changed.notify_all();
    std::thread([run, now, two_displays] {
        platform::set_thread_name("best settings");
        static std::mutex one;
        std::lock_guard<std::mutex> turn(one);
        const Clock::time_point began = Clock::now();
        const Report r = search(*run, now, two_displays);
        if (r.state != State::Idle) slow_play::start_over();
        LOG("[best] over after %.0f s, state %d", since_ms(began) / 1000, (int)r.state);
        std::lock_guard<std::mutex> lk(g_mutex);
        run->report = r;
        g_alive--;
        g_changed.notify_all();
    }).detach();
    return true;
}

void cancel() {
    std::lock_guard<std::mutex> lk(g_mutex);
    if (g_run) g_run->stop = true;
}

void stop() {
    std::unique_lock<std::mutex> lk(g_mutex);
    g_changed.wait(lk, [] {
        if (g_run) g_run->stop = true;
        return !g_alive;
    });
}

Report report() {
    std::lock_guard<std::mutex> lk(g_mutex);
    return g_run ? g_run->report : Report{};
}

}  // namespace best_settings
