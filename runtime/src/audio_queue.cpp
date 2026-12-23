#include "audio_queue.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "audio_out.h"

namespace audio {
namespace {

constexpr int kCapacity = 1 << 15;  // frames (~680 ms)

int16_t g_ring[kCapacity * 2];
std::atomic<uint32_t> g_read{0}, g_write{0};
std::atomic<bool> g_flush{false};   // consumer skips everything queued (a save state was loaded)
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

}  // namespace

namespace queue {

void init() {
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
}

void pull(int16_t* out, int frames) {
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
}

void dump(const int16_t* stereo, int frames) {
    if (g_dump) {
        fwrite(stereo, 4, frames, g_dump);
        g_dump_frames += frames;
        if (g_dump_frames % kRate < (uint32_t)frames) write_wav_header();  // keep the file valid about once a second
    }
}

void put(const int16_t* stereo, int frames) {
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

int size() { return (int)(g_write.load(std::memory_order_acquire) - g_read.load(std::memory_order_acquire)); }

}  // namespace queue

void flush() { g_flush = true; }

void stats(uint64_t& underrun, uint64_t& dropped) {
    underrun = g_underrun;
    dropped = g_dropped;
}

void set_boost_db(int db) { g_boost = std::pow(10.0f, std::clamp(db, 0, 15) / 20.0f); }
bool gamepad_sounds() { return g_gamepad_sounds.load(); }
float gamepad_sounds_volume() { return g_gamepad_gain.load(); }
bool gamepad_sounds_from_env() { return getenv("PAINTSPLASH_AUDIO_GAMEPAD_SOUNDS") != nullptr; }
bool gamepad_sounds_volume_from_env() { return getenv("PAINTSPLASH_AUDIO_GAMEPAD_VOLUME") != nullptr; }

}  // namespace audio
