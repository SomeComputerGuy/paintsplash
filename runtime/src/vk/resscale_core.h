// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <utility>

namespace gfx::resscale {

enum class Which { None, Tv, Drc };

inline bool format_in(uint32_t format, const uint32_t* list, size_t n) {
    for (size_t i = 0; i < n; i++)
        if (list[i] == format) return true;
    return false;
}

inline Which match(uint32_t w, uint32_t h, uint32_t format, uint32_t tileMode, uint32_t slices, bool isDepth, bool depthCapable) {
    static const uint32_t kTvFormats[] = {0x011, 0x816, 0x41a, 0x81e, 0x810, 0x21a, 0x806, 0x201, 0x001, 0x207, 0x01a};
    static const uint32_t kDrcFormats[] = {0x011, 0x816, 0x41a, 0x81e, 0x810, 0x21a, 0x01a};
    if (slices != 1) return Which::None;
    if (isDepth) {
        if (!depthCapable) return Which::None;
        if (w == 1280 && h == 720) return Which::Tv;
        if ((w == 854 || w == 864) && h == 480) return Which::Drc;
        return Which::None;
    }
    if (w == 1280 && h == 720) {
        if (tileMode == 1) return Which::None;
        return format_in(format, kTvFormats, sizeof kTvFormats / sizeof kTvFormats[0]) ? Which::Tv : Which::None;
    }
    if ((w == 854 || w == 864) && h == 480) {
        return format_in(format, kDrcFormats, sizeof kDrcFormats / sizeof kDrcFormats[0]) ? Which::Drc : Which::None;
    }
    return Which::None;
}

inline float auto_scale(uint32_t gw, uint32_t gh, float ax, float ay, uint32_t pw, uint32_t ph, bool letterboxed = false) {
    if (!gw || !gh || !pw || !ph) return 1.0f;
    float x = (float)pw / ((float)gw * ax), y = (float)ph / ((float)gh * ay);
    float s = letterboxed ? std::min(x, y) : std::max(x, y);
    return std::min(4.0f, std::max(0.25f, s));
}

inline float effective(float mode, uint32_t gw, uint32_t gh, float ax, float ay, uint32_t pw, uint32_t ph,
                       bool letterboxed = false) {
    if (!(mode > 0.0f)) return auto_scale(gw, gh, ax, ay, pw, ph, letterboxed);
    return mode;
}

inline std::pair<uint32_t, uint32_t> scaled_size(uint32_t gw, uint32_t gh, float scale, float ax, float ay) {
    uint32_t w = std::max<uint32_t>(1, (uint32_t)lroundf((float)gw * scale * ax));
    uint32_t h = std::max<uint32_t>(1, (uint32_t)lroundf((float)gh * scale * ay));
    return {w, h};
}

}
