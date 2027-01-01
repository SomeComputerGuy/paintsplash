#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#ifdef __APPLE__
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#ifdef __linux__
#include <dlfcn.h>
#include <signal.h>
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "../audio_out.h"
#include "../build_info.h"
#include "../crash_info.h"
#include "../deep_thread.h"
#include "../gameid.h"
#include "../gx2/gx2.h"
#include "../packs.h"
#include "../kept_saves.h"
#include "../on_thread.h"
#include "../platform.h"
#include "../recomp/build_code.h"
#include "../recomp/loader.h"
#include "../release.h"
#include "../runtime.h"
#include "../savestate.h"
#include "../ui/texts.h"
#include "../vk/vk_window.h"
#include "backup.h"
#include "crash_page.h"
#include "desktop.h"
#include "display_keeper.h"
#include "last_session.h"
#include "level_page.h"
#include "lossless.h"
#include "menu.h"
#include "menu_audio.h"
#include "mods.h"
#include "options.h"
#include "overlay.h"
#include "places.h"
#include "pointer.h"
#include "profiles.h"
#include "stage.h"
#include "steam_overlay.h"
#include "teach.h"
#include "updater.h"
#include "wayland_startup.h"

bool fs_save_busy(std::chrono::steady_clock::time_point now);
#ifdef __APPLE__
void run_selftest();
#endif

namespace fs = std::filesystem;

namespace desktop {
namespace {

using folders::Kind;

constexpr const char* kSafeMode = "PAINTSPLASH_SAFE_MODE";
constexpr uint64_t kCovered = 4;
constexpr int kLowMemory = 4608;
constexpr auto kSaveTime = std::chrono::seconds(15), kPauseTime = std::chrono::seconds(2);
constexpr Uint64 kCacheTime = 20000, kCloseTime = 5000;

struct Arguments {
    std::string game;
    windows::Options windows;
    bool chose_count = false, prepare = false, ok = true;
};

int fail(const std::string& why) {
    fprintf(stderr, "paintsplash: %s\n", why.c_str());
#if defined(_WIN32) || defined(__APPLE__)
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Paint Splash", why.c_str(), nullptr);
#endif
    return 1;
}

#ifdef _WIN32
std::string folder(const char* name) { return ((places::portable().empty() ? fs::path(platform::local_folder()) / "PaintSplash" : places::portable()) / name).string(); }
#elif defined(__APPLE__)
fs::path folder(const char* in_library, const char* name) {
    if (!places::portable().empty()) return places::portable() / name;
    const char* home = getenv("HOME");
    return fs::path(home && *home ? home : ".") / "Library" / in_library / "PaintSplash";
}

void log_to(const fs::path& file) {
    struct stat now{}, nothing{};
    if (fstat(STDERR_FILENO, &now) != 0 || stat("/dev/null", &nothing) != 0 || now.st_rdev != nothing.st_rdev) return;
    std::error_code e;
    fs::create_directories(file.parent_path(), e);
    const int fd = ::open(file.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_APPEND, 0644);
    if (fd < 0) return;
    dup2(fd, STDERR_FILENO);
    ::close(fd);
}
#else
std::string folder(const char* variable, const char* below_home, const char* name) {
    if (!places::portable().empty()) return (places::portable() / name).string();
    const char* set = getenv(variable);
    const char* home = getenv("HOME");
    if (!set && places::in_flatpak() && getenv("XDG_DATA_HOME")) return (fs::path(getenv("XDG_DATA_HOME")).parent_path() / below_home / "paintsplash").string();
    const fs::path base = set && *set == '/' ? fs::path(set) : fs::path(home && *home ? home : ".") / below_home;
    return (base / "paintsplash").string();
}
#endif

Arguments read(int argc, char** argv) {
    Arguments a;
    for (int i = 1; i < argc; i++) {
        const std::string s = argv[i];
        const char* value = i + 1 < argc ? argv[i + 1] : nullptr;
        if (s == "--prepare") a.prepare = true;
        else if (s.starts_with("--game=")) a.game = s.substr(7);
        else if (s == "--fullscreen") a.windows.game.fullscreen = a.windows.pad.fullscreen = true;
        else if (s == "--windows" && value) a.ok &= (a.chose_count = true) && ((a.windows.count = atoi(argv[++i])) == 1 || a.windows.count == 2);
        else if (s == "--size" && value) a.ok &= sscanf(argv[++i], "%dx%d", &a.windows.game.width, &a.windows.game.height) == 2 && a.windows.game.width > 0 && a.windows.game.height > 0;
        else if (s == "--at" && value) a.ok &= sscanf(argv[++i], "%d,%d", &a.windows.game.x, &a.windows.game.y) == 2;  // from versions up to 0.8.0
        else if (s[0] != '-' && a.game.empty()) a.game = s;
        else a.ok = false;
    }
    windows::take_over(a.windows);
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

std::string release_of(const gameid::Build& build, const std::string& game) { return release::name_of(gameid::dump_release(build.releaseId, gameid::title_id(game))); }

std::string offered(const std::string& release) { return release == "CS-JPN" ? "ja" : release == "CS-EUR" ? "en fr de it es nl pt ru" : "en fr es"; }

std::string language(const std::string& release) {
    const std::string offered = desktop::offered(release), chosen = options::word("language");
    if (chosen.size() == 2 && offered.find(chosen) != std::string::npos) return chosen;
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

#ifdef __linux__
int display_gone(void*) {
    LOG("[exit] the X server is gone");
    end_process(1);
}

void watch_display() {
    signal(SIGPIPE, SIG_IGN);
    void* x11 = dlopen("libX11.so.6", RTLD_LAZY | RTLD_NOLOAD);
    using Handler = int (*)(void*);
    if (const auto set = x11 ? (Handler (*)(Handler))dlsym(x11, "XSetIOErrorHandler") : nullptr) set(display_gone);
}
#endif

int g_left = 0;

[[noreturn]] void leave() {
    log_flush();
    menu_audio::end();
    audio::end();
    SDL_Quit();
    _exit(g_left);
}

#ifndef _WIN32
bool has_desktop_files() {
    const char* set = getenv("XDG_DATA_DIRS");
    std::istringstream folders(set && *set ? set : "/usr/local/share:/usr/share");
    std::error_code e;
    for (std::string f; std::getline(folders, f, ':');)
        if (fs::exists(fs::path(f) / "mime/mime.cache", e)) return true;
    return false;
}
#endif

std::string copy_of(const std::string& archive) {
    std::error_code e;
    if (!fs::is_regular_file(archive, e)) return "";
    const auto size = fs::file_size(archive, e);
    const auto time = fs::last_write_time(archive, e);
    return e ? "" : std::to_string(size) + " " + std::to_string((long long)time.time_since_epoch().count()) + "\n";
}

std::string whole(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

std::string full(const std::string& game) {
    if (game.empty()) return "";
    std::error_code e;
    const fs::path at = fs::absolute(game, e).lexically_normal();
    return (at.has_filename() ? at : at.parent_path()).generic_string();
}

// The game in use is a copy of this folder on a network drive, which is not asked then
bool is_copied(const fs::path& data, const std::string& folder) {
    if (folder.empty() || !whole(data / places::kCopiedFrom).starts_with(folder + "\n")) return false;
    const fs::path game = places::all().at(Kind::Game);
    return !browse::away(game) && of_game(game.string());
}

constexpr const char* kLeft = "game-left";

// What a copy that was cut off has left. Out of the way first, because the next one can begin while this is deleted
void remove_left(const fs::path& data) {
    std::error_code e;
    const fs::path looking = data / "game-looking", left = data / kLeft;
    if (fs::exists(looking, e)) {
        fs::create_directory(left, e);
        fs::rename(looking, folders::free_name(left / "game"), e);
    }
    if (fs::exists(left, e)) on_thread([left] {
        std::error_code e;
        return fs::remove_all(left, e);
    });
}

bool has_game_code(const fs::path& folder) {
    std::error_code e;
    for (fs::directory_iterator it(folder, e), end; !e && it != end; it.increment(e))
        if (it->path().filename().string().starts_with("set_")) return true;
    return false;
}

ui::SetupPage starting() {
    constexpr uint64_t kLoads = 1;
    uint64_t now[4];
    gfx::cache_progress(now);
    ui::SetupPage page;
    page.keep = true;
    page.done = 0;
    if (now[0] != kLoads || !now[2]) {
        page.status = ui::text("pc_starting");
        page.done = now[0] ? 1 : 0;
        return page;
    }
    page.status = ui::text("cache_loading");
    page.detail = ui::text("cache_loading_detail", {std::to_string(now[3])});
    page.done = std::min(1.0f, (float)((double)now[1] / (double)now[2]));
    return page;
}

struct Known {
    const gameid::Build* build = nullptr;
    std::string release;
    bool copy = false;  // on a network drive
};

// false: the window was closed meanwhile
bool look_at(Stage& stage, const windows::Options& options, const std::string& game, Known& found) {
    found = {};
    if (browse::away(game)) return true;
    const auto answer = on_thread([game] {
        const gameid::Build* build = build_of(game);
        return build ? Known{build, release_of(*build, game), places::to_copy(game)} : Known();
    }).share();
    const int end = stage.wait([&] { return ready(answer); }, [&] { return ui::text(browse::silent(game) ? "pick_late" : "check_running"); }, 0, &options);
    if (end == 0) found = answer.get();
    return end != Stage::kClosed;
}

int say(Stage& stage, const windows::Options& options, const std::string& problem) {
    fprintf(stderr, "paintsplash: %s\n", problem.c_str());
    if (stage.windowless() || !stage.open(options)) return 1;
    ui::SetupPage page;
    page.words = problem;
    page.problem = true;
    page.buttons = {{ui::text("opt_quit"), ui::Button::Main}};
    while (stage.ask(page) == Stage::kDropped) {}
    return 1;
}

}  // namespace

bool of_game(const std::string& folder) { return build_of(folder) != nullptr; }

int run(int argc, char** argv) {
    if (const int result = display_keeper::run(argc, argv); result >= 0) return result;
#ifdef _WIN32
    if (argc == 7 && !strcmp(argv[1], "--prepare-part")) {
        (void)freopen("NUL", "w", stderr);
        config::packs_dir = argv[2];
        packs::init(argv[3]);
        return recomp::compile_part(argv[3], argv[4], argv[5], (size_t)atoll(argv[6])) ? 0 : 1;
    }
#endif
    Arguments a = read(argc, argv);
    if (!a.ok) return fail("usage: paintsplash [GAME] [--windows 1|2] [--size WIDTHxHEIGHT] [--fullscreen] [--prepare --game=ARCHIVE]");
    g_left = a.prepare;
#ifdef _WIN32
    const fs::path data = folder("data"), cache = folder("cache"), state = folder("state");
    std::error_code made;
    fs::create_directories(state, made);
    fs::create_directories(data, made);
    if (platform::lock_file((data / "lock").string(), false)) platform::log_to((state / "log.txt").string());
#elif defined(__APPLE__)
    const fs::path data = folder("Application Support", "data"), cache = folder("Caches", "cache"), state = folder("Logs", "state");
    std::error_code made;
    fs::create_directories(data, made);
    if (platform::lock_file((data / "lock").string(), false)) log_to(state / "log.txt");
    setenv("MVK_CONFIG_FAST_MATH_ENABLED", "0", 0);
    setenv("MVK_CONFIG_LOG_LEVEL", "1", 0);
    setenv("MVK_CONFIG_USE_MTLHEAP", "0", 0);  // draws from a new buffer in a shared heap went missing for good (seen on Apple's virtual GPU)
    if (!getenv("PAINTSPLASH_RELEASE") && platform::lock_file((data / "lock").string())) {
        places::load(data, {});
        if (const fs::path settings = places::all().at(Kind::Settings); !browse::away(settings)) options::load(settings.string());
        const std::string named = full(a.game), game = named.empty() || is_copied(data, named) ? places::all().at(Kind::Game).generic_string() : named;
        const gameid::Build* build = browse::away(game) ? nullptr : build_of(game);
        if (build) environment(release_of(*build, game));
        platform::unlock_file();
        if (build) return platform::start_again(argv, nullptr);
    }
#else
    const fs::path data = folder("XDG_DATA_HOME", ".local/share", "data"), cache = folder("XDG_CACHE_HOME", ".cache", "cache"),
                   state = folder("XDG_STATE_HOME", ".local/state", "state");
    if (!a.prepare && !getenv(kSafeMode) && platform::lock_file((data / "lock").string())) {
        places::load(data, {});
        if (const fs::path settings = places::all().at(Kind::Settings); !browse::away(settings)) options::load(settings.string());
        platform::unlock_file();
        wayland_startup::choose_driver(options::number("hdr", 0) != 0);
    }
#endif
    SDL_SetAppMetadata("Paint Splash", nullptr, "io.github.somecomputerguy.paintsplash");
#ifndef _WIN32
    if (!has_desktop_files()) SDL_SetHint(SDL_HINT_VIDEO_WAYLAND_ALLOW_LIBDECOR, "0");
#endif
    if (!SDL_Init(a.prepare ? 0 : SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) return fail(std::string("no window system: ") + SDL_GetError());
    if (!a.prepare) {
        desktop::wayland_startup::configure();
        desktop::steam_overlay::start();
    }
#ifdef __linux__
    watch_display();
#endif
    use_texts("en fr de it es nl pt ru ja", "");
    const std::string art = (cache / "menu").generic_string();
    Stage stage(art, a.prepare);
    std::error_code e;
    if (!places::portable().empty() && !folders::writable(places::portable()))
        return say(stage, a.windows, ui::text("portable_read_only", {places::shown(places::portable())}));
    const fs::path code = places::portable().empty() ? cache / "code" : cache / "code" / recomp::machine_name();
    for (const fs::path& p : {data, cache / "shaders", code, state}) {
        fs::create_directories(p, e);
        if (e) return say(stage, a.windows, ui::text("pc_cannot_write", {p.string()}));
    }
    if (!platform::lock_file((data / "lock").string(), false)) return say(stage, a.windows, ui::text("pc_running"));
    if (!platform::lock_file((data / "lock").string())) return say(stage, a.windows, ui::text("pc_cannot_write", {data.string()}));
    std::vector<fs::path> closed = {data / "packs", cache, state};
    for (const char* own : {"game-extracting", "game-before-extract", "game-looking", kLeft, "restoring", "save-restored"}) closed.push_back(data / own);
    places::load(data, closed);
    remove_left(data);
    const fs::path copied = data / places::kCopiedFrom;
    const std::string held = whole(copied), named = full(a.game);
    if (!places::wait(stage, a.windows, is_copied(data, named) ? "" : named)) leave();
    if (!places::lock()) return say(stage, a.windows, ui::text("pc_running"));
    updater::use(data.string());
    backup::use(data.string());
    const auto restored = [&] {
        while (!backup::finish() && !a.prepare) {
            if (!stage.is_open() && !stage.open(a.windows)) return false;
            ui::Dialog q;
            q.title = ui::text("backup_title");
            q.text = ui::text("backup_failed", {ui::text("files_not_written")});
            q.buttons = {{ui::text("opt_quit"), ui::Button::Cancel}, {ui::text("folder_try_again"), ui::Button::Main}};
            q.first = 1;
            q.cancel = -1;
            if (const int i = stage.ask(std::move(q)); i == 0 || i == Stage::kClosed) return false;
        }
        return true;
    };
    if (!browse::away(places::all().at(Kind::States)) && !browse::away(places::all().at(Kind::Save))) backup::finish();  // a save folder of the player's own can be away because its exchange was cut off
    if (!places::reachable(stage, a.windows)) leave();
    if (!places::lock()) return say(stage, a.windows, ui::text("pc_running"));
    if (!restored() || !places::change(stage, a.windows) || !restored()) leave();
    options::load(places::all().at(Kind::Settings).string());
    teach::recall();
    profiles::first_start();
    if (getenv(kSafeMode)) options::plain();
    if (options::number("wii_controllers", 0)) SDL_SetHint(SDL_HINT_JOYSTICK_HIDAPI_WII, "1");
    if (options::number("forget_shaders", 0)) {
        fs::remove_all(cache / "shaders", e);
        fs::create_directories(cache / "shaders", e);
        options::set("forget_shaders", 0);
    }
    std::vector<char*> again(argv, argv + argc + 1);
    const auto forget_argument = [&] {
        std::erase_if(again, [&](const char* s) { return s && !a.game.empty() && (a.game == s || "--game=" + a.game == s); });
        a.game.clear();
    };
    std::string news;
    const std::string task = a.prepare ? "" : places::task();
    bool import_again = task == "import_game";
    if (task == "new_game") {
        if (!kept_saves::start_anew(places::all(), data)) menu::tell(ui::text("backup_failed", {ui::text("files_not_written")}));
    } else if (!task.empty() && !import_again) {
        std::vector<std::string> made = ui::setup_look_folders(art);
        for (const char* f : {"code", "menu-figures", "menu-levels"}) made.push_back((cache / f).string());
        const bool save = task == "delete_save", done = save ? backup::delete_save() : backup::remove_game(made);
        news = !done ? ui::text("pc_not_deleted") : save ? "" : ui::text("remove_game_done");
        if (!done && save) menu::tell(news);
        if (!save) forget_argument();
    }
    for (const Kind kind : {Kind::Save, Kind::States})
        if (!places::all().custom(kind)) fs::create_directories(places::all().at(kind), e);
    fs::create_directories(code, e);
    config::packs_dir = (data / (options::is_plain() ? "packs/.none" : "packs")).generic_string();
    setenv("PAINTSPLASH_CS_TASK_PERF", options::number("cs_task_perf", 1) ? "1" : "0", 1);
    setenv("PAINTSPLASH_EXTRA_THREAD", options::number("extra_thread", options::usual_extra_thread()) ? "1" : "0", 1);
    setenv("PAINTSPLASH_HDR", options::number("hdr", 0) ? "1" : "0", 1);
    setenv("PAINTSPLASH_SKIP_FADE", options::number("skip_fade", 1) ? "1" : "0", 1);
    if (!a.windows.handed_over) {
        if (!a.chose_count && options::number("two_windows", 0)) a.windows.count = 2;
        if (options::number("fullscreen", 0)) a.windows.game.fullscreen = a.windows.pad.fullscreen = true;
    }
    std::string software;
    if (a.prepare) {
    } else if (const auto found = windows::graphics(software); found != windows::Graphics::Card)
        return say(stage, a.windows, found == windows::Graphics::None ? ui::text("pc_no_vulkan") : ui::text("pc_slow_graphics", {software}));

    const std::string installed = places::all().at(Kind::Game).generic_string();
    const bool known = is_copied(data, named);
    const std::string copy = known || !a.prepare || named.empty() || browse::away(named) ? "" : copy_of(named);
    if (known || (!copy.empty() && held == copy && !browse::away(installed) && of_game(installed))) forget_argument();
    std::string game = a.game.empty() ? installed : named;
    std::string game_arg;
    Known found;
    if (!look_at(stage, a.windows, game, found)) leave();
    if (!found.build || (!a.game.empty() && found.copy && !folders::same(game, installed))) {
        if (!stage.open(a.windows)) return fail(std::string("cannot open a window: ") + SDL_GetError());
        const std::string lost = a.game.empty() && (a.prepare || game != (data / "game").generic_string()) ? ui::text("pc_not_found", {fs::path(game).make_preferred().string()}) : news;
        const std::string first = a.game.empty() ? "" : game;
        game.clear();
        if (!setup(stage, data.string(), first, lost, game) || !look_at(stage, a.windows, game, found)) leave();
        if (!copy.empty() && !folders::write_whole(copied, copy)) return say(stage, a.windows, ui::text("pc_cannot_write", {data.string()}));
        forget_argument();
        import_again = false;
    }
    if (!import_again && !a.prepare) {
        const AfterCrash next = ask_after_crash(stage, a.windows, game, (state / "captures").string());
        if (next == AfterCrash::Leave) leave();
        import_again = next == AfterCrash::Import;
        if (next == AfterCrash::Safe) {
            setenv(kSafeMode, "1", 1);
            unsetenv("PAINTSPLASH_RELEASE");
        }
    }
    if (import_again) {
        stage.use_look(game);
        if (!stage.is_open() && !stage.open(a.windows)) return fail(std::string("cannot open a window: ") + SDL_GetError());
        const std::string before = game;
        if (!setup(stage, data.string(), "", ui::text("check_choose"), game) || !look_at(stage, a.windows, game, found)) leave();
        if (game != before) forget_argument();
    }
    if (!found.build) return say(stage, a.windows, ui::text("pc_not_found", {game}));
    const std::string release = found.release;
    const char* now = getenv("PAINTSPLASH_RELEASE");
    const auto start_in_place = [&](const ui::SetupPage& page) {
        stage.hand_over(page);
        windows::hand_over(stage.place(a.windows));
        return platform::start_again(again.data(), [&](bool shown) {
            if (shown) return stage.close();
            stage.again();
            SDL_PumpEvents();
            SDL_Delay(16);
        });
    };
    if (!now || release != now) {
        environment(release);
        platform::unlock_file();
#ifdef _WIN32
        if (a.prepare) return platform::start_again(again.data(), [](bool) { SDL_Delay(16); });  // the launcher waits for the end of this process
#endif
        if (!stage.is_open()) return platform::start_again(again.data(), nullptr);
        return start_in_place(prepared(game, code.generic_string()) ? starting() : preparing());
    }
    use_texts(offered(release), getenv("PAINTSPLASH_LANGUAGE"));
    config::game_dir = game;
    config::save_dir = places::all().at(Kind::Save).generic_string();
    setenv("PAINTSPLASH_STATE_DIR", places::all().at(Kind::States).generic_string().c_str(), 1);
    config::cache_dir = (cache / "shaders").generic_string();
    config::code_dir = code.generic_string();
    if (!a.game.empty()) {
        game_arg = "--game=" + game;
        std::replace_if(again.begin(), again.end(), [&](const char* s) { return s && a.game == s; }, game.data());
        std::replace_if(again.begin(), again.end(), [&](const char* s) { return s && "--game=" + a.game == s; }, game_arg.data());
    }
    fs::current_path(state, e);

    const auto forget_start = [] {
        log_flush();
        unsetenv("PAINTSPLASH_RELEASE");
        unsetenv("PAINTSPLASH_LANGUAGE");
        platform::unlock_file();
    };
    const auto start_new = [&] {
        windows::hand_over(stage.place(a.windows));
        forget_start();
        return platform::start_again(again.data(), nullptr);
    };
    const auto updated = [&] {
        const updater::Next next = updater::at_start(stage, a.windows, game);
        if (next == updater::Next::Quit) leave();
        if (next == updater::Next::Restart) forget_start();
        return next == updater::Next::Restart;
    };
    const bool new_player = !has_game_code(code);
    if (!new_player && updated()) return start_in_place(starting());
    const Prepared prepared = prepare(stage, a.windows, config::game_dir, config::code_dir);
    if (prepared == Prepared::Quit) leave();
    if (prepared == Prepared::Remove) {
        places::later("remove_game");
        return start_new();
    }
    if (a.prepare) {
        puts("progress 1 Already built");
        fflush(stdout);
        return 0;
    }
    if (new_player && updated()) return start_in_place(starting());
    lossless::use(data.string());
    mods::use((data / "packs").generic_string(), game);
    if (!windows::open(stage.place(a.windows))) return fail(std::string("cannot open a window: ") + SDL_GetError());
    stage.hand_over(starting());
    pad::init();
    options::apply_all();
    crash_info::set("app", "Paint Splash " + std::string(build::version()) + " (" + build::commit() + ")");
    last_session::prepare(config::save_dir);
    kept_saves::start(data);
    start_begins();
    g_before_end = finish_saves;
    pthread_detach(platform::deep_thread([] {
        platform::set_thread_name("boot");
        LOG("[boot] game %s, saves %s, caches %s", config::game_dir.c_str(), config::save_dir.c_str(), config::cache_dir.c_str());
        boot_runtime();
        gfx::init();
#ifdef __APPLE__
        if (getenv("PAINTSPLASH_SELFTEST")) {
            std::thread(run_selftest).detach();
            std::thread(windows::try_out).detach();
        }
#endif
        start_game_thread();
    }));

    using menu::Wish;
    Wish wish = Wish::None;
    uint64_t covered = 0;
    for (bool open = true; open && wish == Wish::None;) {
        SDL_Event event;
        if (SDL_WaitEventTimeout(&event, menu::is_open() ? 1 : pointer::runs() ? 5 : windows::shown() && !level_page::shown() ? 50 : 15)) {
            do {
                pad::event(event);
                if (menu::is_open()) menu::event(event);
                open &= windows::event(event) && stage.pass(event);
            } while (SDL_PollEvent(&event));
        }
        pad::tick();
        pointer::tick();
        windows::tick();
        last_session::tick();
        start_goes_on(windows::shown());
        if (windows::shown() && pad::settings_wanted()) menu::open();
        wish = menu::tick();
        if (windows::shown()) level_page::tick();
        if (windows::shown() && !covered && !menu::is_open()) overlay::tick(windows::game());
        if (covered && gfx::frames_finished() >= covered) {
            covered = 0;
            platform::shown_again();
            stage.close();
        }
        if (windows::shown()) {
            if (covered) stage.again();
            else {
                windows::look_for_cover();
                updater::clean_up();
            }
            continue;
        }
        if (gfx::game_shown()) {
            windows::show();
            covered = gfx::frames_finished() + kCovered;
            menu::prepare(game, art, offered(release));
        } else if (stage.is_open()) {
            stage.show(starting());
        }
    }
    menu::close(false);
    overlay::hide();
    level_page::stop();
    pad::close();
    const bool restart = wish == Wish::Restart || wish == Wish::Plain;
    static std::atomic<bool> starting_again{false};
    static std::atomic<Uint64> patience{0};
    const auto start_over_again = [&] {
        if (starting_again.exchange(true))
            for (;;) SDL_Delay(1000);
        start_over();
        if (wish == Wish::Plain) setenv(kSafeMode, "1", 1);
        else unsetenv(kSafeMode);
        LOG("[exit] starting again");
        return start_new();
    };
    if (windows::shown()) {
        a.windows = windows::place();
        last_session::leave();
        windows::keep_answering(finish_saves);
        patience = SDL_GetTicks() + kCacheTime;
        std::thread([&] {
            while (SDL_GetTicks() < patience) SDL_Delay(50);
            if (restart && starting_again) return;
            LOG("[exit] the window does not close");
            log_flush();
            _exit(restart ? start_over_again() : 0);
        }).detach();
        const Uint64 stopped = SDL_GetTicks();
        gfx::save_caches();
        const Uint64 written = SDL_GetTicks();
        patience = written + kCloseTime;
        windows::close();
        LOG("[exit] caches written in %llu ms, windows closed in %llu ms", (unsigned long long)(written - stopped), (unsigned long long)(SDL_GetTicks() - written));
    }
    if (restart) return start_over_again();
    start_over();
    leave();
}

}  // namespace desktop

int main(int argc, char** argv) {
    const int result = desktop::run(argc, argv);
    log_flush();
    _exit(result);
}
