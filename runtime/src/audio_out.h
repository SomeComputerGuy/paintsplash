// Host audio output: 48 kHz s16, stereo or 5.1 (SDL on computers, AAudio and for 5.1 AudioTrack on Android), fed by the AX frame thread.
#pragma once
#include <cstdint>

namespace audio {

constexpr int kRate = 48000;

void init();                                    // opens the default output device (safe to call twice)
#if !defined(__ANDROID__)
void end();                                     // before SDL_Quit: nothing here uses SDL's output any more
#endif
void set_surround(bool on);                     // the setting; 5.1 goes out when the device takes it
int channels();                                 // what the device gets now: 2 or 6
void push(const int16_t* pcm, int frames, int channels, bool test = false);  // interleaved, order as in audio_queue.h
void set_test(bool on);                         // speaker_test.h: only its sound goes out, also while the game is paused
bool running();                                 // the device takes sound now
int buffered_frames();                          // frames queued for the device
int target_frames();                            // latency the producer should aim for
void stats(uint64_t& underrun, uint64_t& dropped);  // frames of silence inserted / frames discarded
void set_paused(bool paused, bool background);  // stops the device (the mix keeps running); 5.1 on Android goes on with silence and the menu's sound until the app is in the background
void flush();                                   // drop what is queued (a save state was loaded)
void set_boost_db(int db);
void set_muted(bool on);
bool gamepad_sounds();
float gamepad_sounds_volume();
void set_gamepad_volume(float gain);

#if defined(__ANDROID__)
// SurroundSound.java
bool surround_runs();                           // sound is wanted now, if only the menu's
void surround_taken(int frames);                // it plays 5.1 with a buffer of this size; 0: stereo is played here
bool surround_pull(int16_t* out, int frames);   // silence while paused; false: stop, the app is in the background
void surround_delay(int frames, int buffer, int underruns);  // frames between here and the loudspeaker output, its buffer now
#endif

}  // namespace audio
