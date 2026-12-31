// Six channels for hle/ax.cpp out of the game's front and rear channels and the share of the front that comes from stereo streams.
//
// The rear gets the part of the streams that differs between left and right, the centre what is alike in both, the bass
// channel a part of the low band. All of it is taken out of the channels it comes from and nothing is delayed, so a receiver
// that mixes centre (0.707) and rear (0.707) into left and right gets the stereo sound back.
#pragma once
#include <cstdint>

namespace surround_mix {

enum Out { kLeft, kRight, kCentre, kBass, kRearLeft, kRearRight, kOut };  // order of WAV, SDL and Android
constexpr float kFold = 0.70710678f;
constexpr float kToRear = 0.5f, kOtherSide = 0.5f, kToCentre = 0.25f, kToBass = 0.3f;
constexpr float kBassLevel = 0.31622777f;  // receivers play the bass channel 10 dB louder
constexpr float kLowPass = 0.0130045f;     // two poles at 100 Hz, 48 kHz

struct State {
    float once[5] = {}, twice[5] = {};
};

// game: front left, front right, rear left, rear right, centre, bass; streams: left, right; all in 16 bit steps
template <int kFrames> void spread(const int32_t (&game)[6][kFrames], const int32_t (&streams)[2][kFrames], float (&out)[kFrames][kOut], State& state) {
    State s = state;
    for (int i = 0; i < kFrames; i++) {
        const float l = float(streams[0][i]), r = float(streams[1][i]);
        const float rear_l = kToRear * (l - kOtherSide * r), rear_r = kToRear * (r - kOtherSide * l);
        const float left = float(game[0][i]) - kFold * rear_l, right = float(game[1][i]) - kFold * rear_r, centre = kToCentre * (left + right);
        float x[5] = {left - kFold * centre, right - kFold * centre, centre + float(game[4][i]), float(game[2][i]) + rear_l, float(game[3][i]) + rear_r};
        for (int c = 0; c < 5; c++) {
            s.once[c] += kLowPass * (x[c] - s.once[c]) + 1e-15f;
            s.twice[c] += kLowPass * (s.once[c] - s.twice[c]) + 1e-15f;
            x[c] -= kToBass * s.twice[c];
        }
        const float low = s.twice[0] + s.twice[1] + s.twice[2] + s.twice[3] + s.twice[4];
        out[i][kLeft] = x[0];
        out[i][kRight] = x[1];
        out[i][kCentre] = x[2];
        out[i][kBass] = float(game[5][i]) + kToBass * kBassLevel * low;
        out[i][kRearLeft] = x[3];
        out[i][kRearRight] = x[4];
    }
    state = s;
}

}  // namespace surround_mix
