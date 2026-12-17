// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <cstdint>
namespace game_clock {
class Clock {
    int64_t anchor_ = 0, extra_ = 0;
    unsigned rate_ = 1;
public:
    int64_t now(int64_t host) const { return host + extra_ + (host - anchor_) * (rate_ - 1); }
    unsigned rate() const { return rate_; }
    int64_t delay(int64_t host, int64_t target) const {
        const int64_t left = target - now(host);
        return left > 0 ? (left + rate_ - 1) / rate_ : 0;
    }
};
struct Sample { int64_t host, guest; unsigned rate; };
Sample sample();
unsigned rate();
bool shifted();
}
