#pragma once

namespace sound_volume {
extern const char* const kPatch;
void set_music(int percent);
void set_effects(int percent);
void set_background(int percent);
float gain(int percent);
float music();
}
