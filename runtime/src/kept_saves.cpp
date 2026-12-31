#include "kept_saves.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <iterator>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>

#include "folders.h"
#include "platform.h"
#include "runtime.h"

bool fs_save_busy(std::chrono::steady_clock::time_point now);

namespace kept_saves {
namespace {

namespace fs = std::filesystem;
using folders::Kind;

constexpr const char *kKept = "save-kept-", *kLatest = "save-latest", *kImported = "save-before-import", *kRemoving = "-removing", *kCopying = "-copying";
constexpr auto kQuiet = std::chrono::seconds(2);
constexpr auto kNoRoom = std::chrono::minutes(1);
constexpr int kTries = 10;

struct Shared {
    std::mutex work, wake;
    std::condition_variable woken;
    uint64_t writes = 1;
};
Shared& shared() {
    static Shared& s = *new Shared;
    return s;
}

std::vector<fs::path> named(const fs::path& home, const char* start) {
    std::vector<fs::path> out;
    std::error_code e;
    for (fs::directory_iterator it(home, e), end; !e && it != end; it.increment(e)) {
        const std::string name = it->path().filename().string();
        if (name.starts_with(start) && !name.ends_with(kRemoving) && !name.ends_with(kCopying) && folders::holds(Kind::Save, it->path())) out.push_back(it->path());
    }
    std::sort(out.begin(), out.end(), [](const fs::path& a, const fs::path& b) { return a.filename() > b.filename(); });
    return out;
}

bool bytes_of(const fs::path& file, std::string& out) {
    std::ifstream in(file, std::ios::binary);
    out.assign(std::istreambuf_iterator<char>(in), {});
    return in.is_open() && !in.bad();
}

bool same_files(const fs::path& a, const fs::path& b, bool (*counts)(const fs::path&)) {
    std::vector<fs::path> files, others;
    if (!folders::files(Kind::Save, a, files) || !folders::files(Kind::Save, b, others)) return false;
    std::erase_if(files, std::not_fn(counts));
    std::erase_if(others, std::not_fn(counts));
    if (files != others) return false;
    std::string x, y;
    return std::all_of(files.begin(), files.end(), [&](const fs::path& f) { return bytes_of(a / f, x) && bytes_of(b / f, y) && x == y; });
}

// pr.bin and cf.bin also change without a saving of the player
bool same_progress(const fs::path& a, const fs::path& b) {
    return same_files(a, b, [](const fs::path& f) { return f.filename().string().starts_with("data"); });
}

// UTC, and later than every name there is: also when the clock was set back
std::string stamp(const std::vector<fs::path>& before) {
    using namespace std::chrono;
    auto at = floor<seconds>(system_clock::now());
    int y, mo, d, h, mi, s;
    if (!before.empty() && sscanf(before[0].filename().string().c_str() + strlen(kKept), "%4d%2d%2d-%2d%2d%2d", &y, &mo, &d, &h, &mi, &s) == 6)
        at = std::max(at, sys_days{year{y} / mo / d} + hours{h} + minutes{mi} + seconds{s + 1});
    const auto day = floor<days>(at);
    const year_month_day date{day};
    const hh_mm_ss time{at - day};
    char out[64];
    snprintf(out, sizeof out, "%04d%02u%02u-%02d%02d%02d", (int)date.year(), (unsigned)date.month(), (unsigned)date.day(), (int)time.hours().count(), (int)time.minutes().count(), (int)time.seconds().count());
    return out;
}

fs::path next_name(const fs::path& home, const std::vector<fs::path>& before) {
    std::error_code e;
    const std::string base = kKept + stamp(before);
    fs::path to = home / base;
    for (int i = 2; fs::exists(to, e); i++) to = home / (base + "-" + std::to_string(i));
    return to;
}

bool keep_latest(const fs::path& save, const fs::path& home) {
    const fs::path latest = home / kLatest;
    const auto kept = named(home, kKept);
    for (const fs::path& where : {home, save.parent_path()})
        for (const fs::path& f : named(where, kImported))
            if (same(f, latest)) return folders::remove(Kind::Save, latest);
    if (!kept.empty() && same(kept[0], latest)) return folders::remove(Kind::Save, latest);
    std::error_code e;
    const fs::path to = next_name(home, kept);
    fs::rename(latest, to, e);
    if (e) return false;
    folders::sync(home);
    for (const fs::path& f : kept)
        if (same(f, to)) folders::remove(Kind::Save, f);
    LOG("[saves] the game save before this one is kept as %s", to.filename().string().c_str());
    return true;
}

void tidy(const fs::path& save, const fs::path& home) {
    int n = 0;
    for (const fs::path& f : named(home, kKept))
        if (same(f, save) || ++n > kMost) folders::remove(Kind::Save, f);
}

std::vector<fs::path> cut_off(const fs::path& home, const char* ending) {
    std::vector<fs::path> out;
    std::error_code e;
    for (fs::directory_iterator it(home, e), end; !e && it != end; it.increment(e)) {
        const std::string name = it->path().filename().string();
        if ((name.starts_with(kKept) || name.starts_with(kLatest) || name.starts_with(kImported)) && name.ends_with(ending)) out.push_back(home / name.substr(0, name.size() - strlen(ending)));
    }
    return out;
}

void clear_up(const fs::path& home) {
    for (const fs::path& f : cut_off(home, kRemoving)) folders::finish_removing(Kind::Save, f);
    for (const fs::path& f : cut_off(home, kCopying)) folders::forget_unfinished(f);
}

void watch(const fs::path& save, const fs::path& home) {
    platform::set_thread_name("kept saves");
    platform::set_background_priority(platform::thread_id(), true);
    Shared& s = shared();
    const auto writes = [&] {
        std::lock_guard<std::mutex> lock(s.wake);
        return s.writes;
    };
    bool full = false;
    for (uint64_t done = 0;;) {
        {
            std::unique_lock<std::mutex> lock(s.wake);
            const auto written = [&] { return s.writes != done; };
            if (full) s.woken.wait_for(lock, kNoRoom, written);
            else s.woken.wait(lock, written);
            for (uint64_t seen = done; seen != s.writes;) {
                seen = s.writes;
                s.woken.wait_for(lock, kQuiet, [&] { return s.writes != seen; });
            }
            done = s.writes;
        }
        bool ok = false;
        const bool before = full;
        full = false;
        for (int tries = 0; !ok && !full && tries < kTries && writes() == done; tries++) {
            if (tries) std::this_thread::sleep_for(kQuiet);
            ok = settle(save, home, [&] { return writes() == done && !fs_save_busy(std::chrono::steady_clock::now()); });
            full = !ok && !room(save, home);
        }
        if (full != before) LOG("[saves] %s", full ? "too little free space to keep earlier saves" : "there is space again for earlier saves");
        if (!ok && !full && writes() == done) LOG("[saves] the game save could not be copied");
    }
}

}  // namespace

std::vector<Kept> list(const fs::path& home) {
    std::vector<Kept> out;
    for (const fs::path& f : named(home, kKept)) out.push_back({f, folders::changed(Kind::Save, f)});
    return out;
}

std::vector<fs::path> all(const fs::path& home) {
    std::vector<fs::path> out = named(home, kKept);
    out.push_back(home / kLatest);
    for (const fs::path& f : cut_off(home, kCopying)) out.push_back(folders::unfinished(f));
    return out;
}

bool same(const fs::path& a, const fs::path& b) {
    return same_files(a, b, [](const fs::path& f) { return *f.begin() != "mlc"; });
}

bool room(const fs::path& save, const fs::path& home) {
    std::error_code e;
    const auto space = fs::space(home, e);
    return e || space.available >= folders::size_of(Kind::Save, save) + folders::kSpare;
}

bool settle(const fs::path& save, const fs::path& home, const std::function<bool()>& unchanged) {
    const std::lock_guard<std::mutex> lock(shared().work);
    const fs::path latest = home / kLatest;
    clear_up(home);
    const bool here = folders::holds(Kind::Save, save);
    if (folders::holds(Kind::Save, latest)) {
        if (here && same(latest, save)) return tidy(save, home), true;
        if (unchanged && !unchanged()) return false;
        if (here && same_progress(latest, save) ? !folders::remove(Kind::Save, latest) : !keep_latest(save, home)) return false;
    }
    if (!here) return true;
    if (!room(save, home)) return false;
    folders::Copy job{Kind::Save, save, latest, nullptr, "", 0, 0};
    if (folders::copy(job) != folders::Result::Done) return false;
    if (unchanged && !unchanged()) {
        folders::remove(Kind::Save, latest);
        return false;
    }
    tidy(save, home);
    return true;
}

bool put_aside(const fs::path& save, const fs::path& home) {
    const std::lock_guard<std::mutex> lock(shared().work);
    if (!folders::holds(Kind::Save, save)) return true;
    const auto kept = named(home, kKept);
    if (!kept.empty() && same(kept[0], save)) return true;
    folders::Copy job{Kind::Save, save, next_name(home, kept), nullptr, "", 0, 0};
    return folders::copy(job) == folders::Result::Done;
}

bool start_anew(folders::Places& places, const fs::path& home) {
    const std::lock_guard<std::mutex> lock(shared().work);
    const fs::path save = places.at(Kind::Save);
    if (!folders::holds(Kind::Save, save)) return true;
    const auto there = [&] {
        const auto before = named(home, kImported);
        return std::any_of(before.begin(), before.end(), [&](const fs::path& f) { return same(f, save); });
    };
    if (!there()) {
        const time_t now = time(nullptr);
        struct tm t;
        char at[32];
        localtime_r(&now, &t);
        strftime(at, sizeof at, "-%Y%m%d-%H%M%S", &t);
        std::error_code e;
        const std::string base = std::string(kImported) + at;
        fs::path to = home / base;
        for (int i = 2; fs::exists(to, e); i++) to = home / (base + "-" + std::to_string(i));
        folders::Copy job{Kind::Save, save, to, nullptr, "", 0, 0};
        if (folders::copy(job) != folders::Result::Done || !there()) return false;
    }
    LOG("[saves] a new game: the save before it is kept");
    return places.empty(Kind::Save);
}

bool latest_is(const fs::path& home, const fs::path& save) {
    const auto kept = named(home, kKept);
    return !kept.empty() && same(kept[0], save);
}

void start(const fs::path& home) {
    try {
        std::thread(watch, fs::path(config::save_dir), home).detach();
    } catch (const std::system_error&) {
        LOG("[saves] no thread: earlier saves are not kept");
    }
}

void written() {
    Shared& s = shared();
    {
        std::lock_guard<std::mutex> lock(s.wake);
        s.writes++;
    }
    s.woken.notify_all();
}

}  // namespace kept_saves
