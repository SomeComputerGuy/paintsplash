// Six channels for hle/ax.cpp out of the game's front and rear channels and the share of the front that comes from stereo streams.
//
// What is alike in left and right (mid) goes to the front and the centre, from streams a little to the rear as well; what
// differs (side) stays in front, from streams it also goes to the rear. For each of them the squares of the shares add up to 1:
// in a room, where the sound of several speakers adds up as power, six speakers are as loud as two. No speaker gets clearly
// more than in stereo either: only a peak that is already at the limit can be cut a little more, by the filter of the low band. A receiver that mixes centre and rear into two speakers without lowering
// them (each x 0.707) plays 0 to 3.5 dB louder than stereo. Nothing is delayed.
#pragma once
#include <cstdint>

namespace surround_mix {

enum Out { kLeft, kRight, kCentre, kBass, kRearLeft, kRearRight, kOut };  // order of WAV, SDL and Android
constexpr float kHalf = 0.70710678f;

struct Shares {
    float front, centre, rear;
    constexpr float power() const { return front * front + centre * centre + rear * rear; }
};
constexpr Shares kStreamMid{0.847f, 0.463f, 0.262f}, kStreamSide{0.768f, 0, 0.641f}, kEffectMid{0.877f, 0.480f, 0};
constexpr float kBassLeft = 0.7f, kBassTaken = 0.71414284f;  // of the low band's mid: in its speakers, in the bass channel
constexpr bool whole(float power) { return power > 0.997f && power < 1.003f; }
static_assert(whole(kStreamMid.power()) && whole(kStreamSide.power()) && whole(kEffectMid.power()) && whole(kBassLeft * kBassLeft + kBassTaken * kBassTaken));

constexpr float kBassLevel = 0.31622777f;  // receivers play the bass channel 10 dB louder
constexpr float kPole60 = 0.0078233f, kPole100 = 0.0130045f;  // 48 kHz; one pole at 60 Hz here and two at 100 Hz there keep the power whole

struct State {
    float streams = 0, effects = 0, once = 0, twice = 0;
};

// game: front left, front right, rear left, rear right, centre, bass; streams: left, right; all in 16 bit steps
template <int kFrames> void spread(const int32_t (&game)[6][kFrames], const int32_t (&streams)[2][kFrames], float (&out)[kFrames][kOut], State& state) {
    State s = state;
    for (int i = 0; i < kFrames; i++) {
        const float l = float(streams[0][i]), r = float(streams[1][i]), l2 = float(game[0][i]) - l, r2 = float(game[1][i]) - r;
        float mid = 0.5f * (l + r), mid2 = 0.5f * (l2 + r2);
        const float side = 0.5f * (l - r), side2 = 0.5f * (l2 - r2);
        s.streams += kPole60 * (mid - s.streams) + 1e-15f;
        s.effects += kPole60 * (mid2 - s.effects) + 1e-15f;
        s.once += kPole100 * (mid + mid2 - s.once) + 1e-15f;
        s.twice += kPole100 * (s.once - s.twice) + 1e-15f;
        mid -= (1 - kBassLeft) * s.streams;
        mid2 -= (1 - kBassLeft) * s.effects;
        const float front = kStreamMid.front * mid + kEffectMid.front * mid2, front_side = kStreamSide.front * side + side2;
        const float rear = kStreamMid.rear * mid, rear_side = kStreamSide.rear * side;
        out[i][kLeft] = front + front_side;
        out[i][kRight] = front - front_side;
        out[i][kCentre] = 2 * kHalf * (kStreamMid.centre * mid + kEffectMid.centre * mid2) + float(game[4][i]);
        out[i][kBass] = 2 * kHalf * kBassTaken * kBassLevel * s.twice + float(game[5][i]);
        out[i][kRearLeft] = rear + rear_side + float(game[2][i]);
        out[i][kRearRight] = rear - rear_side + float(game[3][i]);
    }
    state = s;
}

// back to two channels: streams come out as they went in, the game's own sounds in front 1 to 1.5 dB lower
inline void fold(const int16_t (&six)[kOut], float (&two)[2]) {
    constexpr float kMidRear = 0.7f, kMid = (1 - kMidRear * kStreamMid.rear) / (kStreamMid.front + kStreamMid.centre);
    constexpr float kSide = 0.9f, kSideRear = (1 - kSide * kStreamSide.front) / kStreamSide.rear;
    constexpr float kLow = (1 - kBassLeft) / (2 * kHalf * kBassTaken * kBassLevel);
    const float mid = 0.5f * (kMid * float(six[kLeft] + six[kRight]) + kMidRear * float(six[kRearLeft] + six[kRearRight])) + kMid * kHalf * float(six[kCentre]) + kLow * float(six[kBass]);
    const float side = 0.5f * (kSide * float(six[kLeft] - six[kRight]) + kSideRear * float(six[kRearLeft] - six[kRearRight]));
    two[0] = mid + side;
    two[1] = mid - side;
}

// The game's sound library turns a sound down while it mixes for surround sound: to 0.8 far left or far right, not at all in the
// middle (both sides get 0.707). Here from the powers it gives to the left and to the right.
inline float library_turned_down(float left, float right) {
    const float more = left > right ? left : right;
    return more > 0 ? 0.64f + 0.36f * (left + right - more) / more : 1.0f;  // as power
}

}  // namespace surround_mix
