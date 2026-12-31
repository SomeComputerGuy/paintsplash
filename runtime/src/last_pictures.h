// The game's pictures of the last second of play at one place, for "Find the best settings" (best_search.h).
#pragma once
#include <algorithm>
#include <cstddef>
#include <deque>

class LastPictures {
public:
    static constexpr double kSpan = 1000;  // ms

    // game_ms: what the game's own thread worked for it, 0 when not known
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
    double game() const {
        double all = 0;
        for (const Picture& p : all_) all += p.game;
        return all / (double)all_.size();
    }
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
