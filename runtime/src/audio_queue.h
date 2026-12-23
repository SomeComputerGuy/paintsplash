#pragma once
#include <cstdint>

namespace audio::queue {

void init();
void put(const int16_t* stereo, int frames);
void pull(int16_t* out, int frames);
int size();
void dump(const int16_t* stereo, int frames);

}  // namespace audio::queue
