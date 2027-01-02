#include "game_log.h"

#include <SDL3/SDL.h>
#ifdef _WIN32
#include <windows.h>
#elif defined(__APPLE__)
#include <sys/sysctl.h>
#else
#include <sys/utsname.h>
#endif

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <fstream>
#include <iterator>
#include <vector>

#include "../build_info.h"
#include "../crash_info.h"
#include "../runtime.h"
#include "../vk/vk_window.h"
#include "browse.h"
#include "clean_log.h"
#include "desktop.h"
#include "files_menu.h"
#include "options.h"
#include "places.h"
#include "rows.h"
#include "session_log.h"

namespace desktop::game_log {
namespace {

namespace fs = std::filesystem;
using namespace menu;
using folders::Kind;

std::string whole(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

#ifdef _WIN32
std::string noted(const char* key, const char* name) {
    char value[256] = {};
    DWORD size = sizeof value;
    return RegGetValueA(HKEY_LOCAL_MACHINE, key, name, RRF_RT_REG_SZ, nullptr, value, &size) == ERROR_SUCCESS ? value : "";
}

std::string system_name() {
    const std::string build = noted("SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", "CurrentBuildNumber");
    return std::string(atoi(build.c_str()) >= 22000 ? "Windows 11" : "Windows 10") + ", build " + build;  // the name noted there is "Windows 10" on both
}

std::string processor() { return noted("HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", "ProcessorNameString"); }
#elif defined(__APPLE__)
std::string value_of(const char* what) {
    char value[256] = {};
    size_t size = sizeof value - 1;
    sysctlbyname(what, value, &size, nullptr, 0);
    return value;
}

std::string system_name() { return "macOS " + value_of("kern.osproductversion") + ", " + value_of("hw.model"); }
std::string processor() { return value_of("machdep.cpu.brand_string"); }
#else
std::string line_of(const char* file, const std::string& start) {
    std::ifstream in(file);
    for (std::string line; std::getline(in, line);)
        if (line.starts_with(start))
            if (const size_t at = line.find_first_not_of("=:\t \"", start.size()); at != line.npos) return line.substr(at, line.find_last_not_of('"') + 1 - at);
    return "";
}

std::string system_name() {
    std::string name = line_of(places::in_flatpak() ? "/run/host/os-release" : "/etc/os-release", "PRETTY_NAME");
    utsname u{};
    if (uname(&u) == 0) name += std::string(name.empty() ? "" : ", ") + u.sysname + " " + u.release + " " + u.machine;
    if (const char* desktop = getenv("XDG_CURRENT_DESKTOP")) name += std::string(", ") + desktop;
    return name + (places::in_flatpak() ? ", Flatpak" : !places::app_image().empty() ? ", AppImage" : "");
}

std::string processor() { return line_of("/proc/cpuinfo", "model name"); }
#endif

std::string head() {
    std::string s = "Paint Splash game log\n\n";
    const auto line = [&](const char* what, const std::string& value) { s += std::string(what) + ": " + (value.empty() ? "unknown" : value) + "\n"; };
    line("Version", std::string(build::version()) + ", commit " + build::commit());
    line("System", system_name());
    line("Processor", processor() + ", " + std::to_string(SDL_GetNumLogicalCPUCores()) + " threads, " + std::to_string(SDL_GetSystemRAM()) + " MB of memory");
    const std::string gpu = gfx::gpu_name();
    line("Graphics", gpu.empty() ? "not in use yet, see the session before" : gpu + ", driver " + gfx::driver_info());
    std::string displays;
    int n = 0;
    SDL_DisplayID* all = SDL_GetDisplays(&n);
    for (int i = 0; i < n; i++) {
        char mode[64];
        if (const SDL_DisplayMode* m = SDL_GetCurrentDisplayMode(all[i]); m && snprintf(mode, sizeof mode, "%dx%d at %.2f Hz, ", m->w, m->h, m->refresh_rate) > 0) displays += mode;
    }
    SDL_free(all);
    const char* driver = SDL_GetCurrentVideoDriver();
    line("Displays", displays + (driver ? driver : "no window system"));
    const char *release = getenv("PAINTSPLASH_RELEASE"), *language = getenv("PAINTSPLASH_LANGUAGE");
    line("Game", release ? std::string(release) + ", language " + (language ? language : "unknown") : "not started yet, see the session before");
    line("Safe mode", options::is_plain() ? "yes" : "no");
    s += "Settings that were changed:\n";
    for (const auto& [name, value] : options::all_of("")) s += "  " + name + "=" + value + "\n";
    return s + crash_info::text();
}

clean_log::Personal personal() {
    clean_log::Personal p;
    const auto add = [&](const fs::path& at, const char* instead) {
        if (!at.is_absolute()) return;
        p.folders.push_back({at.string(), instead});
        p.folders.push_back({places::shown(at), instead});
    };
    std::vector<std::string> names;
    std::error_code e;
    const fs::path home = browse::home(), real = fs::canonical(home, e);
    add(home, "~");
    add(real, "~");
    add(config::game_dir, "<game>");
    add(places::all().at(Kind::Game), "<game>");
    add(places::all().at(Kind::Save), "<save>");
    add(places::all().at(Kind::States), "<states>");
    add(places::all().at(Kind::Settings), "<settings>");
    add(places::portable(), "<portable>");
    add(SDL_GetBasePath() ? SDL_GetBasePath() : "", "<program>");
    names.push_back(home.filename().string());
    for (const char* variable : {"USER", "USERNAME", "LOGNAME"})
        if (const char* name = getenv(variable)) names.push_back(name);
    for (const std::string& name : names)
        if (name.size() > 1 && name != "deck") p.names.push_back(name);  // every Steam Deck's, and part of its name
    return p;
}

fs::path newest_crash() {
    fs::path found;
    fs::file_time_type newest;
    std::error_code e;
    for (fs::directory_iterator it(session_log::now().parent_path() / "captures", e), end; !e && it != end; it.increment(e)) {
        const std::string name = it->path().filename().string();
        std::error_code unread;
        const auto time = it->last_write_time(unread);
        if (unread || !name.starts_with("paintsplash_") || !name.ends_with(".log") || (!found.empty() && time < newest)) continue;
        newest = time;
        found = it->path();
    }
    return found;
}

fs::path write(const std::string& head, const clean_log::Personal& personal, const std::vector<fs::path>& folders) {
    log_flush();
    std::string text = head;
    const auto add = [&](const char* what, const fs::path& file) {
        const std::string log = file.empty() ? "" : whole(file);
        text += std::string("\n\n===== ") + what + " =====\n\n" + (log.empty() ? "none\n" : log);
    };
    const fs::path crash = newest_crash();
    add("This session", session_log::now());
    add("The session before", session_log::before());
    add(("Newest crash" + (crash.empty() ? "" : ", " + crash.filename().string())).c_str(), crash);
    text = clean_log::clean(text, personal);
    char name[64];
    const time_t now = time(nullptr);
    struct tm t;
    localtime_r(&now, &t);
    strftime(name, sizeof name, "PaintSplash-log-%Y-%m-%d-%H.%M.%S.txt", &t);
    for (const fs::path& folder : folders)
        if (std::error_code e; fs::is_directory(folder, e) && folders::write_whole(folder / name, text)) return folder / name;
    return {};
}

}  // namespace

std::function<fs::path()> collect() {
    std::vector<fs::path> to;
    for (const fs::path& at : {places::in_flatpak() ? browse::backups() : browse::downloads(), browse::home()})
        if (!browse::away(at)) to.push_back(at);
    if (const fs::path logs = session_log::now(); !logs.empty()) to.push_back(logs.parent_path());
    return [head = head(), personal = personal(), to] { return write(head, personal, to); };
}

ui::Dialog show(const fs::path& file) {
    if (!file.empty()) places::open(file.parent_path());
    ui::Dialog d;
    d.title = text("game_log_share");
    d.text = file.empty() ? text("game_log_failed") : text("pc_log_saved", {places::shown(file)});
    d.buttons = {{text("opt_ok"), ui::Button::Close}, {text("crash_github"), ui::Button::Main, "crash_github.png"}};
    return d;
}

void new_issue(const std::string& title) {
    SDL_OpenURL(("https://github.com/SomeComputerGuy/paintsplash/issues/new" + (title.empty() ? "" : "?title=" + title)).c_str());
}

ui::Row row() {
    return {.kind = Row::Open, .label = text("game_log_share"), .hint = text("pc_log_hint"), .act = [](int) {
                files_menu::work("crash_github_collecting", [job = collect()]() -> std::function<void()> {
                    return [file = job()] {
                        g_view.ask(show(file), [](int i) {
                            if (i == 1) new_issue();
                        });
                    };
                });
            }};
}

}  // namespace desktop::game_log
