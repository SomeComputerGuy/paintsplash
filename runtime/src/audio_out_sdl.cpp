#include <SDL3/SDL.h>

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <mutex>
#include <string>
#include <thread>

#include "audio_out.h"
#include "audio_queue.h"
#include "desktop/menu_audio.h"
#include "platform.h"
#include "runtime.h"

namespace audio {
namespace {

constexpr int kTarget = kRate * 60 / 1000;

std::mutex& g_stream_mutex = *new std::mutex;
SDL_AudioStream* g_stream = nullptr;
std::atomic<bool> g_started{false}, g_active{false};

std::atomic<int> g_channels{2};
std::atomic<bool> g_surround{false};
bool g_paused = false, g_wanted_pause = false, g_watched = false;  // with g_stream_mutex
std::atomic<bool> g_testing{false};

void SDLCALL render(void* channels_of_stream, SDL_AudioStream* stream, int wanted, int) {
    const int channels = (int)(intptr_t)channels_of_stream, size = channels * 2;
    int16_t frames[512 * 6];
    for (int left = (wanted + size - 1) / size; left > 0;) {
        const int n = std::min(left, 512);
        queue::pull(frames, n, channels);
        SDL_PutAudioStreamData(stream, frames, n * size);
        left -= n;
    }
}

struct Output {
    std::string name;
    int channels = 0;
    bool operator==(const Output&) const = default;
};

Output output() {
    const SDL_AudioDeviceID id = g_stream ? SDL_GetAudioStreamDevice(g_stream) : SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
    SDL_AudioSpec spec{};
    const char* const name = SDL_GetAudioDeviceName(id);
    return {name ? name : "", SDL_GetAudioDeviceFormat(id, &spec, nullptr) ? spec.channels : 0};
}

// SDL tells how many channels a device really has only as long as nobody has opened it: later it repeats what was asked for
void open_stream() {  // g_stream_mutex held
    g_active = false;
    if (g_stream) SDL_DestroyAudioStream(g_stream);
    g_stream = nullptr;
    int channels = 2;
    std::unique_lock<std::mutex> nobody_else;
    if (g_surround) {
        nobody_else = desktop::menu_audio::let_go();
        if (output().channels >= 6) channels = 6;
    }
    for (; channels; channels = channels == 6 ? 2 : 0) {
        const SDL_AudioSpec spec{SDL_AUDIO_S16, channels, kRate};
        if ((g_stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, render, (void*)(intptr_t)channels))) break;
    }
    if (!g_stream) {
        LOG("[audio] no sound: %s", SDL_GetError());
        return;
    }
    g_channels = channels;
    SDL_AudioSpec device{};
    int frames = 0;
    SDL_GetAudioDeviceFormat(SDL_GetAudioStreamDevice(g_stream), &device, &frames);
    if (!g_paused) g_active = SDL_ResumeAudioStreamDevice(g_stream);
    LOG("[audio] %s output started (%d Hz, %d channels, %d frames)%s", SDL_GetCurrentAudioDriver(), device.freq, device.channels, frames,
        g_surround ? channels == 6 ? ", surround sound" : ", surround sound needs six channels: stereo" : "");
}

// headphones, another output, a receiver switched off or on: ask again
void watch(Output opened) {
    platform::set_thread_name("sound output");
    Output last = opened;
    for (;;) {
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        std::lock_guard<std::mutex> lk(g_stream_mutex);
        if (!g_surround) {
            g_watched = false;
            return;
        }
        const Output now = output();
        if (now != opened && now == last) {
            LOG("[audio] the output changed");  // its name can hold that of its owner
            open_stream();
            opened = last = output();
        } else {
            last = now;
        }
    }
}

void start_watch() {  // g_stream_mutex held
    if (g_watched || !g_surround) return;
    g_watched = true;
    std::thread(watch, output()).detach();
}

}  // namespace

void init() {
    if (g_started.exchange(true)) return;
    queue::init();
    if (getenv("PAINTSPLASH_NO_AUDIO")) return;
    std::lock_guard<std::mutex> lk(g_stream_mutex);
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        LOG("[audio] no sound: %s", SDL_GetError());
        return;
    }
    open_stream();
    start_watch();
}

void set_surround(bool on) {
    std::lock_guard<std::mutex> lk(g_stream_mutex);
    queue::keep_short(on);
    if (g_surround.exchange(on) == on || !g_stream) return;
    open_stream();
    start_watch();
}

void end() {
    std::lock_guard<std::mutex> lk(g_stream_mutex);
    g_surround = g_active = false;
    if (g_stream) SDL_DestroyAudioStream(g_stream);
    g_stream = nullptr;
}

int channels() { return g_channels; }

void push(const int16_t* pcm, int frames, int channels, bool test) {
    if (test != g_testing) return;
    queue::dump(pcm, frames, channels);
    if (g_active) queue::put(pcm, frames, channels);
}

int buffered_frames() { return g_active ? queue::size() : kTarget; }

int target_frames() { return kTarget; }

static void pause(bool paused) {  // g_stream_mutex held
    g_paused = paused;
    if (!g_stream) return;
    flush();
    if (paused) {
        g_active = false;
        SDL_PauseAudioStreamDevice(g_stream);
    } else {
        g_active = SDL_ResumeAudioStreamDevice(g_stream);
    }
}

void set_paused(bool paused, bool) {
    std::lock_guard<std::mutex> lk(g_stream_mutex);
    g_wanted_pause = paused;
    if (const bool now = paused && !g_testing; now != g_paused) pause(now);
}

void set_test(bool on) {
    std::lock_guard<std::mutex> lk(g_stream_mutex);
    g_testing = on;
    if (const bool paused = g_wanted_pause && !on; paused != g_paused) pause(paused);
    else flush();
}

bool running() { return g_active; }

}  // namespace audio
