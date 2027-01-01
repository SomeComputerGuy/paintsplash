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
#include <vector>

#include "../disc/wua.h"
#include "../on_thread.h"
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
constexpr std::chrono::seconds kSearchTime{6};
constexpr std::chrono::milliseconds kLook{100}, kStuck{1000};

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

using Stop = std::function<bool()>;

fs::path find(const fs::path& in, bool archive, const Stop& stop) {
    fs::path found;
    browse::search({{in, kSearchDepth}}, [&](const fs::path& at, bool folder) {
        if (stop()) return browse::Go::Stop;
        if (archive ? folder || !is_wua(at) : !folder || !has_game_folders(at)) return browse::Go::On;
        const bool right = archive || of_game(at.string());
        if (found.empty() || right) found = at;
        return right ? browse::Go::Stop : browse::Go::Past;
    });
    return found;
}

// For each look a folder of its own: one that was left can still be writing when the next begins
fs::path fresh(const fs::path& in) {
    static std::atomic<int> count{0};
    return in / std::to_string(++count);
}

bool right_game(const disc::Archive& archive, const fs::path& look, const Stop& stop) {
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
        on_thread([now = now_, look = fresh(look_), drives = drives_] { return run(*now, look, drives), true; });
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

    static bool is_game(const fs::path& file, const fs::path& look, const Stop& stop) {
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

// Shared with the thread that copies: a drive that is gone can hold it for long, and it is left behind then
struct Copying {
    folders::Copy job;
    std::atomic<float> done{0};
    std::atomic<bool> stop{false}, gone{false};
};

// What the player chose. Shared with the thread that reads it
struct Opened {
    int fd = -1;
    disc::Archive archive;
    std::string error;
    bool open = false, right = false, pictures = false;
    std::atomic<bool> stop{false};
    ~Opened() { close_later(fd); }
};

class Setup {
public:
    Setup(Stage& stage, const fs::path& data) : stage_(stage), data_(data), finder_(data / "game-searching") { clean(); }
    ~Setup() { clean(); }

    bool run(const std::string& first, const std::string& problem, std::string& game) {
        problem_ = problem;
        present_ = game;
        Next next = Next::Ask;
        if (places::all().custom(folders::Kind::Game)) again_ = places::all().at(folders::Kind::Game).make_preferred().string();
        if (!first.empty()) {
            next = take(first);
        } else if (const std::string left = read_line(pending()); !left.empty()) {
            again_ = places::all().found(left).string();
            next = take(again_, browse::kGiveUp);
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

    void clean() const {
        std::error_code e;
        for (const char* left : {"game-searching", "game-looking"}) fs::remove_all(data_ / left, e);
    }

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
        const bool again = problem_ == text("pc_not_found", {again_});
        p.buttons = {{text("setup_extract_files"), again ? Button::Normal : Button::Main}, {text("setup_extract_folder"), Button::Normal}};
        if (again) p.buttons.push_back({text("folder_try_again"), Button::Main});
        else if (!present_.empty()) p.buttons.push_back({text("crash_start_game")});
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
        if (pressed == 2 && again) return take(again_, browse::kGiveUp);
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

    Next drop(const std::string& path) { return take(path, 0, places::in_flatpak() ? "pc_out_of_reach" : "pc_not_found"); }

    struct Seen {
        bool folder = false, there = false, right = false;
        fs::path game, archive;
        game_check::Result check;
        bool copy = false;
        uint64_t size = 0;  // if it is to be copied
    };

    static Seen see(const fs::path& path, const Stop& stop) {
        std::error_code e;
        Seen s;
        s.folder = fs::is_directory(path, e);
        s.there = s.folder || fs::exists(path, e);
        if (s.folder) s.game = find(path, false, stop);
        if (s.folder && s.game.empty()) s.archive = find(path, true, stop);
        s.right = !s.game.empty() && !stop() && of_game(s.game.string());
        if (s.right) s.check = game_check::check(s.game.string(), false, [&](uint64_t, uint64_t) { return !stop(); });
        s.copy = s.right && !stop() && places::to_copy(s.game);
        if (s.copy) s.size = folders::size_of(folders::Kind::Game, s.game);
        return s;
    }

    // true: the drive at path has answered
    template <class Answer> bool wait(const Answer& answer, const fs::path& path, Uint64 limit, Next& next) {
        browse::silent(path);  // asks the drive now, so that the page knows at once what to say
        const int end = stage_.wait([&] { return ready(answer); }, [&] { return text(browse::silent(path) ? "pick_late" : "check_running"); }, limit);
        next = end == Stage::kClosed ? Next::Closed : Next::Ask;
        return end == 0;
    }

    Next take(const std::string& path, Uint64 limit = 0, const char* missing = "pc_not_found") {
        problem_.clear();
        if (stage_.windowless() && browse::away(path, std::chrono::milliseconds(browse::kGiveUp))) return refuse(text(missing, {path}));
        const auto stop = std::make_shared<std::atomic<bool>>(false);
        const auto answer = on_thread([path, stop] { return see(path, [&] { return stop->load(); }); }).share();
        if (Next next; !wait(answer, path, limit, next)) {
            *stop = true;
            return limit && next == Next::Ask ? refuse(text(missing, {path})) : next;
        }
        const Seen& seen = answer.get();
        if (!seen.folder) return seen.there ? unpack(path) : refuse(text(missing, {path}));
        if (!seen.game.empty()) return use(seen, path);
        return seen.archive.empty() ? refuse(text("pc_folder_bad")) : unpack(seen.archive.string());
    }

    bool complete(const game_check::Result& r, Next& next) {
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

    Next use(const Seen& seen, const std::string& path) {
        if (!seen.right) return refuse(text("pc_wrong_game"));
        Next next;
        if (!complete(seen.check, next)) return next;
        if (seen.copy) return copy(seen, path);
        if (!forget_source() || !places::all().set(folders::Kind::Game, seen.game)) return refuse(text("pc_cannot_write", {data_.string()}));
        forget();
        game_ = seen.game.generic_string();
        return Next::Ready;
    }

    bool room(uint64_t need) {
        std::error_code e;
        const uint64_t left = fs::space(data_, e).available;
        if (e || left >= need) return true;
        problem_ = text("space_title") + ". " + text("space_text", {std::to_string(need / kMegabyte), std::to_string(left / kMegabyte), std::to_string((need - left) / kMegabyte + 1)});
        return false;
    }

    // before another game is set: a start with the old path would get that one
    bool forget_source() const {
        std::error_code e;
        fs::remove(data_ / places::kCopiedFrom, e);
        return !e;
    }

    // what is in made takes the place of the game that was there
    bool put_in_place(const fs::path& made) {
        std::error_code e;
        const fs::path game = data_ / "game", before = data_ / "game-before-extract";
        if (!forget_source()) return false;
        fs::remove_all(before, e);
        fs::rename(game, before, e);
        fs::rename(made, game, e);
        if (e) {
            fs::rename(before, game, e);
            return false;
        }
        fs::remove_all(before, e);
        places::all().set(folders::Kind::Game, game);
        forget();
        game_ = game.generic_string();
        return true;
    }

    Next copy(const Seen& seen, const std::string& path) {
        forget();
        if (!room(seen.size + kSetupSpace)) return Next::Ask;
        std::error_code e;
        const auto now = std::make_shared<Copying>();
        const fs::path made = fresh(data_ / "game-looking");
        fs::create_directories(made.parent_path(), e);
        now->job = {folders::Kind::Game, seen.game, made, [now = now.get()](uint64_t at, uint64_t total) {
            now->done = (float)((double)at / (double)std::max<uint64_t>(1, total));
            return !now->stop;
        }};
        auto running = on_thread([now] {
            const folders::Result r = folders::copy(now->job);
            now->gone = r != folders::Result::Done && !now->stop && !folders::holds(folders::Kind::Game, now->job.from);
            return std::optional(r);
        });
        ui::SetupPage page;
        page.status = text("folder_copying");
        const std::string info = text("pc_extract_info");  // the rest of it is about going on with an archive
        const Stage::Work end = stage_.work(page, {info.substr(0, info.find("\n\n")), text("folder_stop_title"), "", [&] { return now->done.load(); },
            [&] {
                while (!ready(running) && !now->stop) running.wait_for(kLook);
                running.wait_for(kStuck);
            }, [&] { now->stop = true; }});
        const auto result = ready(running) ? running.get().value_or(folders::Result::NotWritten) : folders::Result::Stopped;
        Next next = end == Stage::Work::Closed ? Next::Closed : Next::Ask;
        if (end == Stage::Work::Done) {
            if (result == folders::Result::Done && put_in_place(made)) {
                folders::write_whole(data_ / places::kCopiedFrom, fs::path(path).lexically_normal().generic_string() + "\n");
                next = Next::Ready;
            } else if (now->gone) problem_ = text("pc_not_found", {places::shown(seen.game)});
            else if (result == folders::Result::Different) problem_ = text("folder_different");
            else if (result == folders::Result::NotWritten) problem_ = text("folder_not_written");
            else problem_ = text("pc_cannot_write", {data_.string()});
        }
        fs::remove_all(made.parent_path(), e);
        return next;
    }

    std::string said(const std::string& error, const fs::path& archive) const {
        if ((error.starts_with("not a Cemu") || error.ends_with("can't be read")) && !is_wua(archive)) return text("pc_not_wua");
        if (error.find("holds no game") != std::string::npos || error.find("is empty") != std::string::npos) return text("pc_wrong_game");
        if (error.starts_with("cannot")) return text("pc_cannot_write", {data_.string()});
        return text("pc_wua_bad");
    }

    Next unpack(const std::string& path) {
        const auto in = std::make_shared<Opened>();
        Next next;
        std::error_code e;
        const auto open = [in, path] {
            in->fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
            return in->open = in->fd >= 0 && in->archive.open(in->fd, in->error);
        };
        if (!wait(on_thread(open), path, 0, next)) return next;
        if (!in->open) {
            LOG("[setup] %s", in->error.c_str());
            return refuse(said(in->error, path));
        }
        disc::Archive& archive = in->archive;
        const uint64_t have = size_of(work()), all = archive.space() + kSetupSpace, need = all - std::min(all, have);
        if (!room(need)) return Next::Ask;
        const fs::path looking = fresh(data_ / "game-looking");
        const std::string look = looking.generic_string();
        const auto look_in = [in, looking] {
            const Stop stop = [&] { return in->stop.load(); };
            std::error_code e;
            in->right = right_game(in->archive, looking, stop);
            if (!in->right) return false;
            fs::create_directories(looking, e);
            in->pictures = in->archive.extract_some(looking.string(), [](const std::string& f) { return ui::setup_file(f) || setup_songs::first(f); }, stop);
            if (stop()) fs::remove_all(looking, e);
            return true;
        };
        if (!wait(on_thread(look_in), path, 0, next)) {
            in->stop = true;
            return next;
        }
        if (!in->right) return refuse(text("pc_wrong_game"));
        if (!archive.matches(checkpoint().string())) forget();
        fs::create_directories(work(), e);
        std::ofstream(pending()) << places::all().written(fs::absolute(path, e)) << "\n";

        const bool pictures = in->pictures;
        if (pictures) stage_.use_look(look);
        const auto forget_looks = [&] {
            stage_.drop_look();
            fs::remove_all(look, e);
        };

        std::atomic<float> done{0};
        std::string error;
        bool ok = false;
        ui::SetupPage page;
        page.status = text("extract_running");
        const Stage::Work result = stage_.work(page, {text("pc_extract_info"), text("extract_stop_title"), text("extract_stop_text"), [&] { return done.load(); },
            [&] {
                if (pictures) archive.extract_some(look, setup_songs::later, [&] { return in->stop.load(); });
                ok = archive.extract(work().string(), [&](uint64_t at, uint64_t total) {
                    done = (float)((double)at / (double)std::max<uint64_t>(1, total));
                    return !in->stop;
                }, error, checkpoint().string());
            }, [&] { in->stop = true; }});
        if (!ok) {
            LOG("[setup] %s", error.c_str());
            forget_looks();
            if (result == Stage::Work::Closed) return Next::Closed;
            forget();
            return result == Stage::Work::Cancelled ? Next::Ask : refuse(said(error, path));
        }
        if (!complete(game_check::check(work().string(), false), next)) {
            forget_looks();
            if (next == Next::Ask) forget();
            return next;
        }
        if (!put_in_place(work())) {
            forget_looks();
            return refuse(text("pc_cannot_write", {data_.string()}));
        }
        if (pictures) stage_.keep_look(game_);
        fs::remove_all(look, e);
        return Next::Ready;
    }

    Stage& stage_;
    fs::path data_;
    Finder finder_;
    std::optional<browse::Walk> archive_, folder_;  // stay where the player was
    std::string problem_, game_, present_;
    std::string again_;  // what is remembered, if it was not there
};

}  // namespace

bool setup(Stage& stage, const std::string& data, const std::string& first, const std::string& problem, std::string& game) {
    return Setup(stage, data).run(first, problem, game);
}

}  // namespace desktop
