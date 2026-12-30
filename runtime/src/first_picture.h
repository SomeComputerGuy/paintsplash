#pragma once
#include <atomic>
#include <cstdint>

namespace first_picture {
constexpr int kPatience = 60;

class First {
public:
    void presented(uint64_t frame, bool drawn, bool whole, unsigned window) {
        if (window != window_.load(std::memory_order_relaxed) || frame_.load(std::memory_order_relaxed) || !drawn) return;
        if (whole || partial_.fetch_add(1, std::memory_order_relaxed) + 1 >= kPatience) frame_.store(frame, std::memory_order_relaxed);
    }

    void again() {
        window_.fetch_add(1, std::memory_order_relaxed);
        frame_.store(0, std::memory_order_relaxed);
        partial_.store(0, std::memory_order_relaxed);
    }

    unsigned window() const { return window_.load(std::memory_order_relaxed); }

    bool shown(uint64_t finished) const {
        const uint64_t frame = frame_.load(std::memory_order_relaxed);
        return frame && finished >= frame;
    }

private:
    std::atomic<uint64_t> frame_{0};
    std::atomic<unsigned> window_{0};
    std::atomic<int> partial_{0};
};
}
