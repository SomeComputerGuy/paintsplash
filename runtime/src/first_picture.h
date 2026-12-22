#pragma once
#include <atomic>
#include <cstdint>

namespace first_picture {
constexpr int kPatience = 60;

class First {
public:
    void presented(uint64_t frame, bool drawn, bool whole) {
        if (frame_.load(std::memory_order_relaxed) || !drawn) return;
        if (whole || ++partial_ >= kPatience) frame_.store(frame, std::memory_order_relaxed);
    }

    bool shown(uint64_t finished) const {
        const uint64_t frame = frame_.load(std::memory_order_relaxed);
        return frame && finished >= frame;
    }

private:
    std::atomic<uint64_t> frame_{0};
    int partial_ = 0;
};
}
