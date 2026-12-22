#include <aaudio/AAudio.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <cstring>
#include <mutex>
#include <thread>

#include "audio_out.h"
#include "runtime.h"

namespace audio {
namespace {

constexpr int kCapacity = 1 << 15;  // frames (~680 ms)
// Android output paths buffer more than CoreAudio; a little more headroom avoids underruns when
// the device asks for its larger bursts
constexpr int kTarget = kRate * 60 / 1000;

int16_t g_ring[kCapacity * 2];
std::atomic<uint32_t> g_read{0}, g_write{0};
std::atomic<bool> g_started{false};
std::atomic<bool> g_active{false};  // a stream exists and consumes the ring
std::atomic<bool> g_paused{false};
std::atomic<bool> g_flush{false};   // consumer skips everything queued (a save state was loaded)
std::mutex& g_stream_mutex = *new std::mutex;
AAudioStream* g_stream = nullptr;
std::atomic<float> g_gain{1.0f};
std::atomic<float> g_boost{1.0f};
constexpr float kCeiling = 31000.0f;
constexpr float kRelease = 2.1e-4f;
float g_limit = 1.0f;
std::atomic<bool> g_gamepad_sounds{true};
std::atomic<float> g_gamepad_gain{1.0f};

std::atomic<uint64_t> g_underrun{0}, g_dropped{0};

FILE* g_dump = nullptr;
uint32_t g_dump_frames = 0;

void write_wav_header() {
    uint32_t data = g_dump_frames * 4;
    uint8_t h[44];
    auto u32 = [&](int o, uint32_t v) { memcpy(h + o, &v, 4); };
    auto u16 = [&](int o, uint16_t v) { memcpy(h + o, &v, 2); };
    memcpy(h, "RIFF", 4);
    u32(4, 36 + data);
    memcpy(h + 8, "WAVEfmt ", 8);
    u32(16, 16);
    u16(20, 1);
    u16(22, 2);
    u32(24, kRate);
    u32(28, kRate * 4);
    u16(32, 4);
    u16(34, 16);
    memcpy(h + 36, "data", 4);
    u32(40, data);
    long pos = ftell(g_dump);
    fseek(g_dump, 0, SEEK_SET);
    fwrite(h, 1, 44, g_dump);
    fseek(g_dump, pos, SEEK_SET);
    fflush(g_dump);
}

std::atomic<int32_t> g_burst{0}, g_xruns{0};

void grow_on_xrun(AAudioStream* s) {
    int32_t x = AAudioStream_getXRunCount(s);
    if (x <= g_xruns.load(std::memory_order_relaxed)) return;
    g_xruns.store(x, std::memory_order_relaxed);
    int32_t size = AAudioStream_getBufferSizeInFrames(s), cap = AAudioStream_getBufferCapacityInFrames(s);
    if (size < cap) AAudioStream_setBufferSizeInFrames(s, std::min(cap, size + g_burst.load(std::memory_order_relaxed)));
}

aaudio_data_callback_result_t render(AAudioStream* stream, void*, void* data, int32_t frames) {
    grow_on_xrun(stream);
    auto* out = (int16_t*)data;
    uint32_t r = g_read.load(std::memory_order_relaxed), w = g_write.load(std::memory_order_acquire);
    if (g_flush.exchange(false)) r = w;
    uint32_t avail = w - r, n = std::min<uint32_t>(avail, (uint32_t)frames);
    if (n) {
        uint32_t start = r & (kCapacity - 1);
        uint32_t first = std::min<uint32_t>(n, kCapacity - start);
        memcpy(out, g_ring + start * 2, first * 4);
        if (n > first) memcpy(out + first * 2, g_ring, (n - first) * 4);
    }
    const float volume = g_gain.load(std::memory_order_relaxed);
    const float boost = g_boost.load(std::memory_order_relaxed);
    if (boost != 1.0f) {
        const float gain = volume * boost;
        for (uint32_t i = 0; i < n; i++) {
            float l = out[i * 2] * gain, r = out[i * 2 + 1] * gain;
            float peak = std::max(std::fabs(l), std::fabs(r));
            g_limit = std::min(peak > kCeiling ? kCeiling / peak : 1.0f, g_limit + (1.0f - g_limit) * kRelease);
            out[i * 2] = (int16_t)(l * g_limit);
            out[i * 2 + 1] = (int16_t)(r * g_limit);
        }
    } else if (volume != 1.0f)
        for (uint32_t i = 0; i < n * 2; i++) out[i] = (int16_t)(out[i] * volume);
    if (n < (uint32_t)frames) {  // underrun: silence
        memset(out + n * 2, 0, (frames - n) * 4);
        g_underrun += frames - n;
    }
    g_read.store(r + n, std::memory_order_release);
    return AAUDIO_CALLBACK_RESULT_CONTINUE;
}

void open_or_retry();

// the device went away (headphones unplugged, Bluetooth switch): reopen on another thread, as
// AAudio requires
void on_error(AAudioStream* stream, void*, aaudio_result_t err) {
    if (err != AAUDIO_ERROR_DISCONNECTED) return;
    std::thread([stream] {
        std::lock_guard<std::mutex> lk(g_stream_mutex);
        if (g_stream != stream) return;
        AAudioStream_close(g_stream);
        g_stream = nullptr;
        g_active = false;
        LOG("[audio] output disconnected, reopening");
        if (!g_paused) open_or_retry();
    }).detach();
}

void open_stream() {  // g_stream_mutex held
    if (g_stream) return;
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
            if (g_stream || g_paused) return;
        }
    }).detach();
}

}  // namespace

void init() {
    if (g_started.exchange(true)) return;
    if (const char* p = getenv("PAINTSPLASH_AUDIO_DUMP")) {
        g_dump = fopen(p, "wb");
        if (g_dump) {
            write_wav_header();
            fseek(g_dump, 44, SEEK_SET);
        }
    }
    if (const char* v = getenv("PAINTSPLASH_AUDIO_VOLUME")) { float e = (float)atof(v); g_gain = std::isfinite(e) ? std::clamp(e, 0.0f, 1.0f) : 1.0f; }
    if (const char* e = getenv("PAINTSPLASH_AUDIO_GAMEPAD_SOUNDS")) g_gamepad_sounds = strcmp(e, "0") != 0;
    if (const char* e = getenv("PAINTSPLASH_AUDIO_GAMEPAD_VOLUME")) { char* end = nullptr; float v = std::strtof(e, &end); g_gamepad_gain = end != e && std::isfinite(v) ? std::clamp(v, 0.0f, 1.0f) : 1.0f; }
    if (getenv("PAINTSPLASH_NO_AUDIO")) return;
    std::lock_guard<std::mutex> lk(g_stream_mutex);
    if (!g_paused) open_or_retry();
}

void push(const int16_t* stereo, int frames) {
    static int32_t logged_xruns = 0;
    if (int32_t x = g_xruns.load(std::memory_order_relaxed); x != logged_xruns) {
        logged_xruns = x;
        std::unique_lock<std::mutex> lk(g_stream_mutex, std::try_to_lock);
        if (lk && g_stream) LOG("[audio] device underruns %d, buffer now %d frames", x, AAudioStream_getBufferSizeInFrames(g_stream));
    }
    if (g_dump) {
        fwrite(stereo, 4, frames, g_dump);
        g_dump_frames += frames;
        if (g_dump_frames % kRate < (uint32_t)frames) write_wav_header();  // keep the file valid about once a second
    }
    if (!g_active) return;
    uint32_t w = g_write.load(std::memory_order_relaxed), r = g_read.load(std::memory_order_acquire);
    if (w - r + frames > kCapacity) {  // device stalled: drop rather than overwrite
        g_dropped += frames;
        return;
    }
    if (frames > 0) {
        uint32_t start = w & (kCapacity - 1);
        uint32_t first = std::min<uint32_t>((uint32_t)frames, kCapacity - start);
        memcpy(g_ring + start * 2, stereo, first * 4);
        if ((uint32_t)frames > first) memcpy(g_ring, stereo + first * 2, ((uint32_t)frames - first) * 4);
    }
    g_write.store(w + frames, std::memory_order_release);
}

// without a device the AX thread paces itself as if the queue sat at its target
int buffered_frames() {
    if (!g_active) return kTarget;
    return (int)(g_write.load(std::memory_order_acquire) - g_read.load(std::memory_order_acquire));
}

int target_frames() { return kTarget; }

void flush() { g_flush = true; }

void stats(uint64_t& underrun, uint64_t& dropped) {
    underrun = g_underrun;
    dropped = g_dropped;
}

void set_paused(bool paused) {
    std::lock_guard<std::mutex> lk(g_stream_mutex);
    g_paused = paused;
    if (!g_stream) {
        if (!paused && g_started && !getenv("PAINTSPLASH_NO_AUDIO")) open_or_retry();
        return;
    }
    if (paused) {
        g_active = false;
        AAudioStream_requestPause(g_stream);
        g_flush = true;
    } else {
        g_flush = true;
        if (g_active) return;
        if (AAudioStream_requestStart(g_stream) == AAUDIO_OK) {
            g_active = true;
            return;
        }
        AAudioStream_close(g_stream);
        g_stream = nullptr;
        open_or_retry();
    }
}

void set_boost_db(int db) { g_boost = std::pow(10.0f, std::clamp(db, 0, 15) / 20.0f); }
bool gamepad_sounds() { return g_gamepad_sounds.load(); }
float gamepad_sounds_volume() { return g_gamepad_gain.load(); }
bool gamepad_sounds_from_env() { return getenv("PAINTSPLASH_AUDIO_GAMEPAD_SOUNDS") != nullptr; }
bool gamepad_sounds_volume_from_env() { return getenv("PAINTSPLASH_AUDIO_GAMEPAD_VOLUME") != nullptr; }

}  // namespace audio
