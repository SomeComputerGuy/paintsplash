#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>

#include "../gameid.h"
#include "../gx2/gx2.h"
#include "../platform.h"
#include "../release.h"
#include "../runtime.h"
#include "../savestate.h"
#include "../vk/vk_window.h"
#include "desktop.h"

bool fs_save_busy(std::chrono::steady_clock::time_point now);

namespace fs = std::filesystem;

namespace desktop {
namespace {

constexpr int kLowMemory = 4608, kAreaHeadstart = 7168;
constexpr auto kSaveTime = std::chrono::seconds(15), kPauseTime = std::chrono::seconds(2);

struct Arguments {
    std::string game;
    windows::Options windows;
    bool ok = true;
};

int fail(const std::string& why) {
    fprintf(stderr, "paintsplash: %s\n", why.c_str());
    return 1;
}

std::string folder(const char* variable, const char* below_home) {
    const char* set = getenv(variable);
    const char* home = getenv("HOME");
    const fs::path base = set && *set == '/' ? fs::path(set) : fs::path(home && *home ? home : ".") / below_home;
    return (base / "paintsplash").string();
}

Arguments read(int argc, char** argv) {
    Arguments a;
    for (int i = 1; i < argc; i++) {
        const std::string s = argv[i];
        const char* value = i + 1 < argc ? argv[i + 1] : nullptr;
        if (s == "--fullscreen") a.windows.fullscreen = true;
        else if (s == "--windows" && value) a.ok &= (a.windows.count = atoi(argv[++i])) == 1 || a.windows.count == 2;
        else if (s == "--size" && value) a.ok &= sscanf(argv[++i], "%dx%d", &a.windows.width, &a.windows.height) == 2 && a.windows.width > 0 && a.windows.height > 0;
        else if (s[0] != '-' && a.game.empty()) a.game = s;
        else a.ok = false;
    }
    return a;
}

const gameid::Build* build_of(const std::string& game) {
    const std::string path = gameid::game_rpx_path(game);
    if (const gameid::Build* b = gameid::by_sha256(gameid::sha256_file(path))) return b;
    char head[0x1C] = {};
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return nullptr;
    const bool ok = fread(head, 1, sizeof head, f) == sizeof head && !memcmp(head, "\x7F" "ELF", 4);
    fclose(f);
    return ok ? gameid::by_entry(gameid::entry_of(head)) : nullptr;
}

std::string language(const std::string& release) {
    const std::string offered = release == "CS-JPN" ? "ja" : release == "CS-EUR" ? "en fr de it es nl pt ru" : "en fr es";
    std::string found;
    if (SDL_Locale** all = SDL_GetPreferredLocales(nullptr)) {
        if (all[0] && strlen(all[0]->language) == 2 && offered.find(all[0]->language) != std::string::npos) found = all[0]->language;
        SDL_free(all);
    }
    return found.empty() ? offered.substr(0, 2) : found;
}

void environment(const std::string& release) {
    setenv("PAINTSPLASH_RELEASE", release.c_str(), 1);
    setenv("PAINTSPLASH_LANGUAGE", language(release).c_str(), 0);
    if (SDL_GetSystemRAM() < kLowMemory) setenv("PAINTSPLASH_LOW_MEMORY", "1", 0);
    if (SDL_GetSystemRAM() < kAreaHeadstart) setenv("PAINTSPLASH_AREA_HEADSTART", "1", 0);
}

void refresh_rate() {
    const SDL_DisplayMode* mode = SDL_GetCurrentDisplayMode(SDL_GetPrimaryDisplay());
    if (mode && mode->refresh_rate > 0) setenv("PAINTSPLASH_DISPLAY_HZ", std::to_string(mode->refresh_rate).c_str(), 0);
}

void shader_template(const fs::path& cache) {
    std::error_code e;
    const char* base = SDL_GetBasePath();
    const fs::path from = fs::path(base ? base : ".") / "shader_template.bin", to = cache / "headstart-template.bin";
    if (fs::exists(from, e)) fs::copy_file(from, to, fs::copy_options::update_existing, e);
    else fs::remove(to, e);
}

void finish_saves() {
    using clock = std::chrono::steady_clock;
    ss::set_pause(ss::kPauseBackground, true);
    const auto start = clock::now();
    auto busy = [&] {
        const auto time = clock::now() - start;
        return (time < kPauseTime && !ss::paused()) || (time < kSaveTime && (fs_save_busy(clock::now()) || ss::writes_pending()));
    };
    while (busy()) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    LOG("[exit] the game stopped after %lld ms%s", (long long)std::chrono::duration_cast<std::chrono::milliseconds>(clock::now() - start).count(),
        fs_save_busy(clock::now()) ? ", a save was still being written" : "");
}

[[noreturn]] void leave() {
    log_flush();
    SDL_Quit();
    _exit(0);
}

}  // namespace

int run(int argc, char** argv) {
    const Arguments a = read(argc, argv);
    if (!a.ok) return fail("usage: paintsplash [GAME FOLDER] [--windows 1|2] [--size WIDTHxHEIGHT] [--fullscreen]");
    const fs::path data = folder("XDG_DATA_HOME", ".local/share"), cache = folder("XDG_CACHE_HOME", ".cache"),
                   state = folder("XDG_STATE_HOME", ".local/state");
    std::error_code e;
    const std::string game = fs::absolute(a.game.empty() ? data / "game" : fs::path(a.game), e).lexically_normal().string();
    const gameid::Build* build = build_of(game);
    if (!build) return fail(game + " is not a supported copy of the game (a folder with code, content and meta)");
    const std::string release = release::name_of(gameid::dump_release(build->releaseId, gameid::title_id(game)));
    const char* now = getenv("PAINTSPLASH_RELEASE");
    if (!now || release != now) {
        environment(release);
        platform::start_again(argv);
        return fail("cannot start");
    }
    for (const fs::path& p : {data / "save", cache / "shaders", cache / "code", state}) {
        fs::create_directories(p, e);
        if (e) return fail("cannot make the folder " + p.string() + ": " + e.message());
    }
    if (!platform::lock_file((data / "lock").string())) return fail("Paint Splash runs already");
    config::game_dir = game;
    config::save_dir = (data / "save").string();
    config::cache_dir = (cache / "shaders").string();
    config::code_dir = (cache / "code").string();
    shader_template(cache / "shaders");
    fs::current_path(state, e);

    SDL_SetAppMetadata("Paint Splash", nullptr, "io.github.somecomputerguy.paintsplash");
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) return fail(std::string("no window system: ") + SDL_GetError());
    std::string error;
    const Prepared prepared = prepare(config::game_dir, config::code_dir, error);
    if (prepared == Prepared::Failed) return fail("cannot prepare the game: " + error);
    if (prepared == Prepared::Stopped) leave();
    refresh_rate();
    if (!windows::open(a.windows)) return fail(std::string("cannot open a window: ") + SDL_GetError());
    pad::init();
    std::thread([] {
        platform::set_thread_name("boot");
        LOG("[boot] game %s, saves %s, caches %s", config::game_dir.c_str(), config::save_dir.c_str(), config::cache_dir.c_str());
        boot_runtime();
        gfx::init();
        start_game_thread();
    }).detach();

    for (bool open = true; open;) {
        SDL_Event event;
        if (SDL_WaitEventTimeout(&event, windows::shown() ? 50 : 16)) {
            do {
                pad::event(event);
                open &= windows::event(event);
            } while (SDL_PollEvent(&event));
        }
        pad::tick();
        windows::tick();
        if (!windows::shown() && gfx::game_shown()) {
            close_prepare();
            windows::show();
        }
    }
    pad::close();
    if (windows::shown()) {
        finish_saves();
        gfx::save_caches();
        windows::close();
    }
    leave();
}

}  // namespace desktop

int main(int argc, char** argv) { return desktop::run(argc, argv); }
