#include <SDL3/SDL.h>

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <mutex>

#include "audio_out.h"
#include "audio_queue.h"
#include "runtime.h"

namespace audio {
namespace {

constexpr int kTarget = kRate * 60 / 1000;

std::mutex& g_stream_mutex = *new std::mutex;
SDL_AudioStream* g_stream = nullptr;
std::atomic<bool> g_started{false}, g_active{false};

void SDLCALL render(void*, SDL_AudioStream* stream, int wanted, int) {
    int16_t frames[512 * 2];
    for (int left = (wanted + 3) / 4; left > 0;) {
        const int n = std::min(left, 512);
        queue::pull(frames, n);
        SDL_PutAudioStreamData(stream, frames, n * 4);
        left -= n;
    }
}

}  // namespace

void init() {
    if (g_started.exchange(true)) return;
    queue::init();
    if (getenv("PAINTSPLASH_NO_AUDIO")) return;
    std::lock_guard<std::mutex> lk(g_stream_mutex);
    SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, "512");
    const SDL_AudioSpec spec{SDL_AUDIO_S16, 2, kRate};
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO) || !(g_stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, render, nullptr))) {
        LOG("[audio] no sound: %s", SDL_GetError());
        return;
    }
    SDL_AudioSpec device{};
    int frames = 0;
    SDL_GetAudioDeviceFormat(SDL_GetAudioStreamDevice(g_stream), &device, &frames);
    g_active = SDL_ResumeAudioStreamDevice(g_stream);
    LOG("[audio] %s output started (%d Hz, %d channels, %d frames)", SDL_GetCurrentAudioDriver(), device.freq, device.channels, frames);
}

void push(const int16_t* stereo, int frames) {
    queue::dump(stereo, frames);
    if (g_active) queue::put(stereo, frames);
}

int buffered_frames() { return g_active ? queue::size() : kTarget; }

int target_frames() { return kTarget; }

void set_paused(bool paused) {
    std::lock_guard<std::mutex> lk(g_stream_mutex);
    if (!g_stream) return;
    flush();
    if (paused) {
        g_active = false;
        SDL_PauseAudioStreamDevice(g_stream);
    } else {
        g_active = SDL_ResumeAudioStreamDevice(g_stream);
    }
}

}  // namespace audio
