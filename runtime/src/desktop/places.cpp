#include "places.h"

#include <SDL3/SDL.h>
#ifdef __linux__
#include <sys/xattr.h>
#endif

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <future>
#include <memory>
#include <optional>
#include <thread>

#include "../on_thread.h"
#include "../platform.h"
#include "../ui/texts.h"

namespace desktop::places {
namespace {

namespace fs = std::filesystem;
using folders::Kind;
using ui::Button;
using ui::text;

constexpr uint64_t kMegabyte = 1 << 20;
constexpr auto kQuick = std::chrono::milliseconds(1000), kShown = std::chrono::milliseconds(1500), kStuck = std::chrono::milliseconds(10000);
constexpr Kind kWritten[] = {Kind::Save, Kind::States, Kind::Settings};

fs::path g_data;

fs::path program_folder() {
    const char* base = SDL_GetBasePath();
    const fs::path at = fs::path(base ? base : ".");
    return at.has_filename() ? at : at.parent_path();
}

fs::path beside_program() {
    const fs::path at = program_folder();
#ifdef __linux__
    if (const fs::path image = app_image(); !image.empty()) return image.parent_path();
#elif defined(__APPLE__)
    if (const fs::path bundle = at.parent_path().parent_path(); bundle.extension() == ".app") return bundle.parent_path();
#endif
    return at;
}

int ask(Stage& stage, const char* title, const std::string& words, std::vector<Button> buttons, int first = -1) {
    ui::Dialog q;
    q.title = text(title);
    q.text = words;
    q.buttons = std::move(buttons);
    q.first = first;
    q.cancel = -1;
    return stage.ask(std::move(q));
}

bool on_network(const fs::path& path) {
    // What the portal passes on to a Flatpak looks like a network drive, so the place it has on the system counts.
    // There, the desktop's own connections to network drives are below /run/user, which the Flatpak does not see
    const fs::path at = shown(path);
    const std::string where = at.string();
    if (!in_flatpak() || !where.starts_with("/run/user/")) return browse::on_network(at);
    return where.find("/doc/") == where.npos;  // still the portal's: it did not tell
}

std::string megabytes(uint64_t bytes) { return std::to_string((bytes + kMegabyte - 1) / kMegabyte); }

}  // namespace

folders::Places& all() {
    static folders::Places places;
    return places;
}

fs::path app_image() {
    const char *image = getenv("APPIMAGE"), *mount = getenv("APPDIR");
    return image && mount && *mount && folders::inside(program_folder(), mount) ? fs::path(image) : fs::path();
}

bool by_launcher() {
    const char* set = getenv("RECOMPLAUNCHER");
    return set && !strcmp(set, "1");
}

const fs::path& portable() {
    static const fs::path found = [] {
        if (const char* data = getenv("RECOMPLAUNCHER_DATA"); by_launcher() && data && *data) return fs::path(data);
        std::error_code e;
        const fs::path at = beside_program() / "portable";
        return fs::is_directory(at, e) ? at : fs::path();
    }();
    return found;
}

bool from_hidden_copy() {
#ifdef __APPLE__
    return beside_program().string().find("/AppTranslocation/") != std::string::npos;
#else
    return false;
#endif
}

bool in_flatpak() {
    static const bool flatpak = SDL_GetSandbox() == SDL_SANDBOX_FLATPAK;
    return flatpak;
}

bool out_of_reach(const fs::path& file) {
    std::error_code e;
    return in_flatpak() && (browse::away(file) || !fs::exists(file, e));
}

std::string shown(const fs::path& path) {
#ifdef __linux__
    // what the player chose is /run/user/ID/doc/NUMBER/NAME in a Flatpak; the portal tells where it really is.
    // Not asked for NUMBER itself: there portal 1.18 answers with whatever is in its memory.
    if (in_flatpak() && path.is_absolute()) {
        fs::path at = path.lexically_normal(), below;
        if (!at.has_filename()) at = at.parent_path();
        for (char real[4096]; at.has_relative_path() && at.parent_path().filename() != "doc"; at = at.parent_path()) {
            const ssize_t n = getxattr(at.c_str(), "user.document-portal.host-path", real, sizeof real);
            if (n > 0 && real[0] == '/') {
                const fs::path found = std::string(real, strnlen(real, (size_t)n));
                return (below.empty() ? found : found / below).string();
            }
            below = below.empty() ? at.filename() : at.filename() / below;
        }
    }
#endif
    return fs::path(path).make_preferred().string();
}

bool open(const fs::path& folder) {
    std::error_code e;
    std::string address = "file://";
    const std::string path = fs::absolute(folder, e).generic_string();
    if (!path.starts_with('/')) address += '/';
    for (const unsigned char c : path) {
        char out[4];
        snprintf(out, sizeof out, isalnum(c) || strchr("/:-_.~", c) ? "%c" : "%%%02X", c);
        address += out;
    }
    return SDL_OpenURL(address.c_str());
}

bool to_copy(const fs::path& game) { return on_network(game) && !on_network(g_data); }

std::string label(Kind kind) {
    static const char* const names[] = {"opt_group_files", "folder_save", "opt_page_states", "backup_import_settings"};
    return text(names[(int)kind]);
}

std::string day(int64_t at) {
    const time_t time = (time_t)at;
    struct tm t;
    char out[32];
    localtime_r(&time, &t);
    strftime(out, sizeof out, "%Y-%m-%d %H:%M", &t);
    return out;
}

void load(const fs::path& data, const std::vector<fs::path>& closed) {
    g_data = data;
    all().read(data / "folders", data, closed, !portable().empty());
    // other threads can wait for a drive, this one draws
    folders::g_away = [](const fs::path& path) { return SDL_IsMainThread() && browse::away(path); };
}

bool wait(Stage& stage, const windows::Options& options, const std::string& also) {
    std::vector<fs::path> needed = all().needed();
    if (!also.empty()) needed.push_back(also);
    const auto answered = [&] { return std::all_of(needed.begin(), needed.end(), browse::answered); };
    if (stage.wait(answered, [] { return text("pick_late"); }, browse::kGiveUp, &options) == Stage::kClosed) return false;
    all().mend();
    return true;
}

bool lock() {
    for (const Kind kind : {Kind::Save, Kind::States}) {
        if (!all().custom(kind) || all().missing(kind)) continue;
        std::error_code e;
        const fs::path base = all().at(kind).parent_path(), found = fs::canonical(base, e);
        if (!platform::lock_file(((e ? base : found) / ".paintsplash.lock").string(), false)) return false;
    }
    return true;
}

bool reachable(Stage& stage, const windows::Options& options) {
    for (;;) {
        std::vector<Kind> gone;
        std::string where;
        for (const Kind kind : kWritten)
            if (all().missing(kind)) {
                gone.push_back(kind);
                where += (where.empty() ? "" : "\n") + label(kind) + ": " + shown(all().at(kind));
            }
        if (gone.empty()) return true;
        if (!stage.is_open() && !stage.open(options)) return false;
        std::vector<Button> buttons = {{text("opt_quit"), Button::Cancel}, {text("folder_try_again"), Button::Main}};
        const bool offers_usual = std::none_of(gone.begin(), gone.end(), [](Kind kind) { return all().lost(kind); });
        if (offers_usual) buttons.insert(buttons.begin() + 1, {text("folder_usual"), Button::Normal});
        const int i = ask(stage, "folder_missing_title", text("folder_missing_text", {where}), buttons, (int)buttons.size() - 1);
        if (i == Stage::kClosed || i == 0) return false;
        if (!offers_usual || i != 1) {
            if (!wait(stage, options)) return false;
            continue;
        }
        std::string words;
        if (std::find(gone.begin(), gone.end(), Kind::Save) != gone.end()) {
            const fs::path usual = all().standard(Kind::Save);
            words = (folders::holds(Kind::Save, usual) ? text("folder_missing_save", {day(folders::changed(Kind::Save, usual))}) : text("folder_missing_no_save")) + "\n\n";
        }
        const int sure = ask(stage, "folder_missing_sure", words + text("folder_missing_back"), {{text("opt_back"), Button::Cancel}, {text("folder_usual"), Button::Normal}}, 0);
        if (sure == Stage::kClosed) return false;
        if (sure != 1) continue;
        for (const Kind kind : gone) all().set(kind, all().standard(kind));
    }
}

bool change(Stage& stage, const windows::Options& options) {
    struct Change {
        folders::Job job;
        folders::Copy copy = {};
        std::atomic<float> done{0};
        std::atomic<bool> stop{false};
    };
    const auto now = std::make_shared<Change>();
    if (!all().take(now->job)) return true;
    const fs::path from = all().at(now->job.kind);
    const folders::Copy& copy = now->copy;
    now->copy.progress = [now = now.get()](uint64_t at, uint64_t total) {
        now->done = total ? (float)((double)at / (double)total) : 0;
        return !now->stop;
    };
    std::future<std::optional<folders::Result>> running = on_thread([now] { return std::optional(all().run(now->job, now->copy)); });
    if (running.wait_for(kQuick) != std::future_status::ready) {
        if (!stage.is_open() && !stage.open(options)) return now->stop = true, false;
        ui::SetupPage page;
        page.status = text("folder_copying");
        const Stage::Work end = stage.work(page, {text("folder_copy_info"), text("folder_stop_title"), text("folder_stop_text"), [&] { return now->done.load(); },
            [&] {
                std::this_thread::sleep_for(kShown);
                while (!ready(running) && !now->stop) running.wait_for(kShown);
                running.wait_for(kStuck);
            }, [&] { now->stop = true; }});
        if (end == Stage::Work::Closed || !ready(running)) return false;  // one that is stuck in a drive ends with the program
    }
    const folders::Result result = running.get().value_or(folders::Result::NotWritten);
    if (result == folders::Result::Done || result == folders::Result::Stopped) return true;
    if (!stage.is_open() && !stage.open(options)) return false;
    const std::string why = result == folders::Result::NoSpace ? text("space_text", {megabytes(copy.need), megabytes(copy.free), megabytes(copy.need - std::min(copy.need, copy.free))})
                            : text(result == folders::Result::Different ? "folder_different" : "folder_not_written");
    return ask(stage, "folder_failed_title", why + "\n\n" + text("folder_failed_text", {shown(from)}), {{text("opt_ok"), Button::Main}}) != Stage::kClosed;
}

bool later(const std::string& task) { return folders::write_whole(g_data / "at-start", task + "\n"); }

std::string task() {
    const fs::path file = g_data / "at-start";
    std::string found;
    {
        std::ifstream in(file);
        std::getline(in, found);
    }
    std::error_code e;
    fs::remove(file, e);
    return e ? "" : found;
}

}  // namespace desktop::places
