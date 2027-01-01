#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <optional>
#include <thread>
#include <vector>

#include "../disc/wua.h"
#include "../release.h"
#include "../runtime.h"
#include "../setup_songs.h"
#include "../ui/texts.h"
#include "file_check.h"
#include "places.h"
#include "stage.h"

namespace desktop {
namespace {

namespace fs = std::filesystem;
using ui::Button;
using ui::text;

constexpr uint64_t kSetupSpace = 300ull << 20, kMegabyte = 1 << 20;
constexpr int kSearchDepth = 4;  // Emulation/roms/wiiu/roms
constexpr size_t kMostFound = 8;
constexpr Uint64 kAtOnce = 150;  // ms: a choice looked at by then needs no page in between
constexpr std::chrono::seconds kSearchTime{6};

std::string read_line(const fs::path& file) {
    std::ifstream in(file);
    std::string s;
    std::getline(in, s);
    return s;
}

bool has_game_folders(const fs::path& p) {
    std::error_code e;
    return fs::is_directory(p / "code", e) && fs::is_directory(p / "content", e) && fs::is_directory(p / "meta", e);
}

bool is_wua(const fs::path& file) {
    fs::path::string_type end = file.extension().native();
    for (auto& c : end)
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return fs::path(end) == ".wua";
}

fs::path find(const fs::path& in, bool archive) {
    fs::path found;
    browse::search({{in, kSearchDepth}}, [&](const fs::path& at, bool folder) {
        if (archive ? folder || !is_wua(at) : !folder || !has_game_folders(at)) return browse::Go::On;
        const bool right = archive || of_game(at.string());
        if (found.empty() || right) found = at;
        return right ? browse::Go::Stop : browse::Go::Past;
    });
    return found;
}

bool right_game(const disc::Archive& archive, const fs::path& look, const std::function<bool()>& stop) {
    std::error_code e;
    fs::remove_all(look, e);
    fs::create_directories(look, e);
    const bool ok = archive.extract_some(look.string(), [](const std::string& f) { return (f.starts_with("code/") && f.ends_with(".rpx")) || f == "meta/meta.xml"; }, stop) &&
                    of_game(look.string());
    fs::remove_all(look, e);
    return ok;
}

// Looks for the game by itself, so that a player with only a controller need not walk through folders
class Finder {
public:
    explicit Finder(fs::path look) : look_(std::move(look)) {}
    ~Finder() { stop(); }

    void start() {
        stop();
        drives_ = browse::drives();
        now_ = std::make_shared<Now>();
        // not joined: a worn-out card can hold a read for long
        std::thread([now = now_, look = look_, drives = drives_] { run(*now, look, drives); }).detach();
    }
    void stop() {
        if (now_) now_->stop = true;
        now_ = nullptr;
    }
    bool drives_changed() const { return browse::drives() != drives_; }
    bool done() const { return now_ && now_->done; }
    const std::vector<fs::path>& found() const { return now_->found; }  // only after done()

private:
    struct Now {
        std::atomic<bool> stop{false}, done{false};
        std::vector<fs::path> found;
    };

    static bool is_game(const fs::path& file, const fs::path& look, const std::function<bool()>& stop) {
        const struct File {
            int fd;
            ~File() { if (fd >= 0) ::close(fd); }
        } opened{::open(file.string().c_str(), O_RDONLY | O_CLOEXEC)};
        if (opened.fd < 0) return false;
        disc::Archive archive;
        std::string error;
        release::Id id;
        bool ok = archive.open(opened.fd, error);
        if (ok && !archive.title_id().empty()) ok = release::of_title(strtoull(archive.title_id().c_str(), nullptr, 16), id);
        return ok && right_game(archive, look, stop);
    }

    static void run(Now& now, const fs::path& look, const std::vector<fs::path>& drives) {
        try {
            look_for(now, look, drives);
        } catch (const std::exception& e) {  // the files are not the player's choice: what was found until then counts
            LOG("[setup] search: %s", e.what());
        }
        now.done = true;
    }

    static void look_for(Now& now, const fs::path& look, const std::vector<fs::path>& drives) {
        std::vector<std::pair<fs::path, int>> from = {{browse::downloads(), 2}};
        std::vector<fs::path> tops = drives;
        tops.insert(tops.begin(), browse::home());
        for (const fs::path& top : tops) from.push_back({top / "Emulation" / "roms" / "wiiu", 2});
        for (const fs::path& top : tops) from.push_back({top, kSearchDepth - 1});
        std::erase_if(from, [](const auto& top) { return browse::is_remote(top.first); });
        const auto end = std::chrono::steady_clock::now() + kSearchTime;
        const auto stop = [&] { return now.stop || std::chrono::steady_clock::now() > end; };
        browse::search(from, [&](const fs::path& at, bool folder) {
            if (stop() || now.found.size() == kMostFound) return browse::Go::Stop;
            if (folder ? has_game_folders(at) && of_game(at.string()) : is_wua(at) && is_game(at, look, stop)) now.found.push_back(at);
            return folder && (has_game_folders(at) || at.filename() == "steamapps") ? browse::Go::Past : browse::Go::On;
        });
    }

    const fs::path look_;
    std::vector<fs::path> drives_;
    std::shared_ptr<Now> now_;
};

uint64_t size_of(const fs::path& folder) {
    std::error_code e;
    uint64_t n = 0;
    for (auto it = fs::recursive_directory_iterator(folder, e); !e && it != fs::recursive_directory_iterator(); it.increment(e)) {
        std::error_code ignored;
        if (it->is_regular_file(ignored)) n += it->file_size(ignored);
    }
    return n;
}

class Setup {
public:
    Setup(Stage& stage, const fs::path& data) : stage_(stage), data_(data), finder_(data / "game-searching") {}

    bool run(const std::string& first, const std::string& problem, std::string& game) {
        problem_ = problem;
        if (of_game(game)) present_ = game;
        Next next = Next::Ask;
        if (!first.empty()) {
            next = take(first);
        } else if (const std::string left = read_line(pending()); !left.empty()) {
            std::error_code e;
            const std::string at = places::all().found(left).string();
            if (fs::exists(at, e)) next = take(at);
            else problem_ = text("pc_not_found", {at});
        }
        if (next == Next::Ask && !stage_.windowless() && browse::only_ours()) finder_.start();
        while (next == Next::Ask) next = welcome();
        game = game_;
        return next == Next::Ready;
    }

private:
    enum class Next { Ask, Ready, Closed };

    fs::path work() const { return data_ / "game-extracting"; }
    fs::path pending() const { return data_ / "game-archive"; }
    fs::path checkpoint() const { return data_ / "game-extracting.state"; }

    void forget() const {
        std::error_code e;
        fs::remove(pending(), e);
        fs::remove(checkpoint(), e);
        fs::remove_all(work(), e);
    }

    Next refuse(const std::string& why) {
        problem_ = why;
        return Next::Ask;
    }

    Next welcome() {
        ui::SetupPage p;
        p.words = problem_;
        p.problem = !problem_.empty() && problem_ != text("check_choose");
        p.info = text("setup_welcome") + "\n\n" + text("pc_folder") + (places::from_hidden_copy() ? "\n\n" + text("portable_hidden") : "");
        p.about = true;
        p.buttons = {{text("setup_extract_files"), Button::Main}, {text("setup_extract_folder"), Button::Normal}};
        if (!present_.empty()) p.buttons.push_back({text("crash_start_game")});
        if (stage_.windowless() && problem_ != text("pc_cannot_write", {data_.string()}) && !problem_.starts_with(text("space_title"))) fputs("wrong-input game ", stdout);
        const std::vector<fs::path> found = finder_.done() ? finder_.found() : std::vector<fs::path>();
        if (!found.empty()) {
            std::error_code e;
            p.list = true;
            p.words = text("pick_found") + (p.problem ? "\n" + problem_ : "");
            for (const fs::path& at : found) p.lines.push_back({places::shown(at.filename()), places::shown(at.parent_path()), fs::is_directory(at, e)});
        }
        const int pressed = stage_.ask(p, [&, looking = !finder_.done(), next = SDL_GetTicks() + browse::kAgain]() mutable {
            if (!browse::only_ours()) return true;
            if (looking && finder_.done()) return looking = false, finder_.found() == found;
            if (SDL_GetTicks() < next) return true;
            next = SDL_GetTicks() + browse::kAgain;
            if (finder_.drives_changed()) finder_.start(), looking = true;
            return true;
        });
        if (pressed == Stage::kNothing) return Next::Ask;
        if (pressed == Stage::kClosed) return Next::Closed;
        if (pressed == Stage::kDropped) return drop(stage_.dropped());
        if (const int i = pressed - (int)p.buttons.size(); i >= 0) return take(found[(size_t)i].string());
        if (pressed == 2) {
            game_ = present_;
            return Next::Ready;
        }
        std::optional<browse::Walk>& walk = pressed == 1 ? folder_ : archive_;
        if (!walk) walk.emplace(pressed == 1 ? browse::Question{browse::Want::Folder} : browse::Question{browse::Want::File, {"wua"}});
        std::string path;
        switch (stage_.choose(p, p.buttons[(size_t)pressed].text, *walk, path)) {
        case Stage::kClosed: return Next::Closed;
        case Stage::kDropped: return drop(path);
        case 0: return take(path);
        default: return Next::Ask;
        }
    }

    Next drop(const std::string& path) { return places::out_of_reach(path) ? refuse(text("pc_out_of_reach", {path})) : take(path); }

    struct Seen {
        bool folder = false, there = false;
        fs::path game, archive;
        std::atomic<bool> done{false};
    };

    Next take(const std::string& path) {
        problem_.clear();
        const auto seen = std::make_shared<Seen>();
        const auto see = [seen, path] {
            std::error_code e;
            seen->folder = fs::is_directory(path, e);
            seen->there = seen->folder || fs::exists(path, e);
            if (seen->folder) seen->game = find(path, false);
            if (seen->folder && seen->game.empty()) seen->archive = find(path, true);
            seen->done = true;
        };
        if (stage_.is_open()) {  // on a thread of its own: a network drive can take its time, or not answer at all
            std::thread(see).detach();
            for (const Uint64 start = SDL_GetTicks(); !seen->done && SDL_GetTicks() - start < kAtOnce;) SDL_Delay(1);
            if (!seen->done) {
                ui::SetupPage page;
                page.words = text("pick_late");
                page.back = 0;
                page.buttons = {{text("opt_back"), ui::Button::Cancel}};
                if (stage_.ask(page, [&] { return !seen->done; }) == Stage::kClosed) return Next::Closed;
                if (!seen->done) return Next::Ask;
            }
        } else {
            see();
        }
        if (!seen->folder) return seen->there ? unpack(path) : refuse(text("pc_not_found", {path}));
        if (!seen->game.empty()) return use(seen->game);
        return seen->archive.empty() ? refuse(text("pc_folder_bad")) : unpack(seen->archive.string());
    }

    bool complete(const fs::path& game, Next& next) {
        const game_check::Result r = game_check::check(game.string(), false);
        if (r.complete()) return true;
        if (stage_.windowless()) {
            next = refuse(text("check_incomplete") + ". " + faults(r));
            return false;
        }
        ui::Dialog q;
        q.title = text("check_incomplete");
        q.text = faults(r) + "\n\n" + text("pc_incomplete");
        q.buttons = {{text("check_other_file"), Button::Main}, {text("check_continue"), Button::Normal}};
        const int pressed = stage_.ask(q);
        next = pressed == Stage::kClosed ? Next::Closed : Next::Ask;
        return pressed == 1;
    }

    Next use(const fs::path& game) {
        if (!of_game(game.string())) return refuse(text("pc_wrong_game"));
        Next next;
        if (!complete(game, next)) return next;
        if (!places::all().set(folders::Kind::Game, game)) return refuse(text("pc_cannot_write", {data_.string()}));
        forget();
        game_ = game.generic_string();
        return Next::Ready;
    }

    std::string said(const std::string& error, const fs::path& archive) const {
        if ((error.starts_with("not a Cemu") || error.ends_with("can't be read")) && !is_wua(archive)) return text("pc_not_wua");
        if (error.find("holds no game") != std::string::npos || error.find("is empty") != std::string::npos) return text("pc_wrong_game");
        if (error.starts_with("cannot")) return text("pc_cannot_write", {data_.string()});
        return text("pc_wua_bad");
    }

    fs::path looking() const { return data_ / "game-looking"; }

    Next unpack(const std::string& path) {
        const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
        if (fd < 0) return refuse(text("pc_wua_bad"));
        const Next next = unpack(path, fd);
        ::close(fd);
        return next;
    }

    Next unpack(const std::string& path, int fd) {
        disc::Archive archive;
        std::string error;
        std::error_code e;
        if (!archive.open(fd, error)) {
            LOG("[setup] %s", error.c_str());
            return refuse(said(error, path));
        }
        const uint64_t have = size_of(work()), all = archive.space() + kSetupSpace, need = all - std::min(all, have), left = fs::space(data_, e).available;
        if (!e && left < need)
            return refuse(text("space_title") + ". " + text("space_text", {std::to_string(need / kMegabyte), std::to_string(left / kMegabyte), std::to_string((need - left) / kMegabyte + 1)}));
        if (!right_game(archive, looking(), [] { return false; })) return refuse(text("pc_wrong_game"));
        if (!archive.matches(checkpoint().string())) forget();
        fs::create_directories(work(), e);
        std::ofstream(pending()) << places::all().written(fs::absolute(path, e)) << "\n";

        const std::string look = looking().generic_string();
        fs::create_directories(look, e);
        const bool pictures = archive.extract_some(look, [](const std::string& f) { return ui::setup_file(f) || setup_songs::first(f); }, [] { return false; });
        if (pictures) stage_.use_look(look);
        const auto forget_looks = [&] {
            stage_.drop_look();
            fs::remove_all(look, e);
        };

        std::atomic<float> done{0};
        std::atomic<bool> cancel{false};
        bool ok = false;
        ui::SetupPage page;
        page.status = text("extract_running");
        const Stage::Work result = stage_.work(page, {text("pc_extract_info"), text("extract_stop_title"), text("extract_stop_text"), [&] { return done.load(); },
            [&] {
                if (pictures) archive.extract_some(look, setup_songs::later, [&] { return cancel.load(); });
                ok = archive.extract(work().string(), [&](uint64_t at, uint64_t total) {
                    done = (float)((double)at / (double)std::max<uint64_t>(1, total));
                    return !cancel;
                }, error, checkpoint().string());
            }, [&] { cancel = true; }});
        if (!ok) {
            LOG("[setup] %s", error.c_str());
            forget_looks();
            if (result == Stage::Work::Closed) return Next::Closed;
            forget();
            return result == Stage::Work::Cancelled ? Next::Ask : refuse(said(error, path));
        }
        Next next;
        if (!complete(work(), next)) {
            forget_looks();
            if (next == Next::Ask) forget();
            return next;
        }
        const fs::path game = data_ / "game", before = data_ / "game-before-extract";
        fs::remove_all(before, e);
        fs::rename(game, before, e);
        fs::rename(work(), game, e);
        if (e) {
            fs::rename(before, game, e);
            forget_looks();
            return refuse(text("pc_cannot_write", {data_.string()}));
        }
        fs::remove_all(before, e);
        places::all().set(folders::Kind::Game, game);
        forget();
        game_ = game.generic_string();
        if (pictures) stage_.keep_look(game_);
        fs::remove_all(look, e);
        return Next::Ready;
    }

    Stage& stage_;
    fs::path data_;
    Finder finder_;
    std::optional<browse::Walk> archive_, folder_;  // stay where the player was
    std::string problem_, game_, present_;
};

}  // namespace

bool setup(Stage& stage, const std::string& data, const std::string& first, const std::string& problem, std::string& game) {
    return Setup(stage, data).run(first, problem, game);
}

}  // namespace desktop
