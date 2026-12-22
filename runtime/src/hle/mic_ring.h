#pragma once
#include <algorithm>
#include <cstdint>

// The GamePad microphone's ring of 32 kHz samples as the game reads it: it fills as the guest's time goes on, all of
// it with one level. The game only measures how loud it is (the Megaphone card): samples above 312 count as loud
// (CheckMegaphoneMic, 025CB098), those below 1024 are silent when it plays them back.
struct MicRing {
    static constexpr uint32_t kRate = 32000;
    static constexpr int16_t kLoud = 600;

    uint32_t size = 0, available = 0, read = 0;
    bool open = false;
    uint64_t opened = 0, last = 0;

    void start(uint64_t now) {
        open = true;
        available = read = 0;
        opened = last = now;
    }

    void stop() { open = false; }

    template <class Put> void fill(uint64_t now, uint64_t ticks_per_sec, bool loud, Put put) {
        if (!open || !size || now <= last) return;
        uint64_t made = (now - last) * kRate / ticks_per_sec;
        last = made >= size ? now : last + made * ticks_per_sec / kRate;
        uint32_t n = (uint32_t)std::min<uint64_t>(made, size - available);
        for (uint32_t i = 0; i < n; i++) put((read + available + i) % size, loud ? kLoud : 0);
        available += n;
    }

    void consume(uint32_t n) {
        n = std::min(n, available);
        if (size) read = (read + n) % size;
        available -= n;
    }
};
