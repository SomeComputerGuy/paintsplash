#include "menu_audio.h"

#include <SDL3/SDL.h>

extern "C" {
#include <libavcodec/avcodec.h>
}

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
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

constexpr int kFade = 400, kCloses = 933, kStreams = 4, kHeader = 7, kCutsPerSecond = 25;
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

SDL_AudioDeviceID device() {  // g_device_mutex held
    static const bool ready = SDL_InitSubSystem(SDL_INIT_AUDIO);
    if (ready && !g_device) {
        g_device = SDL_OpenAudioDevice(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, nullptr);
        if (g_device && g_muted) SDL_SetAudioDeviceGain(g_device, 0);
    }
    return g_device;
}

bool bind(SDL_AudioStream* s) {
    const std::scoped_lock lock(g_device_mutex);
    return SDL_GetAudioStreamDevice(s) || SDL_BindAudioStream(device(), s);
}

Stream stream(const SDL_AudioSpec& spec) {
    const std::scoped_lock lock(g_device_mutex);
    Stream s(device() ? SDL_CreateAudioStream(&spec, nullptr) : nullptr);
    if (s && !SDL_BindAudioStream(device(), s.get())) s.reset();
    return s;
}

std::string track(const std::string& game, int song = 0) { return game + "/" + std::string(setup_songs::kSongs[song]); }

struct Place {
    int song = 0, frame = 0;
};

class Music {
public:
    Music(const std::string& game, int songs, float fade_in, Place from) : songs_(songs), fade_in_(fade_in), game_(game), song_(from.song), frames_(from.frame), thread_([this](std::stop_token stop) { run(stop); }) {}
    void moved(const std::string& game) {
        const std::scoped_lock lock(mutex_);
        game_ = game;
    }
    void fade_out(int ms) { fade_out_ = ms; }
    bool leaves() const { return fade_out_ > 0; }
    bool of_setup() const { return songs_ > 1; }
    Place at() {
        const std::scoped_lock lock(mutex_);
        return {song_, frames_};
    }
    void step(bool forward) {
        const std::scoped_lock lock(mutex_);
        turn_to(setup_songs::step(song_, forward, (float)frames_ * frame_seconds_, [this](int song) { return there(song); }));
        jump_ = true;
    }

private:
    bool there(int song) const {
        std::error_code e;
        const auto size = std::filesystem::file_size(track(game_, song), e);
        return !e && size > kHeader;
    }

    void turn_to(int song) {
        song_ = song;
        frames_ = 0;
    }

    void go_on() {
        const std::scoped_lock lock(mutex_);
        if (!jump_) turn_to(songs_ > 1 ? setup_songs::step(song_, true, 0, [this](int song) { return there(song); }) : 0);
    }

    std::vector<char> read() {
        const std::string file = [&] {
            const std::scoped_lock lock(mutex_);
            return track(game_, song_);
        }();
        std::ifstream in(file, std::ios::binary);
        return std::vector<char>((std::istreambuf_iterator<char>(in)), {});
    }

    void run(const std::stop_token& stop) {
        platform::set_thread_name("menu music");
        std::vector<char> all = read();
        const AVCodec* codec = avcodec_find_decoder(AV_CODEC_ID_AAC);
        const std::unique_ptr<AVCodecContext, FreeContext> context(codec ? avcodec_alloc_context3(codec) : nullptr);
        const std::unique_ptr<AVPacket, FreePacket> packet(av_packet_alloc());
        const std::unique_ptr<AVFrame, FreeFrame> frame(av_frame_alloc());
        if (!context || !packet || !frame || avcodec_open2(context.get(), codec, nullptr) < 0) return;
        Stream out;
        std::vector<float> samples, sent;
        bool heard = false;
        int skip = frames_, silent = 0;
        for (size_t at = 0; !stop.stop_requested();) {
            if (jump_.exchange(false)) {
                if (out) cut(out.get(), sent);
                avcodec_flush_buffers(context.get());
                all = read();
                at = 0;
                skip = 0;
                heard = false;
            }
            if (at + kHeader > all.size()) {
                silent = std::exchange(heard, false) ? 0 : silent + 1;
                if (silent >= songs_) return;
                at = 0;
                skip = 0;
                go_on();
                if (songs_ > 1) all = read();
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
            const int taken = avcodec_send_packet(context.get(), packet.get());
            av_packet_unref(packet.get());
            if (taken < 0) continue;
            while (avcodec_receive_frame(context.get(), frame.get()) >= 0) {
                const int channels = std::min(2, frame->ch_layout.nb_channels), rate = frame->sample_rate;
                if (frame->format != AV_SAMPLE_FMT_FLTP || channels < 1) return;
                heard = true;
                frame_seconds_ = (float)frame->nb_samples / (float)rate;
                if (!out && !(out = stream({SDL_AUDIO_F32, channels, rate}))) return;
                samples.resize((size_t)frame->nb_samples * channels);
                if (!mix(*frame, channels, rate, samples)) return drain(out.get());
                bind(out.get());
                SDL_PutAudioStreamData(out.get(), samples.data(), (int)(samples.size() * sizeof(float)));
                sent.insert(sent.end(), samples.begin(), samples.end());
                if (const size_t most = (size_t)rate * channels / 2; sent.size() > most) sent.erase(sent.begin(), sent.end() - (ptrdiff_t)most);
                while (SDL_GetAudioStreamQueued(out.get()) > (int)(rate * channels * sizeof(float) / 5) && !stop.stop_requested() && !jump_) {
                    SDL_Delay(20);
                    bind(out.get());
                }
            }
        }
    }

    // What waits to be heard ends within a moment; `sent`: the last samples given to the stream
    static void cut(SDL_AudioStream* out, std::vector<float>& sent) {
        SDL_AudioSpec spec;
        if (!SDL_GetAudioStreamFormat(out, &spec, nullptr)) return;
        SDL_LockAudioStream(out);
        const size_t channels = (size_t)spec.channels, waiting = std::min((size_t)std::max(0, SDL_GetAudioStreamQueued(out)) / sizeof(float), sent.size()) / channels * channels;
        SDL_ClearAudioStream(out);
        sent.erase(sent.begin(), sent.end() - (ptrdiff_t)waiting);
        sent.resize(std::min(waiting, (size_t)(spec.freq / kCutsPerSecond) * channels));
        for (size_t i = 0; i < sent.size(); i++) sent[i] *= 1 - (float)(i / channels) * (float)channels / (float)sent.size();
        SDL_PutAudioStreamData(out, sent.data(), (int)(sent.size() * sizeof(float)));
        SDL_UnlockAudioStream(out);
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
    int song_;
    float level_ = 0, limit_ = 1;
    std::atomic<int> fade_out_{0}, frames_;
    std::atomic<float> frame_seconds_{1024 / 48000.0f};
    std::atomic<bool> jump_{false};
    std::jthread thread_;
};

std::string g_game;
std::unique_ptr<Music> g_music;
Place g_place;
std::future<std::vector<game_sounds::Wave>> g_loading;
std::vector<game_sounds::Wave> g_waves;
std::vector<Stream> g_streams;

void start(const std::string& game, int songs, Place from = {}) {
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

std::unique_lock<std::mutex> let_go() {
    std::unique_lock lock(g_device_mutex);
    if (g_device) SDL_CloseAudioDevice(std::exchange(g_device, 0));
    return lock;
}

void end() {
    g_music.reset();
    g_streams.clear();
}

bool setup_music_on() { return options::number("setup_music", 1) != 0; }

static bool setup_music_plays() { return g_music && g_music->of_setup() && !g_music->leaves(); }

std::string setup_music_at() {
    if (setup_music_plays()) g_place = g_music->at();
    return std::to_string(g_place.song) + ":" + std::to_string(g_place.frame);
}

void setup_music_from(const std::string& at) {
    Place p;
    if (sscanf(at.c_str(), "%d:%d", &p.song, &p.frame) == 2 && p.song >= 0 && p.song < setup_songs::kCount && p.frame >= 0) g_place = p;
}

void setup_music(const std::string& game) {
    if (!game.empty() && setup_music_on()) return start(game, setup_songs::kCount, g_place);
    if (setup_music_plays()) g_place = g_music->at();
    if (g_music) g_music->fade_out(kFade);
}

void setup_music_step(bool forward) {
    if (setup_music_plays()) g_music->step(forward);
}

void toggle_setup_music(const std::string& game) {
    options::set("setup_music", !setup_music_on());
    setup_music(game);
}

}  // namespace desktop::menu_audio
