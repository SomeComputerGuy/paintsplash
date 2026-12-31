#include "best_settings.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <mutex>
#include <thread>

#include "platform.h"
#include "real60.h"
#include "runtime.h"
#include "vk/resscale_core.h"
#include "vk/still_picture.h"
#include "vk/vk_window.h"

namespace gfx {
int memory_headroom();
}

namespace best_settings {
namespace {

using Clock = std::chrono::steady_clock;

constexpr const char *kTv = "res_scale", *kPad = "res_scale_drc";
constexpr double kSame = 1.02;  // resolutions this close are the same one
constexpr int kScales[] = {50, 75, 100, 150, 200, 300, 400}, kOriginal = 100;

struct Look {
    const char* option;
    void (*use)(int);
    std::vector<int> steps;  // from the lightest to the best
    int game;                // as the game itself has it
};
// Tried one after the other once the resolution is found. A new setting is a line here, plus its names in the two menus.
const std::vector<Look> kLooks = {
    {"shadows", gfx::set_shadows, {0, 1, 2}, 2},
    {"depth_of_field", [](int v) { gfx::set_depth_of_field(v); }, {0, 1}, 1},
    {"edge_smoothing", [](int v) { gfx::set_edge_smoothing(v); }, {0, 1}, 0},
    {"aniso", [](int v) { gfx::set_aniso(v); }, {0, 1}, 0},
    {"sharp_shadows", [](int v) { gfx::set_sharp_shadows(v); }, {0, 1}, 0},
};

// Of the time a picture has, this much may be used here: the rest is for busier places and for a device that gets slower as it gets warm
constexpr double kShare = 0.7;
constexpr double kBusy = 0.6;  // the graphics chip is not the limit when it works less than this share of the time a picture takes
constexpr int kWarm = 8000, kSettle = 300, kSample = 1000, kSlice = 100, kLongest = 100000, kShaders = 15000, kRoomMb = 200;

struct Load {
    double ms = 0, gpu = 0;
};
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

void use(const Values& v) {
    gfx::set_resolution_scale((float)v.at(kTv) / 100);
    gfx::set_drc_resolution_scale((float)v.at(kPad) / 100);
    for (const Look& l : kLooks) l.use(v.at(l.option));
}

class Search {
public:
    Search(const Values& now, bool two) : old_(now), two_(two) {}

    Report run() {
        target_ = 30 * real60::pictures(1);
        between_ = gfx::between_ms();
        if (gfx::between_on() && between_ <= 0) return with(State::Later);
        uint32_t w = 0, h = 0;
        gfx::tv_physical(w, h);
        tv_display_ = gfx::resscale::auto_scale(1280, 720, w, h, true) * 100;
        gfx::drc_physical(w, h);
        pad_display_ = gfx::resscale::auto_scale(854, 480, w, h, true) * 100;
        old_scale_ = scale(old_);

        const Load before = measure(old_, kWarm, 0, 20);
        const float played = gfx::recent_fps();
        LOG("[best] %d pictures a second wanted, %.1f in play; now %.2f ms a picture (graphics chip %.2f, in between %.2f) of %.2f", target_, played, before.ms, before.gpu, between_, 1000.0 / target_);
        if (played > 0 && played < 0.93f * (float)target_ && fits(before, old_)) return with(State::Processor);

        Values best = old_;
        for (const Look& l : kLooks) best[l.option] = l.game;
        std::vector<int> scales;
        for (int s : kScales)
            if (s >= kOriginal && s <= tv_display_ * kSame) scales.push_back(s);
        if (scales.empty() || tv_display_ > scales.back() * kSame) scales.push_back(0);
        bool held = highest(best, scales, 45);
        if (!held) {
            if (processor(last_, best) && processor(before, old_)) return with(State::Processor);
            for (const Look& l : kLooks) best[l.option] = l.steps.front();
            held = highest(best, {50, 75, kOriginal}, 60);
        }
        if (!held) {
            set_scale(best, kScales[0]);
        }
        std::vector<Values> lighter;
        for (size_t i = 0; held && i < kLooks.size(); i++) {
            const Look& l = kLooks[i];
            for (size_t s = l.steps.size(); s-- > 0 && l.steps[s] != best[l.option];) {
                if (since_ms(g_began) > kLongest * 0.75) break;
                Values better = best;
                better[l.option] = l.steps[s];
                if (!fits(measure(better, 0, 60 + (int)(20 * i / kLooks.size()), 80), better)) continue;
                lighter.push_back(best);
                best = better;
                break;
            }
        }
        // the device is warm now
        while (held && !fits(measure(best, kWarm, 80, 97), best) && since_ms(g_began) < kLongest) {
            if (!lighter.empty()) {
                best = lighter.back();
                lighter.pop_back();
            } else {
                const int* at = std::lower_bound(std::begin(kScales), std::end(kScales), scale(best) / kSame);
                if (at == std::begin(kScales)) break;
                set_scale(best, at[-1]);
            }
        }
        if (same(scale(best), scale(old_))) best[kTv] = old_.at(kTv);
        if (same(pad_scale(best), pad_scale(old_))) best[kPad] = old_.at(kPad);
        for (const auto& [name, value] : best)
            if (old_.at(name) != value) out_.values[name] = value;
        return with(!held ? State::Lightest : out_.values.empty() ? State::Same : State::Found);
    }

private:
    Report with(State s) {
        out_.state = s;
        return out_;
    }

    double scale(const Values& v) const { return v.at(kTv) ? v.at(kTv) : tv_display_; }
    double pad_scale(const Values& v) const { return v.at(kPad) ? v.at(kPad) : pad_display_; }
    static bool same(double a, double b) { return a < b * kSame && b < a * kSame; }

    // Both displays' pictures equally sharp: the GamePad's gets the same share of its display's lines
    void set_scale(Values& v, int tv) const {
        v[kTv] = tv;
        if (!two_) return;
        const double share = std::min(1.0, scale(v) / tv_display_);
        v[kPad] = 0;
        for (int s : kScales)
            if (s >= kOriginal && s < pad_display_ / kSame && s >= share * pad_display_ / kSame) {
                v[kPad] = s;
                break;
            }
    }

    double spare(double ms, const Values& v) const {
        const double more = std::max(1.0, scale(v) / old_scale_);
        return kShare * 1000 / target_ - between_ * more * more - ms;
    }
    bool fits(const Load& l, const Values& v) const { return spare(l.ms, v) >= 0; }
    // The graphics chip alone would be fast enough
    bool processor(const Load& l, const Values& v) const { return l.gpu > 0 && l.gpu < kBusy * l.ms && spare(l.gpu, v) >= 0; }

    bool highest(Values& best, const std::vector<int>& scales, int to) {
        size_t low = 0, high = scales.size();  // below low: holds; from high on: does not
        while (low < high) {
            const size_t mid = (low + high) / 2;
            Values v = best;
            set_scale(v, scales[mid]);
            const Load l = measure(v, 0, to - 15, to);
            const int room = gfx::memory_headroom();
            if (fits(l, v) && (room < 0 || room > kRoomMb)) low = mid + 1;
            else high = mid;
        }
        if (low) set_scale(best, scales[low - 1]);
        return low > 0;
    }

    Load measure(const Values& v, int warm, int from, int to) {
        use(v);
        const Clock::time_point began = Clock::now();
        double whole_for = 0;
        const auto slice = [&] {
            if (g_stop) throw Stopped{};
            still_picture::Times t = still_picture::draw_for(kSlice);
            const double all = std::max(warm, kSettle) + kSample;
            progress(from + (int)((to - from) * std::min(1.0, since_ms(began) / all)));
            return t;
        };
        while (whole_for < kSettle || since_ms(began) < warm) {
            const Clock::time_point t0 = Clock::now();
            const bool whole = slice().whole;
            whole_for = whole ? whole_for + since_ms(t0) : 0;
            if (since_ms(began) > kShaders + warm) break;
        }
        std::vector<float> ms;
        double gpu = 0;
        const Clock::time_point sample = Clock::now();
        while (since_ms(sample) < kSample || ms.size() < 10) {
            const still_picture::Times t = slice();
            ms.insert(ms.end(), t.ms.begin(), t.ms.end());
            gpu += t.gpuMs;
        }
        std::nth_element(ms.begin(), ms.begin() + ms.size() / 2, ms.end());
        const Load l{ms[ms.size() / 2], gpu / (double)ms.size()};
        std::string words;
        for (const auto& [name, value] : v) words += " " + name + " " + std::to_string(value);
        LOG("[best]%s: %.2f ms a picture, graphics chip %.2f, %zu pictures: %s", words.c_str(), l.ms, l.gpu, ms.size(), fits(l, v) ? "holds" : "too much");
        return last_ = l;
    }

    const Values old_;
    const bool two_;
    Report out_;
    int target_ = 30;
    double between_ = 0, tv_display_ = 100, pad_display_ = 100, old_scale_ = 100;
    Load last_;  // the lightest one measured, when a search found nothing that holds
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
        const float dynamic = gfx::dynamic_resolution_min();
        gfx::set_dynamic_resolution_min(0);
        if (still_picture::begin()) {
            try {
                r = Search(now, two_displays).run();
            } catch (const Stopped&) {
                r = {};
            }
            use(now);
            still_picture::end();
        }
        gfx::set_dynamic_resolution_min(dynamic);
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
    Report r = g_report;
    r.fps = 30 * real60::pictures(1);
    return r;
}

}  // namespace best_settings
