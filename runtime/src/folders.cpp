#include "folders.h"

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <ctime>
#include <fstream>

#define XXH_STATIC_LINKING_ONLY
#include "common/xxhash.h"
#include "runtime.h"

#ifdef _WIN32
#include "windows/posix.h"
#endif

namespace fs = std::filesystem;

namespace folders {
namespace {

constexpr const char *kNames[kKinds] = {"game", "save", "states",
#ifdef __ANDROID__
                                                        "settings.properties"};
#else
                                                        "settings"};
#endif
constexpr const char *kCopying = "-copying", *kRemoving = "-removing";
constexpr const char *kJob = "job", *kPart = "part", *kOld = "old", *kLeft = "left", *kMade = "made";
constexpr size_t kBuffer = 1 << 20;

std::vector<const char*> parts(Kind kind) {
    if (kind == Kind::Game) return {"code", "content", "meta"};
    return {"user", "common", "mlc"};
}

bool away(const fs::path& path) { return g_away && g_away(path); }

bool is_old(const std::string& key) { return key == kOld || key == kLeft; }

size_t path_of(const std::string& key, const std::string& value) {
    size_t at = 0;
    for (int bars = key == kJob ? 2 : key == kPart || is_old(key) ? 1 : 0; bars > 0 && at != value.npos; bars--)
        if ((at = value.find('|', at)) != value.npos) at++;
    return std::min(at, value.size());
}

bool is_tree(Kind kind) { return kind == Kind::Game || kind == Kind::Save; }

fs::path plus(fs::path path, const std::string& ending) {
    path += ending;
    return path;
}

bool below(const fs::path& top, const fs::path& prefix, std::vector<fs::path>& out) {
    std::error_code e;
    if (!fs::is_directory(top, e)) return !fs::exists(top, e) && !e;
    fs::recursive_directory_iterator it(top, fs::directory_options::follow_directory_symlink, e), end;
    for (; !e && it != end; it.increment(e)) {
        std::error_code f;
        if (it->is_directory(f)) continue;
        if (f) return false;
        out.push_back(prefix / it->path().lexically_relative(top));
    }
    return !e;
}

bool list(Kind kind, const fs::path& at, std::vector<fs::path>& out) {
    if (away(at)) return false;
    std::error_code e;
    bool ok = true;
    if (kind == Kind::Settings) {
        if (fs::is_regular_file(at, e)) out.push_back({});
    } else if (is_tree(kind)) {
        for (const char* part : parts(kind)) ok = below(at / part, part, out) && ok;
    } else {
        fs::directory_iterator it(at, e), end;
        ok = !e || !fs::exists(at, e);
        for (; !e && it != end; it.increment(e))
            if (belongs(kind, it->path().filename())) out.push_back(it->path().filename());
        ok = ok && !e;
    }
    std::sort(out.begin(), out.end());
    return ok;
}

fs::path in(const fs::path& at, const fs::path& file) { return file.empty() ? at : at / file; }

class File {
public:
    File(const fs::path& path, int flags) : fd_(::open(path.string().c_str(), flags | O_CLOEXEC, 0666)) {}
    ~File() { close(); }
    File(const File&) = delete;
    File& operator=(const File&) = delete;
    explicit operator bool() const { return fd_ >= 0; }
    int fd() const { return fd_; }
    bool close() {
        const int fd = fd_;
        fd_ = -1;
        return fd < 0 || ::close(fd) == 0;
    }
    ssize_t read(char* to, size_t n) const {
        size_t got = 0;
        while (got < n) {
            const auto r = ::read(fd_, to + got, (unsigned)(n - got));
            if (r < 0 && errno == EINTR) continue;
            if (r < 0) return -1;
            if (!r) break;
            got += (size_t)r;
        }
        return (ssize_t)got;
    }
    bool write(const char* from, size_t n) const {
        while (n) {
            const auto r = ::write(fd_, from, (unsigned)n);
            if (r < 0 && errno == EINTR) continue;
            if (r <= 0) return false;
            from += r;
            n -= (size_t)r;
        }
        return true;
    }

private:
    int fd_;
};

struct Counter {
    const Copy& job;
    uint64_t done = 0, total = 0;
    bool add(uint64_t n) {
        done += n;
        return !job.progress || job.progress(done, total);
    }
};

// of a file before it is copied; sum is added then
struct Source {
    uint64_t size = 0, sum = 0;
    fs::file_time_type time;
};

bool look(const fs::path& file, Source& out) {
    std::error_code e, f;
    out.size = fs::file_size(file, e);
    out.time = fs::last_write_time(file, f);
    return !e && !f;
}

Result copy_file(const fs::path& from, const fs::path& to, Source& source, std::vector<char>& part, Counter& count) {
    const File a(from, O_RDONLY);
    File b(to, O_WRONLY | O_CREAT | O_TRUNC);
    if (!a || !b) return errno == ENOSPC ? Result::NoSpace : Result::NotWritten;
#ifdef __APPLE__
    fcntl(b.fd(), F_NOCACHE, 1);  // so that the check reads from the disk
#endif
    XXH64_state_t sum;
    XXH64_reset(&sum, 0);
    for (;;) {
        const ssize_t n = a.read(part.data(), part.size());
        if (n < 0) return Result::NotWritten;
        if (!n) break;
        XXH64_update(&sum, part.data(), (size_t)n);
        if (!b.write(part.data(), (size_t)n)) return errno == ENOSPC ? Result::NoSpace : Result::NotWritten;
        if (!count.add((uint64_t)n)) return Result::Stopped;
    }
    if (fsync(b.fd()) != 0) return errno == ENOSPC ? Result::NoSpace : Result::NotWritten;
#ifdef __linux__
    posix_fadvise(b.fd(), 0, 0, POSIX_FADV_DONTNEED);
#endif
    if (!b.close()) return errno == ENOSPC ? Result::NoSpace : Result::NotWritten;
    source.sum = XXH64_digest(&sum);
    std::error_code e;
    fs::last_write_time(to, source.time, e);
    return Result::Done;
}

Result check(const fs::path& file, const Source& source, std::vector<char>& part, Counter& count) {
    const File a(file, O_RDONLY);
    if (!a) return Result::Different;
    XXH64_state_t sum;
    XXH64_reset(&sum, 0);
    uint64_t size = 0;
    for (;;) {
        const ssize_t n = a.read(part.data(), part.size());
        if (n < 0) return Result::Different;
        if (!n) return size == source.size && XXH64_digest(&sum) == source.sum ? Result::Done : Result::Different;
        XXH64_update(&sum, part.data(), (size_t)n);
        size += (uint64_t)n;
        if (!count.add((uint64_t)n)) return Result::Stopped;
    }
}

std::string stamp() {
    const time_t now = time(nullptr);
    struct tm t;
    char out[32];
    localtime_r(&now, &t);
    strftime(out, sizeof out, "%Y%m%d-%H%M%S", &t);
    return out;
}

bool set_aside(Kind kind, const fs::path& at, fs::path& kept) {
    std::error_code e;
    if (!fs::exists(at, e)) return !e;
    if (fs::is_directory(at, e) && fs::is_empty(at, e) && !e) return fs::remove(at, e);
    if (kind == Kind::Game) return false;
    kept = aside(kind, at.parent_path());
    fs::rename(at, kept, e);
    return !e;
}

Result fill(Copy& job, const fs::path& made) {
    std::vector<fs::path> files;
    if (!list(job.kind, job.from, files)) return Result::NotWritten;
    std::error_code e;
    Counter count{job};
    std::vector<Source> sources(files.size());
    for (size_t i = 0; i < files.size(); i++) {
        if (!look(in(job.from, files[i]), sources[i])) return Result::NotWritten;
        count.total += sources[i].size;
    }
    const fs::path base = job.to.parent_path();
    job.need = count.total + kSpare;
    const auto space = fs::space(base, e);
    if (e) return Result::NotWritten;
    job.free = space.available;
    if (job.free < job.need) return Result::NoSpace;
    count.total *= 2;
    if (job.kind != Kind::Settings && !fs::create_directory(made, e)) return Result::NotWritten;
    std::vector<char> part(kBuffer);
    for (size_t i = 0; i < files.size(); i++) {
        const fs::path to = in(made, files[i]);
        fs::create_directories(to.parent_path(), e);
        if (const Result r = copy_file(in(job.from, files[i]), to, sources[i], part, count); r != Result::Done) return r;
    }
    if (job.kind != Kind::Settings) {
        for (fs::recursive_directory_iterator it(made, e), end; !e && it != end; it.increment(e))
            if (it->is_directory(e)) sync(it->path());
        sync(made);
    }
    std::vector<fs::path> now, copied;
    if (!list(job.kind, job.from, now) || !list(job.kind, made, copied) || now != files || copied != files) return Result::Different;
    for (size_t i = 0; i < files.size(); i++)
        if (const Result r = check(in(made, files[i]), sources[i], part, count); r != Result::Done) return r;
    for (size_t i = 0; i < files.size(); i++)  // last: one that was changed meanwhile is not what was copied
        if (Source now; !look(in(job.from, files[i]), now) || now.size != sources[i].size || now.time != sources[i].time) return Result::Different;
    return Result::Done;
}

void clear(Kind kind, const fs::path& at) {
    std::error_code e;
    if (is_tree(kind)) {
        for (const char* part : parts(kind)) fs::remove_all(at / part, e);
    } else {
        std::vector<fs::path> files;
        list(kind, at, files);
        for (const fs::path& f : files) fs::remove(at / f, e);
    }
#ifdef __ANDROID__
    fs::remove(at / ".nomedia", e);
#endif
    fs::remove(at, e);
}

}  // namespace

bool (*g_away)(const fs::path& path) = nullptr;

const char* name(Kind kind) { return kNames[(int)kind]; }

bool belongs(Kind kind, const fs::path& file) {
    const std::string n = file.generic_string();
    if (kind != Kind::States) {
        const std::string top = file.begin() == file.end() ? "" : file.begin()->string();
        const auto all = parts(kind);
        return is_tree(kind) ? std::any_of(all.begin(), all.end(), [&](const char* p) { return top == p; }) : n == name(kind);
    }
    const size_t dot = n.rfind('.');
    if (dot == n.npos || (n.substr(dot) != ".bin" && n.substr(dot) != ".png")) return false;
    const std::string s = n.substr(0, dot);
    return s == "last" || s == "quick" || s == "before" || ((s.starts_with("slot") || s.starts_with("auto")) && s.size() == 5 && s[4] >= '1' && s[4] <= '9');
}

bool holds(Kind kind, const fs::path& at) {
    if (away(at)) return false;
    std::error_code e;
    if (kind == Kind::Game) return fs::is_directory(at / "code", e) && fs::is_directory(at / "content", e) && fs::is_directory(at / "meta", e);
    if (kind == Kind::Save) return fs::is_directory(at / "user", e) && !fs::is_empty(at / "user", e) && !e;
    std::vector<fs::path> files;
    list(kind, at, files);
    return !files.empty();
}

// some drives (RAM disks of Windows) do not tell the real path
static fs::path real(const fs::path& path) {
    std::error_code e;
    const fs::path at = fs::weakly_canonical(path, e);
    return e || at.empty() ? path.lexically_normal() : at;
}

bool same(const fs::path& a, const fs::path& b) {
    if (away(a) || away(b)) return a.lexically_normal() == b.lexically_normal();
    std::error_code e;
    if (fs::equivalent(a, b, e) && !e) return true;
    return real(a) == real(b);
}

bool inside(const fs::path& path, const fs::path& folder) {
    fs::path at = away(path) ? path.lexically_normal() : real(path);
    for (;;) {
        if (same(at, folder)) return true;
        const fs::path up = at.parent_path();
        if (up == at || up.empty()) return false;
        at = up;
    }
}

fs::path base_of(Kind kind, const fs::path& chosen) {
    fs::path at = chosen.lexically_normal();
    if (!at.has_filename() && at.has_parent_path() && at.parent_path() != at) at = at.parent_path();
    return kind != Kind::Settings && at.filename() == name(kind) && holds(kind, at) ? at.parent_path() : at;
}

bool files(Kind kind, const fs::path& at, std::vector<fs::path>& out) { return list(kind, at, out); }

uint64_t size_of(Kind kind, const fs::path& at) {
    std::vector<fs::path> files;
    list(kind, at, files);
    uint64_t all = 0;
    for (const fs::path& f : files) {
        std::error_code e;
        const uint64_t size = fs::file_size(in(at, f), e);
        if (!e) all += size;
    }
    return all;
}

bool writable(const fs::path& folder) {
    if (away(folder)) return false;
    std::error_code e;
    const fs::path probe = folder / ".paintsplash-test";
    bool ok;
    {
        const File f(probe, O_WRONLY | O_CREAT | O_TRUNC);
        ok = f && f.write("x", 1);
    }
    fs::remove(probe, e);
    return ok;
}

int64_t changed(Kind kind, const fs::path& at) {
    std::vector<fs::path> files;
    list(kind, at, files);
    int64_t newest = 0, saved = 0;
    for (const fs::path& f : files) {
        struct stat st{};
        if (kind == Kind::Save && *f.begin() != "user") continue;
        if (stat(in(at, f).string().c_str(), &st)) continue;
        newest = std::max<int64_t>(newest, st.st_mtime);
        // the game writes its other files (pr.bin, cf.bin) without a saving of the player too
        if (kind == Kind::Save && f.filename().string().starts_with("data")) saved = std::max<int64_t>(saved, st.st_mtime);
    }
    return saved ? saved : newest;
}

bool make(Kind kind, const fs::path& at) {
    std::error_code e;
    if (kind == Kind::Game) return true;
    if (kind == Kind::Settings) return fs::is_regular_file(at, e) || write_whole(at, "");
    fs::create_directory(at, e);
    return fs::is_directory(at, e);
}

fs::path unfinished(const fs::path& to) { return plus(to, kCopying); }

void forget_unfinished(const fs::path& to) {
    std::error_code e;
    fs::remove_all(unfinished(to), e);
}

fs::path free_name(const fs::path& at) {
    std::error_code e;
    fs::path to = at;
    for (int i = 2; fs::exists(to, e); i++) to = plus(at, "-" + std::to_string(i));
    return to;
}

fs::path aside(Kind kind, const fs::path& folder) {
    return free_name(folder / (std::string(name(kind)) + (kind == Kind::Save ? "-before-import-" : "-before-") + stamp()));
}

Result copy(Copy& job) {
    const fs::path made = unfinished(job.to);
    forget_unfinished(job.to);
    Result r = fill(job, made);
    std::error_code e;
    if (r == Result::Done) {
        fs::path kept;
        if (!set_aside(job.kind, job.to, kept)) r = Result::NotWritten;
        else {
            fs::rename(made, job.to, e);
            if (e) {
                r = Result::NotWritten;
                if (!kept.empty()) fs::rename(kept, job.to, e);
            } else if (!kept.empty()) job.kept = kept.string();
        }
        sync(job.to.parent_path());
    }
    if (r != Result::Done) forget_unfinished(job.to);
    LOG("[folders] %s to %s: %s", name(job.kind), job.to.string().c_str(),
        r == Result::Done ? "copied and checked" : r == Result::Stopped ? "stopped" : r == Result::NoSpace ? "no space" : r == Result::Different ? "the copy is not the same" : "not written");
    return r;
}

bool remove(Kind kind, const fs::path& at) {
    if (away(at)) return false;
    std::error_code e;
    if (!fs::exists(at, e)) return !e;
    if (kind == Kind::Settings) return fs::remove(at, e);
    finish_removing(kind, at);
    const fs::path away = plus(at, kRemoving);
    if (fs::exists(away, e)) return false;
    fs::rename(at, away, e);
    if (e) return false;
    finish_removing(kind, at);
    return !holds(kind, at) && !holds(kind, away);
}

void finish_removing(Kind kind, const fs::path& at) {
    std::error_code e;
    const fs::path away = plus(at, kRemoving);
    if (!fs::exists(away, e)) return;
    clear(kind, away);
    if (fs::exists(away, e) && !fs::exists(at, e)) fs::rename(away, at, e);
}

bool write_whole(const fs::path& file, const std::string& text) {
    const fs::path part = plus(file, ".new");
    std::error_code e;
    {
        File out(part, O_WRONLY | O_CREAT | O_TRUNC);
        if (!out || !out.write(text.data(), text.size()) || fsync(out.fd()) != 0 || !out.close()) {
            out.close();
            fs::remove(part, e);
            return false;
        }
    }
    fs::rename(part, file, e);
    sync(file.parent_path());
    return !e;
}

void sync(const fs::path& path) {
    const File f(path, O_RDONLY);
    if (f) fsync(f.fd());
}

void Places::read(const fs::path& file, const fs::path& standard, std::vector<fs::path> closed, bool relative) {
    relative_ = relative;
    file_ = file;
    standard_ = standard;
    closed_ = std::move(closed);
    lines_.clear();
    std::ifstream in(file);
    for (std::string line; std::getline(in, line);)
        if (const size_t at = line.find('='); at != line.npos) {
            const std::string key = line.substr(0, at), value = line.substr(at + 1);
            const size_t path = path_of(key, value);
            lines_.emplace_back(key, path == value.size() ? value : value.substr(0, path) + found(value.substr(path)).generic_string());
        }
}

void Places::mend() {
    const std::string left = find(kPart);
    const size_t bar = left.find('|');
    const std::string kind = left.substr(0, bar), made = bar == left.npos ? "" : left.substr(bar + 1);
    if (!left.empty() && !away(made)) {
        std::error_code e;
        Lines now = lines_;
        std::erase_if(now, [](const auto& l) { return l.first == kPart; });
        if (fs::exists(unfinished(made), e)) forget_unfinished(made);
        else if (kind == name(Kind::Game) && fs::exists(made, e)) note_copy(now, kind, made);
        if (!fs::exists(unfinished(made), e) && fs::exists(fs::path(made).parent_path(), e)) store(std::move(now));
    }
    for (const Kind kind : {Kind::Game, Kind::Save, Kind::States}) {
        std::error_code e;
        if (!custom(kind) || away(at(kind)) || (kind == Kind::Game && !ours(at(kind))) || !fs::exists(plus(at(kind), kRemoving), e)) continue;
        finish_removing(kind, at(kind));
        if (kind != Kind::Game) make(kind, at(kind));
    }
}

std::vector<fs::path> Places::needed() const {
    std::vector<fs::path> out;
    for (const auto& [key, value] : lines_)
        if (!is_old(key) && key != kMade && key != kPart) out.push_back(value.substr(path_of(key, value)));
    return out;
}

void Places::note_copy(Lines& lines, const std::string& kind, const std::string& at, bool newer) const {
    std::erase_if(lines, [&](const auto& l) { return (is_old(l.first) && l.second == kind + "|" + at) || (l.first == kMade && l.second == at); });
    lines.emplace_back(newer ? kLeft : kOld, kind + "|" + at);
    if (kind == name(Kind::Game)) lines.emplace_back(kMade, at);
}

std::string Places::find(const std::string& key) const {
    for (const auto& [name, value] : lines_)
        if (name == key) return value;
    return "";
}

std::string Places::written(const fs::path& path) const {
    const fs::path root = standard_.parent_path();
    if (!relative_ || !inside(path, root)) return path.generic_string();
    std::error_code e, f;
    const fs::path to = fs::weakly_canonical(path, e), from = fs::weakly_canonical(root, f);
    return (e || f ? path.lexically_normal().lexically_relative(root.lexically_normal()) : to.lexically_relative(from)).generic_string();
}

fs::path Places::found(const std::string& written) const {
    const fs::path path = written;
    return path.is_relative() ? (standard_.parent_path() / path).lexically_normal() : path;
}

bool Places::store(Lines lines) {
    std::string text;
    for (const auto& [name, value] : lines) {
        const size_t path = path_of(name, value);
        text += name + "=" + value.substr(0, path) + (path == value.size() ? "" : written(value.substr(path))) + "\n";
    }
    if (!write_whole(file_, text)) {
        LOG("[folders] not written: %s", file_.string().c_str());
        return false;
    }
    lines_ = std::move(lines);
    return true;
}

fs::path Places::at(Kind kind) const {
    const std::string own = find(name(kind));
    return own.empty() ? standard(kind) : fs::path(own);
}

bool Places::custom(Kind kind) const { return !find(name(kind)).empty(); }

bool Places::missing(Kind kind) const {
    std::error_code e;
    if (!custom(kind)) return lost(kind);
    const fs::path here = at(kind);
    if (away(here)) return true;
    if (kind == Kind::Game) return !holds(kind, here);
    if (kind == Kind::Settings) return !fs::is_regular_file(here, e) || !writable(here.parent_path());
    return !fs::is_directory(here, e) || !writable(here);
}

// not is_symlink: that does not know a junction of Windows
bool Places::lost(Kind kind) const {
    std::error_code e;
    const fs::path usual = standard(kind);
    return kind == Kind::Save && !away(usual) && fs::exists(fs::symlink_status(usual, e)) && !fs::is_directory(usual, e);
}

bool Places::ours(const fs::path& game) const {
    if (same(game, standard(Kind::Game))) return true;
    return std::any_of(lines_.begin(), lines_.end(), [&](const auto& l) { return l.first == kMade && same(l.second, game); });
}

std::vector<Old> Places::old() const {
    std::vector<Old> out;
    for (const auto& [name, value] : lines_)
        for (int k = 0; is_old(name) && k < kKinds; k++) {
            const std::string kind = std::string(kNames[k]) + "|";
            if (!value.starts_with(kind)) continue;
            const fs::path here = value.substr(kind.size());
            if (holds((Kind)k, here) && !same(here, at((Kind)k))) out.push_back({(Kind)k, here, name == kLeft});
        }
    return out;
}

Fit Places::fit(Kind kind, const fs::path& to) const {
    if (same(to, at(kind))) return Fit::Same;
    for (const fs::path& c : closed_)
        if (inside(to, c)) return Fit::Inside;
    for (const Kind k : {Kind::Game, Kind::Save, Kind::States})
        if (inside(to, at(k)) || (k != kind && inside(to, standard(k)))) return Fit::Inside;
    for (int k = 0; k < kKinds && kind != Kind::Settings; k++)
        if (inside(at((Kind)k), to)) return Fit::Inside;
    return writable(to.parent_path()) ? Fit::Good : Fit::NotWritable;
}

void Places::place(Lines& lines, Kind kind, const fs::path& at) const {
    std::erase_if(lines, [&](const auto& l) { return l.first == name(kind) || (is_old(l.first) && l.second == std::string(name(kind)) + "|" + at.generic_string()); });
    if (!same(at, standard(kind))) lines.emplace_back(name(kind), at.generic_string());
}

bool Places::set(Kind kind, const fs::path& at) {
    Lines now = lines_;
    if (const fs::path before = this->at(kind); (kind != Kind::Game || ours(before)) && !same(before, at)) note_copy(now, name(kind), before.generic_string(), kind != Kind::Game && newer(changed(kind, before), changed(kind, at)));
    place(now, kind, at);
    return store(std::move(now));
}

bool Places::drop_old(const Old& old) {
    const bool ok = remove(old.kind, old.at);
    Lines now = lines_;
    if (ok) std::erase_if(now, [&](const auto& l) { return is_old(l.first) && l.second == std::string(name(old.kind)) + "|" + old.at.generic_string(); });
    return store(std::move(now)) && ok;
}

bool Places::empty(Kind kind) {
    const fs::path here = at(kind);
    std::error_code e;
    if (!custom(kind)) return folders::remove(kind, here);
    if (away(here)) return false;
    return !fs::exists(here, e) || (folders::remove(kind, here) && make(kind, here));
}

bool Places::remove_game() {
    bool ok = empty(Kind::States);
    if (const fs::path game = at(Kind::Game); custom(Kind::Game) && ours(game)) ok &= folders::remove(Kind::Game, game);
    ok &= set(Kind::Game, standard(Kind::Game));
    for (const Old& old : this->old())
        if (old.kind == Kind::Game || (old.kind == Kind::States && !old.newer)) ok &= drop_old(old);
    return ok;
}

bool Places::want(const Job& job) {
    const std::string to = job.to.generic_string();
    if (to.find('\n') != to.npos) return false;
    Lines now = lines_;
    std::erase_if(now, [](const auto& l) { return l.first == kJob; });
    now.emplace_back(kJob, std::string(name(job.kind)) + (job.copy ? "|copy|" : "|use|") + to);
    return store(std::move(now));
}

bool Places::take(Job& job) {
    const std::string s = find(kJob);
    if (s.empty()) return false;
    Lines now = lines_;
    std::erase_if(now, [](const auto& l) { return l.first == kJob; });
    if (!store(std::move(now))) return false;
    const size_t a = s.find('|'), b = s.find('|', a + 1);
    if (b == s.npos) return false;
    for (int k = 0; k < kKinds; k++)
        if (s.substr(0, a) == kNames[k]) {
            job = {(Kind)k, s.substr(a + 1, b - a - 1) == "copy", s.substr(b + 1)};
            return true;
        }
    return false;
}

Result Places::run(const Job& job, Copy& copy) {
    if (!job.copy) return make(job.kind, job.to) && set(job.kind, job.to) ? Result::Done : Result::NotWritten;
    std::error_code e;
    if (job.kind == Kind::Game && fs::is_directory(fs::symlink_status(job.to, e))) fs::remove(job.to, e);
    if (job.kind == Kind::Game && fs::exists(job.to, e)) return Result::NotWritten;
    const fs::path from = at(job.kind);
    const std::string kind = name(job.kind), to = job.to.generic_string();
    Lines now = lines_, during = lines_;
    during.emplace_back(kPart, kind + "|" + to);
    if (!store(during)) return Result::NotWritten;
    copy.kind = job.kind;
    copy.from = from;
    copy.to = job.to;
    const Result r = folders::copy(copy);
    if (r != Result::Done) {
        store(std::move(now));
        return r;
    }
    if (job.kind == Kind::Game && !same(job.to, standard(Kind::Game))) note_copy(now, kind, to);
    if ((job.kind != Kind::Game || ours(from)) && holds(job.kind, from)) note_copy(now, kind, from.generic_string());
    if (!copy.kept.empty() && job.kind != Kind::Save) note_copy(now, kind, copy.kept);
    place(now, job.kind, job.to);
    if (store(std::move(now))) return r;
    remove(job.kind, job.to);
    if (!copy.kept.empty() && !fs::exists(job.to, e)) fs::rename(copy.kept, job.to, e);
    return Result::NotWritten;
}

}  // namespace folders
