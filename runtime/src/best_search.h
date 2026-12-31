// The decisions of "Find the best settings" (best_settings.h), apart from the renderer: what is measured comes from a Bench.
#pragma once
#include <algorithm>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "best_settings.h"
#include "dynres_core.h"

namespace best_settings {

struct Load {
    double ms = 0, gpu = 0;  // a picture, and the graphics chip's part of it (0: it has no clock)
    bool whole = true;       // nothing was missing in the pictures
};

// Per picture of the game, from the last seconds of play
struct Played {
    bool current = false;  // with the settings of now
    double fps = 0;
    double game = 0;       // the game's own thread at work, without its waits; 0 when not known
    double scale = 0;      // the lowest resolution in percent (dynamic resolution)
    double between_fixed = 0, between_sized = 0;  // pictures in between: the part that does not follow the resolution, the other at 100 %
};

struct Memory {
    int room = -1, line = 0;  // MB above the system's low-memory line, -1 when not known, and how much of it stays free
    double pictures = 0;      // MB of all pictures that follow the resolution
    double scale = 100;       // in percent, now
};

struct World {
    int target = 30;       // pictures a second the game itself is to draw
    bool between = false;  // pictures are calculated between them
    double tv_display = 100, pad_display = 100;  // the displays' own resolutions in percent
    bool two = false;
    Played played;
};

struct Bench {
    virtual ~Bench() = default;
    virtual Load measure(const Values& v, bool warm, int from, int to) = 0;  // percent of the whole search
    virtual Memory memory() = 0;  // read now
    virtual bool shown(const Values& v) = 0;  // after measure(): false when the renderer had no memory for one of them
    virtual bool late() = 0;      // no more tries
};

struct Look {
    const char* option;
    std::vector<int> steps;  // from the lightest to the best
    int game;                // as the game itself has it
};

inline constexpr const char *kTv = "res_scale", *kPad = "res_scale_drc", *kShadows = "shadows", *kSharp = "sharp_shadows";
inline constexpr int kScales[] = {50, 75, 100, 150, 200, 300, 400}, kOriginal = 100;
inline constexpr double kSame = 1.02;  // resolutions this close are the same one
// Tried one after the other once the resolution is found. A new setting is a line here and in best_settings.cpp, plus its names in the two menus.
inline const std::vector<Look> kLooks = {{kShadows, {0, 1, 2}, 2}, {"depth_of_field", {0, 1}, 1}, {"edge_smoothing", {0, 1}, 0}, {"aniso", {0, 1}, 0}, {kSharp, {0, 1}, 0}};

class Search {
public:
    Search(const Values& now, const World& w, Bench& b) : old_(now), w_(w), b_(b), limit_(share(dynres::kMostOfPicture)) {}

    // What play alone tells, before anything is measured
    static std::optional<State> from_play(const World& w) {
        const Played& p = w.played;
        if (!p.current || p.fps <= 0 || (w.between && p.between_fixed + p.between_sized <= 0)) return State::Later;
        if (missed(w) && p.game >= dynres::kMostOfPicture * 1000 / w.target) return State::Processor;
        return {};
    }

    Report run() {
        if (const auto s = from_play(w_)) return with(*s);
        const Load before = measure(old_, true, 0, 20);
        if (!before.whole) return with(State::Failed);
        const bool held = w_.played.fps >= kHeld * w_.target && w_.played.scale * kSame >= scale(old_);
        if (held) limit_ = std::max(limit_, all(before, old_));  // the game is the better judge
        if (fits(before, old_) && missed(w_)) {
            limit_ = share(dynres::Controller::kUpShare);  // play needs more room here than usual
            if (fits(before, old_)) return with(State::Other);
        }
        const bool good = fits(before, old_);
        Values best = old_;
        if (good ? !more(best) : !less(best)) return with(state_);
        std::vector<Values> lighter;
        for (size_t i = 0; i < kLooks.size(); i++) {
            const Look& l = kLooks[i];
            if (l.option == std::string(kSharp) && !best[kShadows]) continue;
            for (size_t s = l.steps.size(); s-- > 0 && l.steps[s] > best[l.option] && !b_.late();) {
                Values better = best;
                better[l.option] = l.steps[s];
                const Load t = measure(better, false, 60 + (int)(20 * i / kLooks.size()), 80);
                if (!b_.shown(better)) {
                    out_.memory = true;
                    continue;
                }
                if (!fits(t, better)) continue;
                lighter.push_back(best);
                best = better;
                break;
            }
        }
        // the device is warm now
        for (bool warm = true; best != old_ || !good; warm = false) {
            const Load t = b_.measure(best, warm, 80, 97);
            if (!t.whole) return with(State::Failed);
            if (fits(t, best)) break;
            if (!lighter.empty()) {
                best = lighter.back();
                lighter.pop_back();
            } else if (good) {
                best = old_;
            } else {
                const int* at = std::lower_bound(std::begin(kScales), std::end(kScales), scale(best) / kSame);
                if (at == std::begin(kScales)) return close(State::Lightest, best);
                set_scale(best, at[-1]);
            }
            if (b_.late()) break;
        }
        return close(State::Found, best);
    }

    bool fits(const Load& l, const Values& v) const { return l.whole && all(l, v) <= limit_ + 1e-6; }

private:
    static constexpr double kMissed = dynres::Controller::kMissed, kHeld = 0.98;

    double share(double of) const { return of * 1000 / w_.target; }
    static bool missed(const World& w) { return w.played.fps < kMissed * w.target; }

    Report with(State s) {
        out_.state = s;
        return out_;
    }
    Report close(State s, Values& best) {
        if (same(scale(best), scale(old_))) best[kTv] = old_.at(kTv);
        if (same(pad_scale(best), pad_scale(old_))) best[kPad] = old_.at(kPad);
        for (const auto& [name, value] : best)
            if (old_.at(name) != value) out_.values[name] = value;
        out_.memory = out_.memory || !b_.shown(old_);
        return with(s == State::Found && out_.values.empty() ? State::Same : s);
    }

    double scale(const Values& v) const { return v.at(kTv) ? v.at(kTv) : w_.tv_display; }
    double pad_scale(const Values& v) const { return v.at(kPad) ? v.at(kPad) : w_.pad_display; }
    static bool same(double a, double b) { return a < b * kSame && b < a * kSame; }

    // Both displays' pictures equally sharp: the GamePad's gets the same share of its display's lines
    void set_scale(Values& v, int tv) const {
        v[kTv] = tv;
        if (!w_.two) return;
        const double share = std::min(1.0, scale(v) / w_.tv_display);
        v[kPad] = 0;
        for (int s : kScales)
            if (s >= kOriginal && s < w_.pad_display / kSame && s >= share * w_.pad_display / kSame) {
                v[kPad] = s;
                break;
            }
    }

    double between(const Values& v) const { return !w_.between ? 0 : w_.played.between_fixed + w_.played.between_sized * scale(v) * scale(v) / 1e4; }
    double all(const Load& l, const Values& v) const { return l.ms + between(v); }

    bool room_for(const Values& v) {
        if (scale(v) <= scale(old_) * kSame) return true;
        const Memory m = b_.memory();
        const double grow = scale(v) / m.scale;
        // the pictures of the size before are given back only after the new ones are there
        return m.room < 0 || m.room >= m.line + m.pictures * grow * grow;
    }

    // The settings of now hold: only better ones, never a lower value of any
    bool more(Values& best) {
        Values full = old_;
        for (const Look& l : kLooks) full[l.option] = std::max(full[l.option], l.game);
        std::vector<int> scales = {old_.at(kTv)};
        for (int s : kScales)
            if (s > scale(old_) * kSame && s <= w_.tv_display * kSame) scales.push_back(s);
        if (w_.tv_display > (scales.back() ? scales.back() : w_.tv_display) * kSame) scales.push_back(0);
        if (highest(full, scales, 40)) best = full;
        else if (!failed_) highest(best, scales, 60);
        return !failed_;
    }

    // They do not hold
    bool less(Values& best) {
        Values light = old_;
        for (const Look& l : kLooks) light[l.option] = l.steps.front();
        set_scale(light, kScales[0]);
        const Load t = measure(light, false, 20, 25);
        if (!t.whole) return give_up(State::Failed);
        if (!fits(t, light)) {
            // the graphics chip alone would be fast enough
            if (t.gpu > 0 && t.gpu + between(light) <= limit_) return give_up(State::Processor);
            close(State::Lightest, light);
            return give_up(State::Lightest);
        }
        for (const Look& l : kLooks) best[l.option] = l.game;
        std::vector<int> scales;
        for (int s : kScales)
            if (s >= kOriginal && s <= w_.tv_display * kSame) scales.push_back(s);
        if (scales.empty() || w_.tv_display > scales.back() * kSame) scales.push_back(0);
        if (highest(best, scales, 45)) return true;
        if (failed_) return false;
        best = light;
        highest(best, {50, 75, kOriginal}, 60);
        return !failed_;
    }
    bool give_up(State s) {
        state_ = s;
        failed_ = true;
        return false;
    }

    bool highest(Values& best, const std::vector<int>& scales, int to) {
        const Values start = best;
        const auto at = [&](size_t i) {
            Values v = start;
            set_scale(v, scales[i]);
            if (same(scale(v), scale(old_))) v[kTv] = old_.at(kTv), v[kPad] = old_.at(kPad);
            // a sharper TV picture never costs the GamePad's sharpness
            else if (scale(v) > scale(old_) && pad_scale(v) < pad_scale(old_)) v[kPad] = old_.at(kPad);
            return v;
        };
        size_t low = 0, high = scales.size(), refused = high;  // below low: holds; from high on: does not
        while (low < high) {
            const size_t mid = (low + high) / 2;
            const Values v = at(mid);
            bool holds = room_for(v);
            if (!holds) refused = mid;
            else {
                const Load t = measure(v, false, to - 15, to);
                if (!t.whole) return give_up(State::Failed);
                holds = fits(t, v);
            }
            if (holds) low = mid + 1;
            else high = mid;
        }
        out_.memory = low < scales.size() && refused == low;
        if (low) best = at(low - 1);
        return low > 0;
    }

    Load measure(const Values& v, bool warm, int from, int to) {
        if (const auto it = done_.find(v); it != done_.end()) return it->second;
        return done_[v] = b_.measure(v, warm, from, to);
    }

    const Values old_;
    const World w_;
    Bench& b_;
    double limit_;  // ms
    Report out_;
    std::map<Values, Load> done_;
    State state_ = State::Failed;
    bool failed_ = false;
};

}  // namespace best_settings
