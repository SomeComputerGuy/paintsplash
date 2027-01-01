// The decisions of "Find the best settings" (best_settings.h), apart from the renderer: what is measured comes from a Bench.
#pragma once
#include <algorithm>
#include <cstdint>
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
    bool refused = false;    // the renderer had no memory for one of the settings
};

// Per picture of the game, from the last second of play (last_pictures.h)
struct Played {
    bool current = false;  // at this place, with the settings of now
    double steady = 0;     // pictures a second
    double game = 0;       // the game's own thread at work, without its waits; 0 when not known
    double between_fixed = 0, between_sized = 0;  // pictures in between: the part that does not follow the resolution, the other at 100 %
    uint64_t place = 0;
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
    std::vector<float> with;  // the frame rate and every setting that decides how long a picture takes
    Played played;
};

// A whole search and what it began with
struct Answer {
    Values now;
    World world;
    double ms = 0;                  // a picture with `now`
    std::optional<Values> refused;  // there was no memory for them
    Report report;
};
using Answers = std::vector<Answer>;  // the newest last, one for a place and its settings

struct Bench {
    virtual ~Bench() = default;
    virtual Load measure(const Values& v, bool warm, int from, int to) = 0;  // percent of the whole search
    virtual Memory memory() = 0;  // read now
    virtual bool late() = 0;      // no new tries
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

// Play that held the rate can only lead to equal or higher values, a search after any other only to equal or lower ones. Play held, was at the
// edge, or missed; one or two late pictures more or less must never turn the advice round, so near the lines a lower resolution is only one step lower.
// The same picture can take a tenth longer in one search than in the next, at the same clock of the graphics chip. So an answer stays for its
// place and settings until the picture takes clearly more or less time, play misses the rate in another way, the advised values no longer fit, or
// there is memory for what was refused.
class Search {
public:
    Search(const Values& now, const World& w, Bench& b, Answers& answers) : old_(now), w_(w), b_(b), answers_(answers) {}

    static bool played(const World& w) {
        const Played& p = w.played;
        return p.current && p.steady > 0 && (!w.between || p.between_fixed + p.between_sized > 0);
    }

    Report run() {
        const Report r = search();
        if (again_ || missing_ || r.state == State::Later || r.state == State::Failed || r.state == State::Other) return r;
        std::erase_if(answers_, [&](const Answer& a) { return same_question(a); });
        if (answers_.size() == kAnswers) answers_.erase(answers_.begin());
        answers_.push_back({old_, w_, first_, refused_, r});
        return r;
    }

private:
    Report search() {
        if (!played(w_)) return with(State::Later);
        const Load before = measure(old_, 0, 20, true);
        if (!before.whole) return with(State::Failed);
        first_ = now_ = all(before, old_);
        if (const auto a = std::ranges::find_if(answers_, [&](const Answer& x) { return same_question(x); }); a != answers_.end() && (again_ = still_true(*a))) return a->report;
        chip_ = before.gpu > 0 ? before.gpu + between(old_) : now_;
        const double rate = w_.played.steady / w_.target;
        const bool held = rate >= kHeld;  // also when dynamic resolution did it: a lower one would only take the sharp moments away
        missed_ = missed(w_);
        const bool easy = now_ <= share(kEasy);
        limit_ = share(missed_ ? kEasy : kMost);
        up_ = held && easy;
        if (easy && !held && (!missed_ || game_fits(w_))) return with(State::Other);
        if (!easy && !missed_ && (held || now_ <= limit_)) return with(kept());
        low_ = high_ = old_;
        if (up_) {
            if (before.refused) refused_ = old_;
            for (const Look& l : kLooks) high_[l.option] = std::max(old_.at(l.option), l.steps.back());
            if (w_.tv_display > scale(old_) * kSame) {
                const auto exact = std::find_if(std::begin(kScales), std::end(kScales), [&](int s) { return same(s, w_.tv_display); });
                high_[kTv] = exact == std::end(kScales) ? 0 : *exact;
            }
        } else {
            for (const Look& l : kLooks) low_[l.option] = l.steps.front();
            if (!old_.at(kShadows)) low_[kSharp] = old_.at(kSharp);  // changes nothing without shadows
            int lower = kScales[0];
            for (int s : kScales)
                if (near_rate(w_) && s * kStep < scale(old_)) lower = s;
            low_ = at(low_, lower);
            const Load light = measure(low_, 20, 30);
            if (!light.whole) return with(State::Failed);
            if (const auto end = without_reach(all(light, low_))) return *end;
        }
        for (bool warm = true;; warm = false) {
            const Values best = pick();
            if (best == old_) return with(missing_ ? State::Failed : State::Same);
            // the device is warm now: what does not fit any more is not picked again
            const Load t = done_[best] = b_.measure(best, warm, 80, 97);
            if (fits(t, best)) return close(State::Found, best);
            missing_ |= !t.whole;
            if (best != low_) continue;
            if (!t.whole) return with(State::Failed);
            done_ = {{low_, t}};
            if (const Load again = measure(old_, 80, 97); again.whole) now_ = all(again, old_);
            if (const auto end = without_reach(all(t, best))) return *end;
        }
    }

    // One step takes at least 40 % of the pixels away; play that had kNear of its rate needs no more
    static constexpr double kHeld = 0.98, kNear = 0.80, kStep = 1.3, kMost = dynres::kMostOfPicture, kEasy = dynres::Controller::kUpShare, kHardly = 1.05, kSwing = 1.15;
    static constexpr size_t kAnswers = 16;

    static bool missed(const World& w) { return w.played.steady / w.target < dynres::Controller::kMissed; }
    static bool near_rate(const World& w) { return w.played.steady / w.target >= kNear; }
    static bool game_fits(const World& w) { return w.played.game <= 1000.0 / w.target; }

    bool same_question(const Answer& a) const {
        const World& w = a.world;
        return a.now == old_ && w.played.place == w_.played.place && w.with == w_.with && w.two == w_.two && same(w.tv_display, w_.tv_display) && same(w.pad_display, w_.pad_display);
    }
    bool still_true(const Answer& a) {
        if (first_ >= a.ms * kSwing || a.ms >= first_ * kSwing || missed(a.world) != missed(w_)) return false;
        if (missed(w_) && (near_rate(a.world) != near_rate(w_) || game_fits(a.world) != game_fits(w_))) return false;
        if (a.refused && room_for(*a.refused) && !measure(*a.refused, 20, 60).refused) return false;
        if (a.report.state != State::Found) return true;
        Values best = old_;
        for (const auto& [name, value] : a.report.values) best[name] = value;
        if (!room_for(best)) return false;
        const Load t = measure(best, 60, 97);
        return t.whole && !(t.refused && a.report.values.contains(kSharp)) && all(t, best) <= share(kMost * kHardly);
    }

    double share(double of) const { return of * 1000 / w_.target; }
    State kept() const { return now_ > share(1 / kHeld) ? State::Heavier : State::Edge; }
    bool fits(const Load& l, const Values& v) const { return l.whole && all(l, v) <= limit_; }

    // The end of the search when lower settings do not bring the rate; `light` ms a picture with the lightest it may offer
    std::optional<Report> without_reach(double light) {
        if (light > limit_) limit_ = share(kMost);
        const double game = w_.played.game;
        const bool holds = light <= limit_ && game_fits(w_);
        if (holds && now_ > limit_) return std::nullopt;
        if (!missed_) return with(kept());
        if (holds) return with(State::Other);
        limit_ = std::max(game, light * kHardly);  // then the graphics are not the slower part, or as fast as they get
        const bool more = scale(low_) > kScales[0] * kSame && game_fits(w_);  // lower ones could still do it
        if (now_ > limit_) return close(more ? State::Step : State::Lightest, pick());
        return with(!game_fits(w_) && chip_ <= game ? State::Processor : State::Lightest);
    }

    // The best values from low_ to high_ that fit; low_ when none does
    Values pick() {
        Values best = low_, look = low_;
        for (const Look& l : kLooks) look[l.option] = std::clamp(l.game, low_.at(l.option), high_.at(l.option));
        if (!highest(best, look, kOriginal)) highest(best, low_, 0);
        for (size_t i = 0; i < kLooks.size(); i++) {
            const Look& l = kLooks[i];
            if (l.option == std::string(kSharp) && !best[kShadows]) continue;
            for (size_t s = l.steps.size(); s-- > 0 && l.steps[s] > best[l.option];) {
                if (l.steps[s] > high_[l.option]) continue;
                Values better = best;
                better[l.option] = l.steps[s];
                const Load t = measure(better, 60 + (int)(20 * i / kLooks.size()), 80);
                if (t.refused && up_) refused_ = better;
                else if (!t.refused && fits(t, better)) best = better;
            }
        }
        return best;
    }

    // The highest resolution of at least `from` percent that fits with these looks
    bool highest(Values& best, const Values& look, double from) {
        std::vector<Values> tries;
        const auto add = [&](int tv) {
            const Values v = at(look, tv);
            if (scale(v) * kSame >= from && (tries.empty() || scale(v) > scale(tries.back()) * kSame)) tries.push_back(v);
        };
        add(low_[kTv]);
        for (int s : kScales)
            if (s > scale(low_) && s * kSame < scale(high_)) add(s);
        add(high_[kTv]);
        size_t low = 0, high = tries.size();  // below low: holds; from high on: does not
        while (low < high) {
            const size_t mid = (low + high) / 2;
            const bool room = done_.contains(tries[mid]) || room_for(tries[mid]);
            if (!room) refused_ = tries[mid];
            if (room && fits(measure(tries[mid], 30, 60), tries[mid])) best = tries[mid], low = mid + 1;
            else high = mid;
        }
        return low > 0;
    }

    Values at(Values v, int tv) const {
        v[kTv] = tv, v[kPad] = old_.at(kPad);
        if (same(scale(v), scale(old_))) v[kTv] = old_.at(kTv);
        else if (w_.two) {
            // both displays' pictures equally sharp: the GamePad's gets the same share of its display's lines
            const double lines = std::min(1.0, scale(v) / w_.tv_display) * w_.pad_display / kSame;
            const auto pad = std::find_if(std::begin(kScales), std::end(kScales), [&](int s) { return s >= kOriginal && s >= lines; });
            v[kPad] = pad == std::end(kScales) || *pad >= w_.pad_display / kSame ? 0 : *pad;
            if (same(pad_scale(v), pad_scale(old_)) || (scale(v) > scale(old_)) != (pad_scale(v) > pad_scale(old_))) v[kPad] = old_.at(kPad);
        }
        return v;
    }

    double scale(const Values& v) const { return v.at(kTv) ? v.at(kTv) : w_.tv_display; }
    double pad_scale(const Values& v) const { return v.at(kPad) ? v.at(kPad) : w_.pad_display; }
    static bool same(double a, double b) { return a < b * kSame && b < a * kSame; }

    double between(const Values& v) const { return !w_.between ? 0 : w_.played.between_fixed + w_.played.between_sized * scale(v) * scale(v) / 1e4; }
    double all(const Load& l, const Values& v) const { return l.ms + between(v); }

    bool room_for(const Values& v) {
        if (scale(v) <= scale(old_) * kSame) return true;
        const Memory m = b_.memory();
        const double grow = scale(v) / m.scale;
        // the pictures of the size before are given back only after the new ones are there
        return m.room < 0 || m.room >= m.line + m.pictures * grow * grow;
    }

    Load measure(const Values& v, int from, int to, bool warm = false) {
        if (const auto it = done_.find(v); it != done_.end()) return it->second;
        const Load t = b_.late() ? Load{.whole = false} : b_.measure(v, warm, from, to);
        missing_ |= !t.whole;
        return done_[v] = t;
    }

    Report with(State s) {
        out_.state = s;
        out_.memory = refused_.has_value();
        return out_;
    }
    Report close(State s, const Values& best) {
        for (const auto& [name, value] : best)
            if (old_.at(name) != value) out_.values[name] = value;
        return with(s);
    }

    const Values old_;
    const World w_;
    Bench& b_;
    Answers& answers_;
    std::optional<Values> refused_;
    Values low_, high_;
    bool missed_ = false, up_ = false, missing_ = false, again_ = false;
    double first_ = 0, now_ = 0, chip_ = 0, limit_ = 0;  // ms
    std::map<Values, Load> done_;
    Report out_;
};

}  // namespace best_settings
