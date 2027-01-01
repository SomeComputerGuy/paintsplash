#include "audio_queue.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "audio_out.h"
#include "hle/surround_mix.h"

namespace audio {
namespace {

constexpr int kCapacity = 1 << 15;  // frames (~680 ms)
constexpr uint32_t kLate = kRate / 5;

struct Frame {
    int16_t s[6];
    int16_t channels;
};
Frame g_ring[kCapacity];
std::atomic<uint32_t> g_read{0}, g_write{0};
std::atomic<bool> g_short{false};
std::atomic<bool> g_flush{false};   // consumer skips everything queued (a save state was loaded)
std::atomic<float> g_gain{1.0f};
std::atomic<float> g_boost{1.0f};
std::atomic<bool> g_muted{false};
constexpr float kCeiling = 31000.0f;
constexpr float kRelease = 2.1e-4f;
float g_limit = 1.0f;
std::atomic<bool> g_gamepad_sounds{true};
std::atomic<float> g_gamepad_gain{1.0f};

std::atomic<uint64_t> g_underrun{0}, g_dropped{0};

FILE* g_dump = nullptr;
uint32_t g_dump_frames = 0;
int g_dump_channels = 0;  // those of the first sound written

void write_wav_header() {
    const int size = g_dump_channels * 2;
    uint32_t data = g_dump_frames * size;
    uint8_t h[44];
    auto u32 = [&](int o, uint32_t v) { memcpy(h + o, &v, 4); };
    auto u16 = [&](int o, uint16_t v) { memcpy(h + o, &v, 2); };
    memcpy(h, "RIFF", 4);
    u32(4, 36 + data);
    memcpy(h + 8, "WAVEfmt ", 8);
    u32(16, 16);
    u16(20, 1);
    u16(22, g_dump_channels);
    u32(24, kRate);
    u32(28, kRate * size);
    u16(32, size);
    u16(34, 16);
    memcpy(h + 36, "data", 4);
    u32(40, data);
    long pos = ftell(g_dump);
    fseek(g_dump, 0, SEEK_SET);
    fwrite(h, 1, 44, g_dump);
    fseek(g_dump, pos, SEEK_SET);
    fflush(g_dump);
}

int16_t whole(float s) { return (int16_t)std::lrint(std::clamp(s, -32768.0f, 32767.0f)); }

void take(const Frame& from, int16_t* to, int channels) {
    if (from.channels == channels) {
        memcpy(to, from.s, sizeof(int16_t) * channels);
    } else if (channels == 2) {
        float two[2];
        surround_mix::fold(from.s, two);
        for (int ch = 0; ch < 2; ch++) to[ch] = whole(two[ch]);
    } else {
        memset(to, 0, sizeof(int16_t) * channels);
        memcpy(to, from.s, sizeof(int16_t) * from.channels);
    }
}

}  // namespace

namespace queue {

void init() {
    if (const char* p = getenv("PAINTSPLASH_AUDIO_DUMP")) {
        g_dump = fopen(p, "wb");
    }
    if (const char* v = getenv("PAINTSPLASH_AUDIO_VOLUME")) { float e = (float)atof(v); g_gain = std::isfinite(e) ? std::clamp(e, 0.0f, 1.0f) : 1.0f; }
    if (const char* e = getenv("PAINTSPLASH_AUDIO_GAMEPAD_SOUNDS")) g_gamepad_sounds = strcmp(e, "0") != 0;
    if (const char* e = getenv("PAINTSPLASH_AUDIO_GAMEPAD_VOLUME")) { char* end = nullptr; float v = std::strtof(e, &end); g_gamepad_gain = end != e && std::isfinite(v) ? std::clamp(v, 0.0f, 1.0f) : 1.0f; }
}

void pull(int16_t* out, int frames, int channels) {
    uint32_t r = g_read.load(std::memory_order_relaxed), w = g_write.load(std::memory_order_acquire);
    if (g_flush.exchange(false)) r = w;
    if (g_short.load(std::memory_order_relaxed) && w - r > kLate) r = w - (uint32_t)target_frames();
    uint32_t avail = w - r, n = std::min<uint32_t>(avail, (uint32_t)frames);
    for (uint32_t i = 0; i < n; i++) take(g_ring[(r + i) & (kCapacity - 1)], out + i * channels, channels);
    const float volume = g_muted.load(std::memory_order_relaxed) ? 0 : g_gain.load(std::memory_order_relaxed);
    const float boost = g_boost.load(std::memory_order_relaxed);
    if (boost != 1.0f) {
        const float gain = volume * boost;
        for (uint32_t i = 0; i < n; i++) {
            int16_t* const s = out + i * channels;
            float peak = 0;
            for (int ch = 0; ch < channels; ch++) peak = std::max(peak, std::fabs(s[ch] * gain));
            g_limit = std::min(peak > kCeiling ? kCeiling / peak : 1.0f, g_limit + (1.0f - g_limit) * kRelease);
            for (int ch = 0; ch < channels; ch++) s[ch] = (int16_t)(s[ch] * gain * g_limit);
        }
    } else if (volume != 1.0f)
        for (uint32_t i = 0; i < n * channels; i++) out[i] = (int16_t)(out[i] * volume);
    if (n < (uint32_t)frames) {  // underrun: silence
        memset(out + n * channels, 0, (frames - n) * channels * sizeof(int16_t));
        g_underrun += frames - n;
    }
    g_read.store(r + n, std::memory_order_release);
}

void clear() {
    g_flush = false;
    g_read.store(g_write.load(std::memory_order_acquire), std::memory_order_release);
}

void dump(const int16_t* pcm, int frames, int channels) {
    if (!g_dump) return;
    if (!g_dump_channels) {
        g_dump_channels = channels;
        write_wav_header();
        fseek(g_dump, 44, SEEK_SET);
    }
    for (int i = 0; i < frames; i++) {
        Frame f{{}, (int16_t)channels};
        memcpy(f.s, pcm + i * channels, sizeof(int16_t) * channels);
        int16_t to[6];
        take(f, to, g_dump_channels);
        fwrite(to, sizeof(int16_t), g_dump_channels, g_dump);
    }
    g_dump_frames += frames;
    if (g_dump_frames % kRate < (uint32_t)frames) write_wav_header();  // keep the file valid about once a second
}

void put(const int16_t* pcm, int frames, int channels) {
    uint32_t w = g_write.load(std::memory_order_relaxed), r = g_read.load(std::memory_order_acquire);
    if (w - r + frames > kCapacity) {  // device stalled: drop rather than overwrite
        g_dropped += frames;
        return;
    }
    for (int i = 0; i < frames; i++) {
        Frame& f = g_ring[(w + i) & (kCapacity - 1)];
        f.channels = (int16_t)channels;
        memcpy(f.s, pcm + i * channels, sizeof(int16_t) * channels);
    }
    g_write.store(w + frames, std::memory_order_release);
}

void keep_short(bool on) { g_short = on; }

int size() { return (int)(g_write.load(std::memory_order_acquire) - g_read.load(std::memory_order_acquire)); }

}  // namespace queue

void flush() { g_flush = true; }

void stats(uint64_t& underrun, uint64_t& dropped) {
    underrun = g_underrun;
    dropped = g_dropped;
}

void set_boost_db(int db) { g_boost = std::pow(10.0f, std::clamp(db, 0, 15) / 20.0f); }
void set_muted(bool on) { g_muted = on; }
bool gamepad_sounds() { return g_gamepad_sounds.load(); }
float gamepad_sounds_volume() { return g_gamepad_gain.load(); }
void set_gamepad_volume(float gain) { g_gamepad_gain = gain; }

}  // namespace audio
