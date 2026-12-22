#pragma once
#include <chrono>
#include <cstdint>

namespace drc_arrival {
enum State : int { kBusy = -1, kWaiting, kHanded, kShown };
constexpr int kOldPictures = 90;
constexpr std::chrono::milliseconds kSilence{1000};

class Arrival {
public:
    using Time = std::chrono::steady_clock::time_point;

    uint32_t presented(bool right, uint32_t size, uint64_t generation, uint64_t frame, bool timed) {
        if (generation != generation_) {
            generation_ = generation;
            size_ = 0;
            old_ = 0;
        }
        if (!right && old_ < kOldPictures) {
            old_++;
            size_ = 0;
            return 0;
        }
        if (size != size_) {
            size_ = size;
            frame_ = frame;
            first_ = 0;
            finished_ = {};
            shown_ = false;
        }
        if (!timed || shown_ || !size_) return 0;
        last_++;
        if (!first_) first_ = last_;
        return last_;
    }

    bool reported(uint32_t id) {
        if (shown_ || !first_ || id < first_) return false;
        return shown_ = true;
    }

    State look(uint64_t finished, Time now, uint32_t size, uint64_t generation) {
        if (!size_ || size != size_ || generation != generation_) return kWaiting;
        if (shown_) return kShown;
        if (finished < frame_) return kWaiting;
        if (finished_ == Time{}) finished_ = now;
        shown_ = now - finished_ >= kSilence;
        return shown_ ? kShown : kHanded;
    }

    bool timed() const { return first_ && !shown_; }

private:
    uint32_t size_ = 0, first_ = 0, last_ = 0;
    uint64_t frame_ = 0, generation_ = 0;
    int old_ = 0;
    bool shown_ = false;
    Time finished_{};
};
}
