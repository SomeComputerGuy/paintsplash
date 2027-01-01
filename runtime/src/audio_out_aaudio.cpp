#include <aaudio/AAudio.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <cstring>
#include <ctime>
#include <mutex>
#include <thread>

#include "audio_out.h"
#include "audio_queue.h"
#include "runtime.h"

namespace jni {
void surround_sound(bool on);
}

namespace audio {
namespace {

// Android output paths buffer more than CoreAudio; a little more headroom avoids underruns when
// the device asks for its larger bursts
constexpr int kTarget = kRate * 60 / 1000;

std::atomic<bool> g_started{false};
std::atomic<bool> g_active{false};  // a stream exists and consumes the ring
std::atomic<bool> g_paused{false};
std::mutex& g_stream_mutex = *new std::mutex;
AAudioStream* g_stream = nullptr;
std::atomic<int32_t> g_burst{0}, g_xruns{0};
// with surround sound SurroundSound.java has the word: it plays 5.1 itself or gives the sound back for stereo
bool g_wanted_pause = false;       // by the game; with g_stream_mutex
std::atomic<bool> g_testing{false};
bool g_surround = false;          // with g_stream_mutex
std::atomic<bool> g_track{false};  // it plays
std::atomic<bool> g_background{false};
bool g_pulls = false;             // with g_stream_mutex; not while the app is in the background
bool g_heard = false;             // the game, in the last step pulled
constexpr int kSettled = kRate * 5;  // frames played before the delay is worth a line
int g_until_report = 0;           // of the stereo stream; with g_stream_mutex

void grow_on_xrun(AAudioStream* s) {
    int32_t x = AAudioStream_getXRunCount(s);
    if (x <= g_xruns.load(std::memory_order_relaxed)) return;
    g_xruns.store(x, std::memory_order_relaxed);
    int32_t size = AAudioStream_getBufferSizeInFrames(s), cap = AAudioStream_getBufferCapacityInFrames(s);
    if (size < cap) AAudioStream_setBufferSizeInFrames(s, std::min(cap, size + g_burst.load(std::memory_order_relaxed)));
}

// the same line for stereo and 5.1, to compare them on one device
void log_delay(const char* kind, int64_t in_device, int buffer, int underruns) {
    const int device = (int)(in_device * 1000 / kRate), waiting = queue::size() * 1000 / kRate;
    LOG("[audio] delay of %s: %d ms (%d ms in our queue, %d ms in the device), buffer %d frames, underruns %d", kind, waiting + device, waiting, device, buffer, underruns);
}

aaudio_data_callback_result_t render(AAudioStream* stream, void*, void* data, int32_t frames) {
    grow_on_xrun(stream);
    auto* out = (int16_t*)data;
    queue::pull(out, frames, 2);
    return AAUDIO_CALLBACK_RESULT_CONTINUE;
}

void open_or_retry();

// The device went away (headphones unplugged, Bluetooth switch) or did not answer in time: after any
// error AAudio asks for no more sound. Reopen on another thread, as it requires.
void on_error(AAudioStream* stream, void*, aaudio_result_t err) {
    std::thread([stream, err] {
        std::lock_guard<std::mutex> lk(g_stream_mutex);
        if (g_stream != stream) return;
        AAudioStream_close(g_stream);
        g_stream = nullptr;
        g_active = false;
        LOG("[audio] output ended (%s), reopening", AAudio_convertResultToText(err));
        if (!g_paused) open_or_retry();
    }).detach();
}

void open_stream() {  // g_stream_mutex held
    if (g_stream || g_track) return;
    AAudioStreamBuilder* b = nullptr;
    if (AAudio_createStreamBuilder(&b) != AAUDIO_OK) {
        LOG("[audio] AAudio unavailable");
        return;
    }
    AAudioStreamBuilder_setFormat(b, AAUDIO_FORMAT_PCM_I16);
    AAudioStreamBuilder_setChannelCount(b, 2);
    AAudioStreamBuilder_setSampleRate(b, kRate);
    const char* low = getenv("PAINTSPLASH_AUDIO_LOW_LATENCY");
    AAudioStreamBuilder_setPerformanceMode(b, low && strcmp(low, "0") != 0 ? AAUDIO_PERFORMANCE_MODE_LOW_LATENCY : AAUDIO_PERFORMANCE_MODE_NONE);
    AAudioStreamBuilder_setSharingMode(b, AAUDIO_SHARING_MODE_SHARED);
    AAudioStreamBuilder_setUsage(b, AAUDIO_USAGE_GAME);
    AAudioStreamBuilder_setContentType(b, AAUDIO_CONTENT_TYPE_MUSIC);
    AAudioStreamBuilder_setDataCallback(b, render, nullptr);
    AAudioStreamBuilder_setErrorCallback(b, on_error, nullptr);
    aaudio_result_t r = AAudioStreamBuilder_openStream(b, &g_stream);
    AAudioStreamBuilder_delete(b);
    if (r != AAUDIO_OK) {
        LOG("[audio] cannot open output stream: %s", AAudio_convertResultToText(r));
        g_stream = nullptr;
        return;
    }
    // the device may run at another rate (AAudio resamples since Android 10); the burst size tells
    // how much it pulls at a time
    int32_t burst = std::max<int32_t>(AAudioStream_getFramesPerBurst(g_stream), 1);
    g_burst = burst;
    g_xruns = 0;
    AAudioStream_setBufferSizeInFrames(g_stream, std::max(burst * 2, (kRate * 20 / 1000 + burst - 1) / burst * burst));
    if ((r = AAudioStream_requestStart(g_stream)) != AAUDIO_OK) {
        LOG("[audio] cannot start output stream: %s", AAudio_convertResultToText(r));
        AAudioStream_close(g_stream);
        g_stream = nullptr;
        return;
    }
    g_active = true;
    g_until_report = kSettled;
    LOG("[audio] AAudio output started (%d Hz stereo, burst %d frames, buffer %d)", AAudioStream_getSampleRate(g_stream), burst,
        AAudioStream_getBufferSizeInFrames(g_stream));
}

void open_or_retry() {  // g_stream_mutex held
    open_stream();
    if (g_stream) return;
    std::thread([] {
        for (int i = 0; i < 20; i++) {
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
            std::lock_guard<std::mutex> lk(g_stream_mutex);
            if (!g_stream && !g_paused) open_stream();
            if (g_stream || g_paused || g_track) return;
        }
    }).detach();
}

}  // namespace

void init() {
    if (g_started.exchange(true)) return;
    queue::init();
    if (getenv("PAINTSPLASH_NO_AUDIO")) return;
    std::lock_guard<std::mutex> lk(g_stream_mutex);
    if (g_surround) jni::surround_sound(true);
    else if (!g_paused) open_or_retry();
}

void set_surround(bool on) {
    std::lock_guard<std::mutex> lk(g_stream_mutex);
    if (g_surround == on) return;
    g_surround = on;
    queue::keep_short(on);
    jni::surround_sound(on);
}

int channels() { return g_track ? 6 : 2; }

bool surround_runs() {
    std::lock_guard<std::mutex> lk(g_stream_mutex);
    return g_started && !g_background && !getenv("PAINTSPLASH_NO_AUDIO");
}

void surround_taken(int frames) {
    std::lock_guard<std::mutex> lk(g_stream_mutex);
    g_pulls = frames > 0;
    g_heard = false;
    if (frames <= 0) {
        if (g_track.exchange(false)) {
            g_active = false;
            LOG("[audio] 5.1 output ended");
        }
        if (g_started && !g_paused && !getenv("PAINTSPLASH_NO_AUDIO")) open_or_retry();
        return;
    }
    if (g_stream) AAudioStream_close(g_stream);
    g_stream = nullptr;
    g_track = true;
    queue::clear();
    g_active = !g_paused;
    LOG("[audio] 5.1 output started (AudioTrack, buffer %d frames)", frames);
}

bool surround_pull(int16_t* out, int frames) {
    if (!g_track) return false;
    if (g_background) {
        std::lock_guard<std::mutex> lk(g_stream_mutex);
        if (g_background) {
            g_pulls = g_active = false;
            return false;
        }
    }
    const bool plays = g_active;
    if (!g_heard && (!plays || queue::size() < frames)) {
        if (!plays) queue::clear();
        memset(out, 0, sizeof(int16_t) * 6 * frames);
        return true;
    }
    queue::pull(out, frames, 6);
    if (plays != g_heard)
        for (int i = 0; i < frames * 6; i++) out[i] = (int16_t)(out[i] * (plays ? i / 6 : frames - 1 - i / 6) / frames);
    g_heard = plays;
    return true;
}

void surround_delay(int frames, int buffer, int underruns) { log_delay("5.1", frames, buffer, underruns); }

void push(const int16_t* pcm, int frames, int channels, bool test) {
    if (test != g_testing) return;
    static int32_t logged_xruns = 0;
    if (int32_t x = g_xruns.load(std::memory_order_relaxed); x != logged_xruns) {
        logged_xruns = x;
        std::unique_lock<std::mutex> lk(g_stream_mutex, std::try_to_lock);
        if (lk && g_stream) {
            LOG("[audio] device underruns %d, buffer now %d frames", x, AAudioStream_getBufferSizeInFrames(g_stream));
            g_until_report = kSettled;
        }
    }
    if (std::unique_lock<std::mutex> lk(g_stream_mutex, std::try_to_lock); lk && g_stream && g_active && g_until_report > 0 && (g_until_report -= frames) <= 0) {
        int64_t frame = 0, at = 0;
        if (AAudioStream_getTimestamp(g_stream, CLOCK_MONOTONIC, &frame, &at) == AAUDIO_OK) {
            timespec now{};
            clock_gettime(CLOCK_MONOTONIC, &now);
            const int64_t played = frame + (now.tv_sec * 1000000000LL + now.tv_nsec - at) * kRate / 1000000000LL;
            log_delay("stereo", AAudioStream_getFramesWritten(g_stream) - played, AAudioStream_getBufferSizeInFrames(g_stream), logged_xruns);
        }
    }
    queue::dump(pcm, frames, channels);
    if (g_active) queue::put(pcm, frames, channels);
}

// without a device the AX thread paces itself as if the queue sat at its target
int buffered_frames() {
    if (!g_active) return target_frames();
    return queue::size();
}

int target_frames() { return kTarget; }

static void pause(bool paused) {  // g_stream_mutex held
    g_paused = paused;
    if (g_track) {
        g_active = g_pulls && !paused;
        return;
    }
    if (g_surround && !paused) {
        flush();
        g_active = false;
        if (g_stream) AAudioStream_close(g_stream);
        g_stream = nullptr;
        jni::surround_sound(true);
        return;
    }
    if (!g_stream) {
        if (!paused && g_started && !getenv("PAINTSPLASH_NO_AUDIO")) open_or_retry();
        return;
    }
    if (paused) {
        g_active = false;
        AAudioStream_requestPause(g_stream);
        flush();
    } else {
        flush();
        if (g_active) return;
        // a callback that meets the pause ends AudioTrack's callback thread (Android 11), and a
        // restarted stream then stays silent: a new one each time
        AAudioStream_close(g_stream);
        g_stream = nullptr;
        open_or_retry();
    }
}

void set_paused(bool paused, bool background) {
    std::lock_guard<std::mutex> lk(g_stream_mutex);
    const bool back = g_background.exchange(background) && !background;
    g_wanted_pause = paused;
    if (const bool now = paused && !g_testing; now != g_paused) pause(now);
    if (back && g_surround) jni::surround_sound(true);
}

void set_test(bool on) {
    std::lock_guard<std::mutex> lk(g_stream_mutex);
    g_testing = on;
    if (const bool paused = g_wanted_pause && !on; paused != g_paused) pause(paused);
    else flush();
}

bool running() { return g_active; }

}  // namespace audio
