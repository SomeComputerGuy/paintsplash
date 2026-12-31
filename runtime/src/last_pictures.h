// The game's pictures of the last second of play at one place, for "Find the best settings" (best_search.h).
#pragma once
#include <algorithm>
#include <cstddef>
#include <deque>

class LastPictures {
public:
    static constexpr double kSpan = 1000;  // ms

    // game_ms: what the game's own thread has worked so far, 0 when not known
    void add(double ms, double game_ms, double scale) {
        all_.push_back({ms, game_ms, scale});
        span_ += ms;
        while (span_ - all_.front().ms >= kSpan) {
            span_ -= all_.front().ms;
            all_.pop_front();
        }
    }
    void clear() {
        all_.clear();
        span_ = 0;
    }
    bool enough() const { return span_ >= kSpan && all_.size() > 2; }

    // Pictures a second without the slowest one: opening the menu costs one too
    double steady() const {
        double longest = 0;
        for (const Picture& p : all_) longest = std::max(longest, p.ms);
        return (double)(all_.size() - 1) * 1000 / (span_ - longest);
    }
    // Of the older and the newer half the faster one: below the rate only when both are
    double faster_half() const {
        double newer = 0;
        size_t n = 0;
        while (newer < span_ / 2) newer += all_[all_.size() - ++n].ms;
        const double older = span_ - newer;
        return std::max((double)n * 1000 / newer, older > 0 ? (double)(all_.size() - n) * 1000 / older : 0.0);
    }
    double game() const { return all_.front().game > 0 ? (all_.back().game - all_.front().game) / (double)(all_.size() - 1) : 0; }
    double scale() const {
        double lowest = all_.front().scale;
        for (const Picture& p : all_) lowest = std::min(lowest, p.scale);
        return lowest;
    }

private:
    struct Picture {
        double ms, game, scale;
    };
    std::deque<Picture> all_;
    double span_ = 0;
};
