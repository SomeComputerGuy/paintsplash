#include "kept_saves.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <functional>
#include <iterator>
#include <mutex>
#include <optional>
#include <string>
#include <system_error>
#include <thread>

#include "folders.h"
#include "platform.h"
#include "runtime.h"
#include "state_save_mark.h"

bool fs_save_busy(std::chrono::steady_clock::time_point now);

namespace kept_saves {
namespace {

namespace fs = std::filesystem;
using folders::Kind;

constexpr const char *kKept = "save-kept-", *kLatest = "save-latest", *kImported = "save-before-import", *kRemoving = "-removing", *kCopying = "-copying", *kKeys = "save-keys";
constexpr uint64_t kUnknown = ~0ull;
constexpr auto kQuiet = std::chrono::seconds(2);
constexpr auto kNoRoom = std::chrono::minutes(1);
constexpr int64_t kLongAgo = 7 * 24 * 3600;
constexpr int kTries = 10;

struct Shared {
    std::mutex work, wake;
    std::condition_variable woken;
    uint64_t writes = 1;
    fs::path save, home;             // from here on: under work
    bool first = true;               // the save has not been looked at yet since the start
    bool beside = false;             // there was a save when the state of another game was loaded
    std::atomic<uint64_t> other{0};  // that state's save, until the game saves or reads its save again: the one on the disk is not of the game that runs
};
Shared& shared() {
    static Shared& s = *new Shared;
    return s;
}

bool is_named(const fs::path& save, const char* start) {
    const std::string name = save.filename().string();
    return name.starts_with(start) && !name.ends_with(kRemoving) && !name.ends_with(kCopying) && folders::holds(Kind::Save, save);
}

std::vector<fs::path> named(const fs::path& home, const char* start) {
    std::vector<fs::path> out;
    std::error_code e;
    for (fs::directory_iterator it(home, e), end; !e && it != end; it.increment(e))
        if (is_named(it->path(), start)) out.push_back(it->path());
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

// When it was replaced, by its name
std::optional<std::chrono::sys_seconds> time_of(const fs::path& kept) {
    using namespace std::chrono;
    int y, mo, d, h, mi, s;
    if (sscanf(kept.filename().string().c_str() + strlen(kKept), "%4d%2d%2d-%2d%2d%2d", &y, &mo, &d, &h, &mi, &s) != 6) return {};
    return sys_days{year{y} / mo / d} + hours{h} + minutes{mi} + seconds{s};
}

// UTC, and later than every name there is: also when the clock was set back
std::string stamp(const std::vector<fs::path>& before) {
    using namespace std::chrono;
    auto at = floor<seconds>(system_clock::now());
    if (const auto last = before.empty() ? std::nullopt : time_of(before[0])) at = std::max(at, *last + seconds{1});
    const auto day = floor<days>(at);
    const year_month_day date{day};
    const hh_mm_ss time{at - day};
    char out[64];
    snprintf(out, sizeof out, "%04d%02u%02u-%02d%02d%02d", (int)date.year(), (unsigned)date.month(), (unsigned)date.day(), (int)time.hours().count(), (int)time.minutes().count(), (int)time.seconds().count());
    return out;
}

fs::path next_name(const fs::path& home, const std::vector<fs::path>& before) {
    return folders::free_name(home / (kKept + stamp(before)));
}

// Every save the present game has had, by its key (ss::save_key), the last one is the save as it is. A save state carries the
// key of the save it belongs to: not in here = of another game, or not known.
std::vector<uint64_t> keys(const fs::path& home) {
    std::string text;
    std::vector<uint64_t> out;
    if (!bytes_of(home / kKeys, text)) return out;
    for (const char* at = text.c_str(); *at;) {
        char* end = nullptr;
        const uint64_t key = strtoull(at, &end, 16);
        if (end == at) break;
        out.push_back(key);
        at = end;
    }
    return out;
}

bool set_keys(const fs::path& home, const std::vector<uint64_t>& list) {
    std::string text;
    char line[24];
    for (const uint64_t k : list) snprintf(line, sizeof line, "%016llx\n", (unsigned long long)k), text += line;
    return folders::write_whole(home / kKeys, text);
}

// 0: not known. A game that was never saved has no key of its own
uint64_t key_of(const fs::path& save) {
    std::error_code e;
    return fs::exists(save / "user" / "data00.bin", e) ? ss::save_key(save.string()) : 0;
}

void note(const fs::path& save, const fs::path& home, bool compared, bool replaced) {
    Shared& s = shared();
    const uint64_t key = key_of(save), other = s.other;
    auto list = keys(home);
    const auto before = list;
    if (other && (replaced || !s.beside)) {
        list.clear();
        if (other != kUnknown) list.push_back(other);
        s.other = 0;
    } else if ((other && !compared) || (s.first && (list.empty() || list.back() != key))) list.clear();
    if (key && (list.empty() || list.back() != key)) list.push_back(key);
    if (list != before) set_keys(home, list);
    s.first = false;
}

// More than an hour of play would be gone: an old state of the same game was loaded and the game saved there
bool much_lost(const About& a, const About& b) { return a.number != b.number || (b.minutes >= 0 && a.minutes > b.minutes + 60); }

// unseen: the save folder was changed while the program did not run (by hand, or the program was ended right after a saving),
// nothing says then whose save it is. Another game's: the play time has grown more than the clock allows (times 4: fast play)
bool worth_keeping(const fs::path& before, const fs::path& now, bool unseen) {
    const About a = about(before), b = about(now);
    if (much_lost(a, b)) return true;
    if (!unseen || a.minutes < 0 || b.minutes < 0) return false;
    const int64_t passed = std::max<int64_t>(0, folders::changed(Kind::Save, now) - folders::changed(Kind::Save, before)) / 60;
    return b.minutes > a.minutes + 60 + 4 * passed;
}

bool keep_latest(const fs::path& save, const fs::path& home, bool for_good) {
    const fs::path latest = home / kLatest;
    const auto kept = named(home, kKept);
    for (const fs::path& where : {home, save.parent_path()})
        for (const fs::path& f : named(where, kImported))
            if (same(f, latest) || (for_good && same_progress(f, latest))) return folders::remove(Kind::Save, latest);
    if (!kept.empty() && same(kept[0], latest)) return folders::remove(Kind::Save, latest);
    std::error_code e;
    const fs::path to = for_good ? folders::aside(Kind::Save, home) : next_name(home, kept);
    fs::rename(latest, to, e);
    if (e) return false;
    folders::sync(home);
    for (const fs::path& f : kept)
        if (same(f, to)) folders::remove(Kind::Save, f);
    LOG("[saves] the game save before this one is kept as %s", to.filename().string().c_str());
    return true;
}

// Too many: the oldest goes once the next one is a week old. Otherwise the one that leaves the smallest gap, measured against how
// far back it is. So some are minutes old, others hours, days or weeks.
void tidy(const fs::path& save, const fs::path& home) {
    std::vector<std::pair<int64_t, fs::path>> left;
    for (const fs::path& f : named(home, kKept))
        if (same(f, save)) folders::remove(Kind::Save, f);
        else if (time_of(f)) left.emplace_back(folders::changed(Kind::Save, f), f);
    if (left.size() <= kMost) return;
    std::ranges::stable_sort(left, std::greater{}, [](const auto& l) { return l.first; });
    const int64_t now = std::max(left[0].first, folders::changed(Kind::Save, save));
    while (left.size() > kMost) {
        const auto gap = [&](size_t i) { return (double)(left[i - 1].first - left[i + 1].first) / (double)(now - left[i + 1].first + 1); };
        size_t gone = left.size() - 1;
        if (now - left[gone - 1].first < kLongAgo) {
            gone = 1;
            for (size_t i = 2; i + 1 < left.size(); i++)
                if (gap(i) < gap(gone)) gone = i;
        }
        folders::remove(Kind::Save, left[gone].second);
        left.erase(left.begin() + (std::ptrdiff_t)gone);
    }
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

About about(const fs::path& save) {
    std::string text;
    if (!bytes_of(save / "user" / "data00.bin", text) || !text.starts_with("<Header\n")) return {};
    const auto value = [&](const char* key) {
        const size_t at = text.find(std::string("\n") + key + "=");
        return at == text.npos ? -1 : (int)strtol(text.c_str() + at + strlen(key) + 2, nullptr, 16);
    };
    About out;
    const int hours = value("playHour"), minutes = value("playMin"), number = value("gs_pile01_flg") << 8 | value("gs_tape01_flg");
    if (hours >= 0 && minutes >= 0) out.minutes = hours * 60 + minutes;
    if (number > 0) out.number = number - 1;
    return out;
}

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

bool is_earlier(const fs::path& folder) { return is_named(folder, kKept) || is_named(folder, kImported) || is_named(folder, kLatest); }

bool same(const fs::path& a, const fs::path& b) {
    return same_files(a, b, [](const fs::path& f) { return *f.begin() != "mlc"; });
}

bool room(const fs::path& save, const fs::path& home) {
    std::error_code e;
    const auto space = fs::space(home, e);
    return e || space.available >= folders::size_of(Kind::Save, save) + folders::kSpare;
}

namespace {
bool settle_now(const fs::path& save, const fs::path& home, const std::function<bool()>& unchanged) {
    Shared& s = shared();
    if (s.home != home || s.save != save) s.save = save, s.home = home, s.first = true, s.other = 0;
    const fs::path latest = home / kLatest;
    clear_up(home);
    const bool here = folders::holds(Kind::Save, save), compared = folders::holds(Kind::Save, latest);
    bool replaced = false;
    if (compared) {
        if (here && same(latest, save)) return tidy(save, home), note(save, home, true, false), true;
        if (unchanged && !unchanged()) return false;
        replaced = !here || !same_progress(latest, save);
        const auto unseen = [&] {
            const auto list = keys(home);
            return s.first && (list.empty() || list.back() != key_of(save));
        };
        if (replaced ? !keep_latest(save, home, !here || s.other || worth_keeping(latest, save, unseen())) : !folders::remove(Kind::Save, latest)) return false;
    }
    if (!here) {
        std::error_code e;
        fs::remove(home / kKeys, e);
        s.first = false;
        return true;
    }
    if (!room(save, home)) return false;
    folders::Copy job{Kind::Save, save, latest, nullptr, "", 0, 0};
    if (folders::copy(job) != folders::Result::Done) return false;
    if (unchanged && !unchanged()) {
        folders::remove(Kind::Save, latest);
        return false;
    }
    tidy(save, home);
    note(save, home, compared, replaced);
    return true;
}

bool put_away_now(const fs::path& save, const fs::path& home) {
    if (!folders::holds(Kind::Save, save)) return true;
    const auto there = [&] {
        const auto before = named(home, kImported);
        return std::any_of(before.begin(), before.end(), [&](const fs::path& f) { return same(f, save); });
    };
    if (there()) return true;
    folders::Copy job{Kind::Save, save, folders::aside(Kind::Save, home), nullptr, "", 0, 0};
    return folders::copy(job) == folders::Result::Done && there();
}
}  // namespace

bool settle(const fs::path& save, const fs::path& home, const std::function<bool()>& unchanged) {
    const std::lock_guard<std::mutex> lock(shared().work);
    return settle_now(save, home, unchanged);
}

bool put_away(const fs::path& save, const fs::path& home) {
    const std::lock_guard<std::mutex> lock(shared().work);
    return put_away_now(save, home);
}

bool make_way(uint64_t of, const fs::path& save, const fs::path& home) {
    Shared& s = shared();
    const std::lock_guard<std::mutex> lock(s.work);
    settle_now(save, home, nullptr);
    const bool here = folders::holds(Kind::Save, save);
    const auto list = keys(home);
    const uint64_t now = here ? key_of(save) : 0;
    const bool ours = of && of != kUnknown && (of == now || (now && !list.empty() && list.back() == now && std::find(list.begin(), list.end(), of) != list.end()));
    const auto kept = [&] {
        const auto before = named(home, kImported);
        return std::any_of(before.begin(), before.end(), [&](const fs::path& f) { return same_progress(f, save); });
    };
    if (!ours && here && !kept() && !put_away_now(save, home)) return false;
    s.other = ours ? 0 : of ? of : kUnknown;
    s.beside = here;
    if (!ours && here) LOG("[saves] a state of another game: the game save is kept");
    return true;
}

bool make_way(uint64_t of) {
    const fs::path save = config::save_dir;
    fs::path home;
    {
        const std::lock_guard<std::mutex> lock(shared().work);
        home = shared().home;
    }
    return home.empty() || make_way(of, save, home);
}

void reads_save() {
    Shared& s = shared();
    if (!s.other) return;
    const std::lock_guard<std::mutex> lock(s.work);
    // what the loaded game has just saved still counts as its own
    if (!settle_now(s.save, s.home, nullptr)) s.first = true;
    s.other = 0;
    LOG("[saves] the game goes on from its own save");
}

uint64_t playing(const fs::path& save) {
    const uint64_t other = shared().other;
    return other ? other : key_of(save);
}

bool start_anew(folders::Places& places, const fs::path& home) {
    const fs::path save = places.at(Kind::Save);
    if (!put_away(save, home)) return false;
    LOG("[saves] a new game: the save before it is kept");
    // an empty folder: without one Android takes an older save for the present one (Backup.recoverSave)
    return places.empty(Kind::Save) && folders::make(Kind::Save, save);
}

void start(const fs::path& home) {
    {
        Shared& s = shared();
        const std::lock_guard<std::mutex> lock(s.work);
        s.save = config::save_dir, s.home = home, s.first = true, s.other = 0;
    }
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
