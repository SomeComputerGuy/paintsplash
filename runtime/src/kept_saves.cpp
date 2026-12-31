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

std::vector<fs::path> files_of(const fs::path& save) {
    std::vector<fs::path> out;
    std::error_code e;
    for (fs::recursive_directory_iterator it(save, e), end; !e && it != end; it.increment(e)) {
        const fs::path file = it->path().lexically_relative(save);
        std::error_code f;
        if (!it->is_directory(f) && folders::belongs(Kind::Save, file)) out.push_back(file);
    }
    std::sort(out.begin(), out.end());
    return out;
}

bool bytes_of(const fs::path& file, std::string& out) {
    std::ifstream in(file, std::ios::binary);
    out.assign(std::istreambuf_iterator<char>(in), {});
    return in.is_open() && !in.bad();
}

bool same(const fs::path& a, const fs::path& b, bool (*counts)(const fs::path&) = [](const fs::path&) { return true; }) {
    auto files = files_of(a), others = files_of(b);
    std::erase_if(files, std::not_fn(counts));
    std::erase_if(others, std::not_fn(counts));
    if (files != others) return false;
    std::string x, y;
    return std::all_of(files.begin(), files.end(), [&](const fs::path& f) { return bytes_of(a / f, x) && bytes_of(b / f, y) && x == y; });
}

// pr.bin and cf.bin also change without a saving of the player
bool same_progress(const fs::path& a, const fs::path& b) {
    return same(a, b, [](const fs::path& f) { return f.filename().string().starts_with("data"); });
}

// later than every name there is, also when the clock was set back
std::string stamp(const std::vector<fs::path>& before) {
    time_t at = time(nullptr);
    struct tm t{};
    if (!before.empty() && sscanf(before[0].filename().string().c_str() + strlen(kKept), "%4d%2d%2d-%2d%2d%2d", &t.tm_year, &t.tm_mon, &t.tm_mday, &t.tm_hour, &t.tm_min, &t.tm_sec) == 6) {
        t.tm_year -= 1900;
        t.tm_mon--;
        t.tm_isdst = -1;
        at = std::max(at, mktime(&t) + 1);
    }
    char out[32];
    localtime_r(&at, &t);
    strftime(out, sizeof out, "%Y%m%d-%H%M%S", &t);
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

void finish_removing(const fs::path& home) {
    std::vector<fs::path> left;
    std::error_code e;
    for (fs::directory_iterator it(home, e), end; !e && it != end; it.increment(e)) {
        const std::string name = it->path().filename().string();
        if ((name.starts_with(kKept) || name.starts_with(kLatest)) && name.ends_with(kRemoving)) left.push_back(home / name.substr(0, name.size() - strlen(kRemoving)));
    }
    for (const fs::path& f : left) folders::finish_removing(Kind::Save, f);
}

void watch(const fs::path& save, const fs::path& home) {
    platform::set_thread_name("kept saves");
    platform::set_background_priority(platform::thread_id(), true);
    Shared& s = shared();
    const auto writes = [&] {
        std::lock_guard<std::mutex> lock(s.wake);
        return s.writes;
    };
    for (uint64_t done = 0;;) {
        {
            std::unique_lock<std::mutex> lock(s.wake);
            s.woken.wait(lock, [&] { return s.writes != done; });
            for (uint64_t seen = done; seen != s.writes;) {
                seen = s.writes;
                s.woken.wait_for(lock, kQuiet, [&] { return s.writes != seen; });
            }
            done = s.writes;
        }
        bool ok = false;
        for (int tries = 0; !ok && tries < kTries && writes() == done; tries++) {
            if (tries) std::this_thread::sleep_for(kQuiet);
            ok = settle(save, home, [&] { return writes() == done && !fs_save_busy(std::chrono::steady_clock::now()); });
        }
        if (!ok && writes() == done) LOG("[saves] the game save could not be copied");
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
    return out;
}

bool settle(const fs::path& save, const fs::path& home, const std::function<bool()>& unchanged) {
    const std::lock_guard<std::mutex> lock(shared().work);
    const fs::path latest = home / kLatest;
    folders::forget_unfinished(latest);
    finish_removing(home);
    const bool here = folders::holds(Kind::Save, save);
    if (folders::holds(Kind::Save, latest)) {
        if (here && same(latest, save)) return tidy(save, home), true;
        if (unchanged && !unchanged()) return false;
        if (here && same_progress(latest, save) ? !folders::remove(Kind::Save, latest) : !keep_latest(save, home)) return false;
    }
    if (!here) return true;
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
