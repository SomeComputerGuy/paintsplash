#include "speaker_test.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <iterator>
#include <mutex>
#include <numbers>
#include <thread>

#include "audio_out.h"
#include "audio_queue.h"
#include "hle/surround_mix.h"
#include "platform.h"

namespace speaker_test {
namespace {
using namespace std::chrono_literals;

struct Step {
    Speaker speaker;
    int channel;
};
constexpr Step kSix[] = {{kFrontLeft, surround_mix::kLeft}, {kCentre, surround_mix::kCentre}, {kFrontRight, surround_mix::kRight},
                         {kBackRight, surround_mix::kRearRight}, {kBackLeft, surround_mix::kRearLeft}, {kBass, surround_mix::kBass}};
constexpr Step kTwo[] = {{kLeft, 0}, {kRight, 1}};
constexpr int kBlock = audio::kRate / 200, kSound = audio::kRate * 6 / 5, kGap = audio::kRate * 3 / 10, kEdge = audio::kRate / 50;

std::mutex g_mutex;
std::thread g_thread;
std::atomic<bool> g_stop{false};
std::atomic<int> g_playing{kOver};

// soft noise is the easiest to place by ear; the bass speaker gets a deep tone
struct Sound {
    uint32_t seed = 1;
    float low = 0, deep = 0;
    int16_t next(Speaker speaker, int at) {
        if (at >= kSound) return 0;
        const float edge = std::min(1.0f, (float)std::min(at, kSound - at) / kEdge);
        if (speaker == kBass) return (int16_t)(6000 * edge * std::sin(2 * std::numbers::pi_v<float> * 50 * (float)at / audio::kRate));
        seed = seed * 1664525 + 1013904223;
        low += ((float)(int32_t)seed / 2147483648.0f - low) * 0.25f;
        deep += (low - deep) * 0.03f;
        return (int16_t)(9000 * edge * (low - deep));
    }
};

bool wait(auto until, std::chrono::milliseconds longest) {
    for (const auto end = std::chrono::steady_clock::now() + longest; !until(); std::this_thread::sleep_for(3ms))
        if (g_stop || std::chrono::steady_clock::now() > end) return false;
    return !g_stop;
}

void run() {
    platform::set_thread_name("speaker test");
    audio::init();
    audio::set_test(true);
    bool plays = wait(audio::running, 3s);
    Sound sound;
    for (int channels = 0, step = 0; plays && !g_stop;) {
        if (const int now = audio::channels(); now != channels) channels = now, step = 0;
        const Step* const steps = channels == 6 ? kSix : kTwo;
        if (step == (channels == 6 ? std::size(kSix) : std::size(kTwo))) break;
        g_playing = steps[step].speaker;
        for (int at = 0; at < kSound + kGap && plays && !g_stop && audio::channels() == channels; at += kBlock) {
            int16_t pcm[kBlock * 6] = {};
            for (int i = 0; i < kBlock; i++) pcm[i * channels + steps[step].channel] = sound.next(steps[step].speaker, at + i);
            audio::push(pcm, kBlock, channels, true);
            plays = wait([] { return audio::running() && audio::buffered_frames() <= audio::target_frames(); }, 3s);
        }
        step++;
    }
    audio::set_test(false);
    g_playing = kOver;
}

void end() {
    g_stop = true;
    if (g_thread.joinable()) g_thread.join();
}
}  // namespace

void start() {
    std::lock_guard<std::mutex> lk(g_mutex);
    end();
    g_stop = false;
    g_playing = kWaits;
    g_thread = std::thread(run);
}

void stop() {
    std::lock_guard<std::mutex> lk(g_mutex);
    end();
}

int playing() { return g_playing; }

}  // namespace speaker_test
