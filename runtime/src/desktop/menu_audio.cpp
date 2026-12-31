#include "menu_audio.h"

#include <SDL3/SDL.h>

extern "C" {
#include <libavcodec/avcodec.h>
}

#include <algorithm>
#include <atomic>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <future>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

#include "../platform.h"
#include "../runtime.h"
#include "../setup_songs.h"
#include "game_sounds.h"
#include "options.h"

namespace desktop::menu_audio {
namespace {

constexpr int kFade = 400, kCloses = 933, kStreams = 4, kHeader = 7;
constexpr float kCeiling = 31000 / 32768.0f, kRelease = 2.1e-4f;

struct FreeContext { void operator()(AVCodecContext* c) const { avcodec_free_context(&c); } };
struct FreePacket { void operator()(AVPacket* p) const { av_packet_free(&p); } };
struct FreeFrame { void operator()(AVFrame* f) const { av_frame_free(&f); } };
struct FreeStream { void operator()(SDL_AudioStream* s) const { SDL_DestroyAudioStream(s); } };
using Stream = std::unique_ptr<SDL_AudioStream, FreeStream>;

std::atomic<float> g_boost{1}, g_music_volume{1}, g_effects_volume{1};

std::mutex g_device_mutex;
SDL_AudioDeviceID g_device = 0;
bool g_muted = false;

SDL_AudioDeviceID device() {
    const std::scoped_lock lock(g_device_mutex);
    static const bool ready = SDL_InitSubSystem(SDL_INIT_AUDIO);
    if (ready && !g_device) {
        g_device = SDL_OpenAudioDevice(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, nullptr);
        if (g_device && g_muted) SDL_SetAudioDeviceGain(g_device, 0);
    }
    return g_device;
}

Stream stream(const SDL_AudioSpec& spec) {
    Stream s(device() ? SDL_CreateAudioStream(&spec, nullptr) : nullptr);
    if (s && !SDL_BindAudioStream(device(), s.get())) s.reset();
    return s;
}

std::string track(const std::string& game, int song = 0) { return game + "/" + std::string(setup_songs::kSongs[song]); }

class Music {
public:
    Music(const std::string& game, int songs, float fade_in, int from) : songs_(songs), fade_in_(fade_in), game_(game), frames_(from), thread_([this](std::stop_token stop) { run(stop); }) {}
    void moved(const std::string& game) {
        const std::scoped_lock lock(mutex_);
        game_ = game;
    }
    void fade_out(int ms) { fade_out_ = ms; }
    bool leaves() const { return fade_out_ > 0; }
    int at() const { return frames_; }

private:
    std::vector<char> read(int song) {
        const std::string file = [&] {
            const std::scoped_lock lock(mutex_);
            return track(game_, song);
        }();
        std::ifstream in(file, std::ios::binary);
        return std::vector<char>((std::istreambuf_iterator<char>(in)), {});
    }

    void run(const std::stop_token& stop) {
        platform::set_thread_name("menu music");
        int song = 0;
        std::vector<char> all = read(song);
        const AVCodec* codec = avcodec_find_decoder(AV_CODEC_ID_AAC);
        const std::unique_ptr<AVCodecContext, FreeContext> context(codec ? avcodec_alloc_context3(codec) : nullptr);
        const std::unique_ptr<AVPacket, FreePacket> packet(av_packet_alloc());
        const std::unique_ptr<AVFrame, FreeFrame> frame(av_frame_alloc());
        if (!context || !packet || !frame || avcodec_open2(context.get(), codec, nullptr) < 0) return;
        Stream out;
        std::vector<float> samples;
        bool heard = false;
        int skip = frames_;
        for (size_t at = 0; !stop.stop_requested();) {
            if (at + kHeader > all.size()) {
                if (!std::exchange(heard, false)) return;
                at = 0;
                if (songs_ > 1) {
                    do all = read(song = (song + 1) % songs_);
                    while (all.empty() && song > 0);
                }
                if (song == 0) frames_ = 0;
                continue;
            }
            const uint8_t* h = (const uint8_t*)all.data() + at;
            const size_t size = (size_t)(h[3] & 3) << 11 | (size_t)h[4] << 3 | h[5] >> 5;
            if (h[0] != 0xFF || (h[1] & 0xF6) != 0xF0 || size < kHeader || at + size > all.size()) {
                at = all.size();
                continue;
            }
            if (skip > 0) {
                skip--;
                at += size;
                heard = true;
                continue;
            }
            frames_++;
            if (av_new_packet(packet.get(), (int)size) < 0) return;
            std::copy_n(h, size, packet->data);
            at += size;
            const int sent = avcodec_send_packet(context.get(), packet.get());
            av_packet_unref(packet.get());
            if (sent < 0) continue;
            while (avcodec_receive_frame(context.get(), frame.get()) >= 0) {
                const int channels = std::min(2, frame->ch_layout.nb_channels), rate = frame->sample_rate;
                if (frame->format != AV_SAMPLE_FMT_FLTP || channels < 1) return;
                heard = true;
                if (!out && !(out = stream({SDL_AUDIO_F32, channels, rate}))) return;
                samples.resize((size_t)frame->nb_samples * channels);
                if (!mix(*frame, channels, rate, samples)) return drain(out.get());
                if (!SDL_GetAudioStreamDevice(out.get())) SDL_BindAudioStream(device(), out.get());
                SDL_PutAudioStreamData(out.get(), samples.data(), (int)(samples.size() * sizeof(float)));
                while (SDL_GetAudioStreamQueued(out.get()) > (int)(rate * channels * sizeof(float) / 5) && !stop.stop_requested()) SDL_Delay(20);
            }
        }
    }

    static void drain(SDL_AudioStream* out) {
        SDL_FlushAudioStream(out);
        for (int i = 0; i < 50 && SDL_GetAudioStreamAvailable(out) > 0; i++) SDL_Delay(10);
    }

    bool mix(const AVFrame& frame, int channels, int rate, std::vector<float>& to) {
        const float gain = g_boost, volume = g_music_volume, out = (float)fade_out_.load(), step = 1000.0f / ((out > 0 ? out : fade_in_) * (float)rate);
        for (int i = 0; i < frame.nb_samples; i++) {
            level_ = out > 0 ? std::max(0.0f, level_ - step) : std::min(1.0f, level_ + step);
            float peak = 0;
            for (int c = 0; c < channels; c++) peak = std::max(peak, std::fabs(((const float*)frame.data[c])[i] * gain));
            limit_ = std::min(peak > kCeiling ? kCeiling / peak : 1.0f, limit_ + (1 - limit_) * kRelease);
            for (int c = 0; c < channels; c++) to[(size_t)i * channels + c] = ((const float*)frame.data[c])[i] * gain * limit_ * level_ * volume;
        }
        return out <= 0 || level_ > 0;
    }

    const int songs_;
    const float fade_in_;
    std::mutex mutex_;
    std::string game_;
    float level_ = 0, limit_ = 1;
    std::atomic<int> fade_out_{0}, frames_;
    std::jthread thread_;
};

std::string g_game;
std::unique_ptr<Music> g_music;
std::future<std::vector<game_sounds::Wave>> g_loading;
std::vector<game_sounds::Wave> g_waves;
std::vector<Stream> g_streams;

void start(const std::string& game, int songs, int from = 0) {
    if (g_music && !g_music->leaves()) return g_music->moved(game);
    g_music.reset();
    if (has_music(game)) g_music = std::make_unique<Music>(game, songs, (float)kFade, from);
}

}  // namespace

void prepare(const std::string& game) {
    g_game = game;
    g_loading = std::async(std::launch::async, [game] {
        platform::set_thread_name("menu sounds");
        try {
            return game_sounds::load(game + "/content/sound/gojika_sound.bfsar", {"SE_SYS_Cursor", "SE_SYS_Decision_Small", "SE_SYS_Cancel", "SE_SYS_Menu_Scroll", "SE_SYS_Window_Open",
                                                                                  "SE_SYS_Window_Close", "SE_SYS_Button_Touch", "SE_SYS_Button_Release"});
        } catch (const std::exception& e) {
            LOG("[menu] no menu sounds: %s", e.what());
            return std::vector<game_sounds::Wave>();
        }
    });
}

void play(ui::Sound sound) {
    if (g_loading.valid() && g_loading.wait_for(std::chrono::seconds(0)) == std::future_status::ready) g_waves = g_loading.get();
    if ((size_t)sound >= g_waves.size()) return;
    std::erase_if(g_streams, [](const Stream& s) { return SDL_GetAudioStreamAvailable(s.get()) <= 0; });
    if (g_streams.size() >= kStreams) g_streams.erase(g_streams.begin());
    const game_sounds::Wave& w = g_waves[(size_t)sound];
    Stream s = stream({SDL_AUDIO_S16, w.channels, w.rate});
    if (!s) return;
    SDL_SetAudioStreamGain(s.get(), w.volume * g_boost * g_effects_volume);
    SDL_PutAudioStreamData(s.get(), w.samples.data(), (int)(w.samples.size() * sizeof(int16_t)));
    SDL_FlushAudioStream(s.get());
    g_streams.push_back(std::move(s));
}

void set_boost(int db) { g_boost = std::pow(10.0f, (float)db / 20); }

void set_muted(bool on) {
    const std::scoped_lock lock(g_device_mutex);
    g_muted = on;
    if (g_device) SDL_SetAudioDeviceGain(g_device, on ? 0 : 1);
}

void set_music_volume(float gain) { g_music_volume = gain; }

void set_effects_volume(float gain) { g_effects_volume = gain; }

bool menu_music_on() { return options::number("menu_music", 1) != 0; }

void music(bool on) {
    if (on && menu_music_on()) start(g_game, 1);
    else if (g_music) g_music->fade_out(kCloses);
}

void toggle_menu_music() {
    const bool on = !menu_music_on();
    options::set("menu_music", on ? 1 : 0);
    if (on) start(g_game, 1);
    else if (g_music) g_music->fade_out(kFade);
}

bool has_music(const std::string& game) {
    std::error_code e;
    return std::filesystem::is_regular_file(track(game), e);
}

void let_go() {
    const std::scoped_lock lock(g_device_mutex);
    if (g_device) SDL_CloseAudioDevice(std::exchange(g_device, 0));
}

void end() {
    g_music.reset();
    g_streams.clear();
}

bool setup_music_on() { return options::number("setup_music", 1) != 0; }

int setup_music_at() { return g_music && !g_music->leaves() ? g_music->at() : 0; }

void setup_music(const std::string& game, int from) {
    if (!game.empty() && setup_music_on()) start(game, (int)std::size(setup_songs::kSongs), from);
    else if (g_music) g_music->fade_out(kFade);
}

void toggle_setup_music(const std::string& game) {
    options::set("setup_music", !setup_music_on());
    setup_music(game);
}

}  // namespace desktop::menu_audio
