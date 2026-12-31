#include "updater.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <thread>

#include "../build_info.h"
#include "../folders.h"
#include "../platform.h"
#include "../recomp/loader.h"
#include "../runtime.h"
#include "../ui/texts.h"
#include "options.h"
#include "places.h"
#include "update_install.h"
#include "web.h"

namespace desktop::updater {
namespace {

namespace fs = std::filesystem;
using ui::Button;
using ui::text;
using update_install::Kind;
using update::Found;

constexpr const char *kWait = "update_wait", *kFailed = "update_failed", *kSkipped = "update_skip", *kLooked = "PAINTSPLASH_LOOKED";
constexpr Uint64 kQuick = 700, kLongest = 2000;
constexpr uint64_t kSpare = 50ull << 20;
#ifdef PAINTSPLASH_UPDATES
const bool kRelease = !places::by_launcher();
#else
constexpr bool kRelease = false;
#endif
#if defined(__aarch64__)
#define CPU "aarch64"
#else
#define CPU "x86_64"
#endif
#if defined(_WIN32)
constexpr const char* kName = "paintsplash-windows-" CPU;
#elif defined(__APPLE__)
#if defined(__aarch64__)
constexpr const char* kName = "paintsplash-macos-arm64";
#else
constexpr const char* kName = "paintsplash-macos-x86_64";
#endif
#else
constexpr const char* kName = "paintsplash-linux-" CPU;
#endif

fs::path g_note;
update_install::Program g_program;

update_install::Program find_program() {
    const fs::path own = platform::program_file();
    std::error_code e;
#if defined(__APPLE__)
    if (const fs::path bundle = own.parent_path().parent_path().parent_path(); bundle.extension() == ".app") return {Kind::Bundle, bundle};
    return {};
#elif defined(__linux__)
    if (const fs::path image = places::app_image(); !image.empty()) return {Kind::Image, fs::canonical(image, e)};
#endif
    return {Kind::Folder, own};
}

update::Package package() {
#ifdef __linux__
    const char* const ending = places::in_flatpak() ? ".flatpak" : g_program.kind == Kind::Image ? ".AppImage" : ".tar.gz";
#else
    const char* const ending = ".zip";
#endif
    return {kName, ending, recomp::code_mark()};
}

void keep(const update::Release& r, bool go) {
    folders::write_whole(g_note, (go ? "go\n" : "found\n") + r.version + "\n" + r.url + "\n" + std::to_string(r.size) + "\n" + r.sha256 + "\n" + std::to_string(r.prepares) + "\n" + r.notes);
}

bool kept(update::Release& r, bool& go) {
    std::ifstream in(g_note);
    std::string state, size, prepares;
    if (!std::getline(in, state) || !std::getline(in, r.version) || !std::getline(in, r.url) || !std::getline(in, size) || !std::getline(in, r.sha256) || !std::getline(in, prepares)) return false;
    r.notes.assign(std::istreambuf_iterator<char>(in), {});
    r.size = strtoull(size.c_str(), nullptr, 10);
    r.prepares = prepares != "0";
    go = state == "go";
    const update::Package own = package();
    return r.size && r.url.ends_with("/" + own.name + "-v" + r.version + own.ending) && update::newer(r.version, build::version());
}

void forget() {
    std::error_code e;
    fs::remove(g_note, e);
    update_install::forget(g_program);
}

// the version that wrote the list, then the skipped ones: another version starts with an empty list
std::string skip_list() {
    const std::string own = build::version(), list = options::word(kSkipped);
    return list.starts_with(own + " ") ? list : own;
}

bool skipped(const update::Release& r) { return r.version == options::word(kFailed) || (skip_list() + " ").find(" " + r.version + " ") != std::string::npos; }

int64_t waits_until() { return atoll(options::word(kWait).c_str()); }

std::string megabytes(uint64_t bytes) { return std::to_string((bytes + (1 << 20) - 1) >> 20); }

uint64_t needed(const update::Release& r) { return r.size * (g_program.kind == Kind::Image ? 1 : 4) + kSpare; }

uint64_t free_space() {
    std::error_code e;
    const auto space = fs::space(g_program.file.parent_path(), e);
    if (e) return UINT64_MAX;
    const auto there = fs::file_size(update_install::download(g_program), e);
    return space.available + (e ? 0 : there);
}

enum class Answer { Left, Right, Page, Closed };

Answer ask(Stage& stage, const std::string& words, const char* left, const char* right, const update::Release* offer, bool page = false) {
    ui::SetupPage p;
    p.words = words;
    if (offer) p.buttons = {{text("update_notes")}, {text("update_skip")}};
    p.back = (int)p.buttons.size();
    p.buttons.push_back({text(left), Button::Cancel});
    if (page && right) p.buttons.push_back({text("pc_update_open")});
    p.buttons.push_back({text(right ? right : "pc_update_open"), Button::Main});
    for (;;) {
        const int pressed = stage.ask(p);
        if (pressed == Stage::kClosed) return Answer::Closed;
        if (pressed == p.back) return Answer::Left;
        if (pressed < 0) continue;
        if (offer && pressed == 0) {
            ui::Dialog d;
            d.title = text("update_notes");
            d.text = offer->notes;
            d.buttons = {{text("opt_ok"), Button::Close}};
            d.reader = true;
            if (stage.ask(std::move(d)) == Stage::kClosed) return Answer::Closed;
        } else if (offer && pressed == 1) {
            options::set(kSkipped, skip_list() + " " + offer->version);
            return Answer::Left;
        } else if (right && pressed == (int)p.buttons.size() - 1) return Answer::Right;
        else SDL_OpenURL(kPage);
    }
}

Next later() {
    forget();
    return Next::Play;
}

Next after(Answer answer) { return answer == Answer::Closed ? Next::Quit : later(); }

enum class Outcome { Installed, Stopped, Lost, Damaged, Full, Failed };

Next install(Stage& stage, const update::Release& r) {
    const auto problem = [&](const std::string& heading, const std::string& why, bool page = false) { return ask(stage, heading + "\n\n" + why, "cs_offer_later", "folder_try_again", nullptr, page); };
    const std::string heading = text("update_stopped", {r.version});
    keep(r, false);
    for (;;) {
        std::atomic<bool> stop{false}, installing{false};
        std::atomic<uint64_t> done{0};
        Outcome outcome = Outcome::Failed;
        const fs::path file = update_install::download(g_program);
        const auto enough = [&] { return free_space() >= needed(r); };
        const auto run = [&] {
            if (!update_install::take(g_program)) return Outcome::Failed;
            if (!update_load::holds(file, r)) {
                const update_load::Result loaded = update_load::load(r, file, done, stop);
                if (stop) return Outcome::Stopped;
                if (loaded != update_load::Result::Done) {
                    std::error_code e;
                    fs::remove(file, e);
                }
                if (loaded == update_load::Result::NotWritten) return enough() ? Outcome::Failed : Outcome::Full;
                if (loaded == update_load::Result::Damaged) return Outcome::Damaged;
                if (loaded == update_load::Result::Lost) return Outcome::Lost;
            }
            done = r.size;
            installing = true;
            if (stop) return Outcome::Stopped;
            const update_install::Update u{kName, build::version(), r.version};
            const update_install::Unpacked unpacked = update_install::unpack(g_program, u);
            if (unpacked == update_install::Unpacked::Damaged) {
                std::error_code e;
                fs::remove(file, e);
                return Outcome::Damaged;
            }
            if (unpacked == update_install::Unpacked::NotWritten) return enough() ? Outcome::Failed : Outcome::Full;
            return update_install::swap(g_program, u) ? Outcome::Installed : Outcome::Failed;
        };
        Stage::Work work = Stage::Work::Done;
        if (enough()) {
            ui::SetupPage page;
            page.status = text("update_running", {r.version});
            page.words = text("update_closes") + "\n" + text("update_states");
            Stage::Job job;
            job.info = text("update_info");
            job.stop = text("update_play");
            job.progress = [&] { return (float)((double)done / (double)r.size); };
            job.detail = [&] { return installing ? text("update_installing") : text("extract_detail_short", {std::to_string(done >> 20), megabytes(r.size)}); };
            job.fixed = [&] { return installing.load(); };
            job.work = [&] {
                platform::set_thread_name("update");
                outcome = run();
                update_install::leave(g_program);
            };
            job.cancel = [&] { stop = true; };
            work = stage.work(page, job);
        } else outcome = Outcome::Full;
        LOG("[update] %s to %s: %d", build::version(), r.version.c_str(), (int)outcome);
        if (outcome == Outcome::Installed) {
            std::error_code e;
            fs::remove(g_note, e);
            if (work == Stage::Work::Closed) return Next::Quit;
            platform::use_program((g_program.kind == Kind::Bundle ? g_program.file / "Contents/MacOS/paintsplash" : g_program.file).string());
            return Next::Restart;
        }
        if (work == Stage::Work::Closed) return Next::Quit;
        if (work == Stage::Work::Cancelled) return later();
        Answer answer;
        if (outcome == Outcome::Full) {
            const uint64_t needs = (needed(r) + (1 << 20) - 1) >> 20, has = free_space() >> 20;
            answer = problem(text("space_title"), text("space_text", {std::to_string(needs), std::to_string(has), std::to_string(std::max<uint64_t>(1, needs - std::min(needs, has)))}));
        } else if (outcome == Outcome::Lost) answer = problem(heading, text("update_lost"));
        else {
            options::set(kFailed, r.version);
            answer = problem(heading, outcome == Outcome::Damaged ? text("update_bad") : text("update_failed", {build::version()}) + "\n\n" + text("pc_update_page", {kPage}), outcome != Outcome::Damaged);
        }
        if (answer != Answer::Right) return after(answer);
    }
}

bool open(Stage& stage, const windows::Options& options, const std::string& game) {
    stage.use_look(game);
    return stage.is_open() || stage.open(options);
}

bool look(Stage& stage, const windows::Options& options, const std::string& game, update_load::Check& found, bool& closed) {
    Search search(options::number(kPre, 0) != 0);
    const Uint64 start = SDL_GetTicks();
    ui::SetupPage page;
    page.status = text("update_looking");
    for (Uint64 passed; !search.finished() && (passed = SDL_GetTicks() - start) < kLongest;) {
        if (passed > kQuick && (stage.is_open() || open(stage, options, game))) {
            for (SDL_Event e; SDL_PollEvent(&e);) closed |= !stage.pass(e);
            if (closed) return false;
            stage.show(page);
        }
        SDL_Delay(16);
    }
    if (!search.finished()) return search.go_on_alone(), false;
    const update_load::Check now = search.result();
    if (now.seen != Found::Limited || found.release.version.empty()) found = now;
    else found.seen = Found::Newer;
    return true;
}

}  // namespace

struct Search::Shared {
    std::mutex mutex;
    std::atomic<bool> stop{false}, finished{false};
    bool alone = false;
    update_load::Check check;
};

Search::Search(bool pre) : shared_(std::make_shared<Shared>()) {
    std::thread([s = shared_, pre, package = package(), wait = waits_until(), failed = options::word(kFailed)] {
        platform::set_thread_name("update");
        s->check = update_load::check(build::version(), package, pre, wait, s->stop);
        const std::lock_guard lock(s->mutex);
        s->finished = true;
        if (s->alone && s->check.seen == Found::Newer && s->check.release.version != failed) keep(s->check.release, false);
    }).detach();
}

Search::~Search() {
    const std::lock_guard lock(shared_->mutex);
    if (!shared_->alone) shared_->stop = true;
}

bool Search::finished() const { return shared_->finished; }

void Search::go_on_alone() {
    const std::lock_guard lock(shared_->mutex);
    shared_->alone = true;
    if (shared_->finished && shared_->check.seen == Found::Newer) keep(shared_->check.release, false);
}

update_load::Check Search::result() {
    const std::lock_guard lock(shared_->mutex);
    if (shared_->check.seen == Found::Limited) options::set(kWait, std::to_string(shared_->check.again));
    return shared_->check;
}

bool offered() { return kRelease; }

void use(const std::string& data) {
    if (!kRelease) return;
    g_note = fs::path(data) / "update";
    g_program = find_program();
    if (g_program.file.empty()) return;
    const fs::path was = g_program.file;
    update_install::repair(g_program, kName, build::version());
    if (g_program.file != was) platform::use_program(g_program.file.string());
}

void clean_up() {
    constexpr Uint64 kPause = 1000;
    static int tries = 30;
    static Uint64 next = 0;
    if (!tries || SDL_GetTicks() < next) return;
    if (!kRelease || g_program.file.empty() || !update_install::left_over(g_program, build::version())) return (void)(tries = 0);
    update_install::repair(g_program, kName, build::version());
    next = SDL_GetTicks() + kPause;
    tries--;
}

bool can_install() { return !g_program.file.empty() && !places::in_flatpak() && !places::from_hidden_copy() && update_install::can_replace(g_program); }

std::string title(const update::Release& r) { return text("update_new_title", {r.version}); }

std::string about(const update::Release& r) {
    return text("update_new_text", {build::version(), megabytes(r.size)}) + (r.prepares ? "\n\n" + text("update_maybe_whole") : "") +
           "\n\n" + (can_install() ? text("update_states") : places::in_flatpak() ? text("pc_update_flatpak", {kPage}) : text("pc_update_folder", {places::shown(g_program.file.parent_path()), kPage}));
}

void install_at_restart(const update::Release& r) { keep(r, true); }

Next at_start(Stage& stage, const windows::Options& options, const std::string& game) {
    if (!kRelease || stage.windowless() || options::is_plain() || !web::available()) return Next::Play;
    if (options::word(kAuto).empty()) {
        if (!open(stage, options, game)) return Next::Play;
        const Answer answer = ask(stage, text("update_ask_title") + "\n\n" + text("update_ask_text"), "update_no", "update_yes", nullptr);
        if (answer == Answer::Closed) return Next::Quit;
        options::set(kAuto, answer == Answer::Right);
    }
    const bool before = getenv(kLooked) != nullptr, automatic = options::number(kAuto, 0) != 0;
    setenv(kLooked, "1", 1);
    update_load::Check found;
    bool go = false;
    const bool known = kept(found.release, go);
    if (!known || !go) {
        if (before) return Next::Play;
        const bool usable = known && automatic && !skipped(found.release) && (options::number(kPre, 0) || found.release.version.find('-') == std::string::npos);
        if (!usable) forget();
        if (!automatic) return Next::Play;
        bool closed = false;
        const bool answered = look(stage, options, game, found, closed);
        if (closed) return Next::Quit;
        if (answered && found.seen == Found::Nothing) return later();
        if (answered ? found.seen != Found::Newer || skipped(found.release) : !usable) return Next::Play;
    }
    const update::Release& r = found.release;
    if (!open(stage, options, game)) return Next::Play;
    if (!can_install()) {
        if (!places::in_flatpak()) options::set(kFailed, r.version);
        return after(ask(stage, title(r) + "\n\n" + about(r), "cs_offer_later", nullptr, &r));
    }
    if (!go) {
        const Answer answer = ask(stage, title(r) + "\n\n" + about(r), "cs_offer_later", "update_go", &r);
        if (answer != Answer::Right) return after(answer);
    }
    return install(stage, r);
}

}  // namespace desktop::updater
