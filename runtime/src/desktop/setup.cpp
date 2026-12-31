#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <vector>

#include "../disc/wua.h"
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
constexpr int kSearchDepth = 3;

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
    std::error_code e;
    if (!archive && has_game_folders(in)) return in;
    std::vector<fs::path> found;
    for (auto it = fs::recursive_directory_iterator(in, fs::directory_options::skip_permission_denied, e); !e && it != fs::recursive_directory_iterator(); it.increment(e)) {
        std::error_code ignored;
        if (it->is_directory(ignored)) {
            if (!archive && has_game_folders(it->path())) found.push_back(it->path());
            if (it.depth() >= kSearchDepth) it.disable_recursion_pending();
        } else if (archive && is_wua(it->path())) found.push_back(it->path());
    }
    std::sort(found.begin(), found.end());
    for (const fs::path& p : found)
        if (archive || of_game(p.string())) return p;
    return found.empty() ? fs::path() : found[0];
}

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
    Setup(Stage& stage, const fs::path& data) : stage_(stage), data_(data) {}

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
        p.problem = problem_ != text("check_choose");
        p.info = text("setup_welcome") + "\n\n" + text("pc_folder") + (places::from_hidden_copy() ? "\n\n" + text("portable_hidden") : "");
        p.about = true;
        p.buttons = {{text("setup_extract_files"), Button::Main}, {text("setup_extract_folder"), Button::Normal}};
        if (!present_.empty()) p.buttons.push_back({text("crash_start_game")});
        if (stage_.windowless() && problem_ != text("pc_cannot_write", {data_.string()}) && !problem_.starts_with(text("space_title"))) fputs("wrong-input game ", stdout);
        const int pressed = stage_.ask(p);
        if (pressed == Stage::kClosed) return Next::Closed;
        if (pressed == Stage::kDropped) return take(stage_.dropped());
        if (pressed == 2) {
            game_ = present_;
            return Next::Ready;
        }
        bool failed = false;
        const std::string path = stage_.choose(p, pressed == 1, failed);
        if (failed) return refuse(text("pc_no_chooser"));
        return path.empty() ? Next::Ask : take(path);
    }

    Next take(const std::string& path) {
        std::error_code e;
        problem_.clear();
        if (!fs::is_directory(path, e)) return fs::exists(path, e) ? unpack(path) : refuse(text(places::in_flatpak() ? "pc_out_of_reach" : "pc_not_found", {path}));
        const fs::path game = find(path, false);
        if (!game.empty()) return use(game);
        const fs::path archive = find(path, true);
        return archive.empty() ? refuse(text("pc_folder_bad")) : unpack(archive.string());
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

    bool right_game(const disc::Archive& archive) const {
        const fs::path look = looking();
        std::error_code e;
        fs::remove_all(look, e);
        fs::create_directories(look, e);
        const bool ok = archive.extract_some(look.string(), [](const std::string& f) { return (f.starts_with("code/") && f.ends_with(".rpx")) || f == "meta/meta.xml"; },
                                             [] { return false; }) && of_game(look.string());
        fs::remove_all(look, e);
        return ok;
    }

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
        if (!right_game(archive)) return refuse(text("pc_wrong_game"));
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
    std::string problem_, game_, present_;
};

}  // namespace

bool setup(Stage& stage, const std::string& data, const std::string& first, const std::string& problem, std::string& game) {
    return Setup(stage, data).run(first, problem, game);
}

}  // namespace desktop
