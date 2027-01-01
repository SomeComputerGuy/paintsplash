#pragma once
#include <cstdint>

namespace audio::queue {

void init();
// channels: 2, or 6 as front left, front right, centre, bass, rear left, rear right. What was put as six comes out folded down for two.
void put(const int16_t* pcm, int frames, int channels);
void pull(int16_t* out, int frames, int channels);
void clear();  // by the one who pulls
int size();
void keep_short(bool on);  // an output that starts late, as a receiver does, leaves no lasting delay behind
void dump(const int16_t* pcm, int frames, int channels);

}  // namespace audio::queue
