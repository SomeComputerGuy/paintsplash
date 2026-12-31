// The decisions of "Find the best settings" (best_settings.h), apart from the renderer: what is measured comes from a Bench.
#pragma once
#include <algorithm>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "best_settings.h"
#include "dynres_core.h"

namespace best_settings {

struct Load {
    double ms = 0, gpu = 0;  // a picture, and the graphics chip's part of it (0: it has no clock)
    bool whole = true;       // nothing was missing in the pictures
};

// Per picture of the game, from the last second of play (last_pictures.h). It may already be another moment than the paused
// picture: where the two disagree, the picture counts.
struct Played {
    bool current = false;  // at this place, with the settings of now
    double steady = 0, faster_half = 0;  // pictures a second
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

    static bool played(const World& w) {
        const Played& p = w.played;
        return p.current && p.steady > 0 && p.faster_half > 0 && (!w.between || p.between_fixed + p.between_sized > 0);
    }

    Report run() {
        if (!played(w_)) return with(State::Later);
        const Load before = measure(old_, true, 0, 20);
        if (!before.whole) return with(State::Failed);
        const double now = all(before, old_);
        if (w_.played.steady >= kHeld * w_.target && w_.played.scale * kSame >= scale(old_) && now <= share(kHeld)) limit_ = std::max(limit_, now);
        if (w_.played.faster_half < dynres::Controller::kMissed * w_.target) {
            if (fits(before, old_)) limit_ = share(dynres::Controller::kUpShare);  // play needs more room here than usual
            const bool game = w_.played.game >= share(dynres::kMostOfPicture);
            if (game || fits(before, old_)) {
                const Values light = lightest();
                const Load t = measure(light, false, 20, 25);
                if (!t.whole) return with(State::Failed);
                if (game) return with(State::Processor);
                if (1000 / w_.played.faster_half - (now - all(t, light)) > share(1)) return with(State::Other);
            }
        }
        const bool good = fits(before, old_);
        Values best = old_;
        if (good ? !more(best) : !less(best)) return with(state_);
        std::vector<Values> lighter;
        add_looks(best, lighter);
        // the device is warm now
        const Values light = lightest();
        std::optional<int> found;  // the resolution before it went down
        double slower = 0;         // the time of a picture one resolution higher, 0 when not known
        bool again = false;
        for (bool warm = true; best != old_ || !good; warm = false) {
            const Load t = b_.measure(best, warm, 80, 97);
            if (!t.whole) return with(State::Failed);
            if (fits(t, best)) {
                if (!std::exchange(again, false)) break;
                const Values holds = best;
                add_looks(best, lighter);
                if (best == holds) break;
                continue;
            }
            if (!lighter.empty()) {
                best = lighter.back();
                lighter.pop_back();
            } else if (good) {
                best = old_;
            } else if (is_lightest(best)) {
                if (chip_alone(t, best)) return with(State::Processor);
                return close(State::Lightest, best);
            } else {
                const double took = all(t, best);
                const bool helps = !slower || took * kSame < slower, lowest = scale(best) <= kScales[0] * kSame;
                if (!found) found = best[kTv];
                slower = took;
                if (helps && !lowest) {
                    set_scale(best, std::lower_bound(std::begin(kScales), std::end(kScales), scale(best) / kSame)[-1]);
                } else if (!plain(best)) {
                    // fewer pixels do not help, or there are no fewer: the lighter look instead
                    best = light;
                    set_scale(best, *found);
                    slower = 0;
                    again = true;
                } else {
                    best = light;
                }
            }
            if (b_.late()) best = good ? old_ : light, lighter.clear(), again = false;
        }
        return close(State::Found, best);
    }

    bool fits(const Load& l, const Values& v) const { return l.whole && all(l, v) <= limit_ + 1e-6; }

private:
    static constexpr double kHeld = 0.98;  // of the rate; a picture that takes more of its time than this does not hold it

    // One after the other, `lighter` gets the values before each
    void add_looks(Values& best, std::vector<Values>& lighter) {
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
    }

    double share(double of) const { return of * 1000 / w_.target; }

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

    Values lightest() const {
        Values v = old_;
        for (const Look& l : kLooks) v[l.option] = l.steps.front();
        set_scale(v, kScales[0]);
        return v;
    }
    static bool plain(const Values& v) {
        return std::all_of(kLooks.begin(), kLooks.end(), [&](const Look& l) { return v.at(l.option) == l.steps.front(); });
    }
    bool is_lightest(const Values& v) const { return plain(v) && scale(v) <= kScales[0] * kSame; }
    // The graphics chip would be fast enough, only the processor's part of the drawing is not
    bool chip_alone(const Load& l, const Values& v) const { return l.gpu > 0 && l.gpu + between(v) <= limit_; }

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
        const Values light = lightest();
        Load t = measure(light, false, 20, 25);
        if (t.whole && !fits(t, light)) t = done_[light] = b_.measure(light, false, 25, 30);
        if (!t.whole) return give_up(State::Failed);
        if (!fits(t, light)) {
            if (chip_alone(t, light)) return give_up(State::Processor);
            Values offer = light;
            close(State::Lightest, offer);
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
        if (failed_ || scale(best) >= scale(old_)) return !failed_;
        // fewer pixels are no offer when they save nothing
        Values full = best;
        full[kTv] = old_.at(kTv), full[kPad] = old_.at(kPad);
        const Load all_pixels = measure(full, false, 55, 60);
        if (fits(all_pixels, full) && all(all_pixels, full) <= all(measure(best, false, 55, 60), best) * kSame) best = full;
        return true;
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
