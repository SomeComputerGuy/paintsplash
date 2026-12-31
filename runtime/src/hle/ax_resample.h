// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0.
// If a copy of the MPL was not distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// Rate conversion for hle/ax.cpp, from ZeldaWWHDRecomp (runtime/src/hle/ax_resample.h).
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace ax_resample {

// Voices: 4 taps and 64 phases as in the DSP, but not its own table: the numbers are a windowed sinc. Taps are oldest first, the point lies between the second and third.
constexpr int kPhases = 64;
using Taps = std::array<std::array<float, 4>, kPhases>;

inline Taps make_taps(double cutoff) {
    Taps t{};
    for (int p = 0; p < kPhases; p++) {
        double h[4], sum = 0;
        for (int k = 0; k < 4; k++) {
            const double x = k - 1 - double(p) / kPhases, a = M_PI * cutoff * x;
            h[k] = (std::fabs(a) < 1e-12 ? 1.0 : std::sin(a) / a) * 0.5 * (1 + std::cos(M_PI * x / 2));
            sum += h[k];
        }
        for (int k = 0; k < 4; k++) t[p][k] = float(h[k] / sum);
    }
    return t;
}

// width: 0 the source's whole band, 1 three quarters of it, 2 half
inline const Taps& taps(int width) {
    static const Taps t[3] = {make_taps(1.0), make_taps(0.75), make_taps(0.5)};
    return t[width];
}

// 32 to 48 kHz: low-pass at 15 kHz (Kaiser, beta 8), 3 phases of 24 taps, oldest sample first
constexpr int kUpTaps = 24;
using UpTaps = std::array<std::array<float, kUpTaps>, 3>;

inline double bessel_i0(double x) {
    double sum = 1, term = 1;
    for (int k = 1; k < 40; k++) sum += term *= (x / (2 * k)) * (x / (2 * k));
    return sum;
}

inline UpTaps make_up_taps() {
    constexpr int n = 3 * kUpTaps;
    constexpr double beta = 8, cutoff = 15000.0 / 96000.0;
    double h[n];
    for (int j = 0; j < n; j++) {
        const double m = j - (n - 1) / 2.0, r = 2.0 * j / (n - 1) - 1;
        h[j] = std::sin(2 * M_PI * cutoff * m) / (M_PI * m) * bessel_i0(beta * std::sqrt(std::max(0.0, 1 - r * r)));
    }
    UpTaps t{};
    for (int p = 0; p < 3; p++) {
        double sum = 0;
        for (int k = 0; k < kUpTaps; k++) sum += h[p + 3 * k];
        for (int k = 0; k < kUpTaps; k++) t[p][kUpTaps - 1 - k] = float(h[p + 3 * k] / sum);
    }
    return t;
}

using UpHistory = std::array<float, kUpTaps - 1>;

template <int kIn> void upsample(const int32_t* in, int32_t* out, UpHistory& history, int shift) {
    static_assert(kIn % 2 == 0 && kIn >= kUpTaps);
    static const UpTaps t = make_up_taps();
    float x[kUpTaps - 1 + kIn];
    std::copy(history.begin(), history.end(), x);
    for (int i = 0; i < kIn; i++) x[kUpTaps - 1 + i] = float(in[i]);
    for (int m = 0; m < kIn * 3 / 2; m++) {
        const float *c = t[2 * m % 3].data(), *s = x + 2 * m / 3;
        float sum[4] = {};
        for (int k = 0; k < kUpTaps; k += 4)
            for (int l = 0; l < 4; l++) sum[l] += c[k + l] * s[k + l];
        out[m] = int32_t(std::clamp(sum[0] + sum[1] + sum[2] + sum[3], -2147483648.0f, 2147483520.0f)) >> shift;
    }
    std::copy(x + kIn, x + kIn + kUpTaps - 1, history.begin());
}

}  // namespace ax_resample
