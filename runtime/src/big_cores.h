// SPDX-License-Identifier: MPL-2.0
#pragma once
#include <algorithm>
#include <bit>
#include <cstdint>

namespace big_cores {

template <class May>
uint64_t pick(const long (&maxFrequency)[64], May&& may) {
    long slowest = 0;
    for (long f : maxFrequency)
        if (f > 0 && (!slowest || f < slowest)) slowest = f;
    uint64_t big = 0;
    for (int c = 0; c < 64; c++)
        if (maxFrequency[c] > slowest && may(c)) big |= uint64_t(1) << c;
    return std::popcount(big) >= 2 ? big : 0;
}

}
