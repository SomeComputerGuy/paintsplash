#include "browse.h"

#include <SDL3/SDL.h>
#include <sys/stat.h>
#ifdef __linux__
#include <sys/sysmacros.h>
#elif defined(__APPLE__)
#include <sys/mount.h>
#elif defined(_WIN32)
#include <windows.h>
#undef near
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <deque>
#include <fstream>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <sstream>

#include "../folders.h"
#include "../on_thread.h"
#include "../ui/texts.h"
#include "places.h"
#include "steam_overlay.h"

namespace desktop::browse {
namespace {

namespace fs = std::filesystem;
using ui::text;

using Clock = std::chrono::steady_clock;
constexpr std::chrono::milliseconds kAtOnce{150};  // a folder read by then shows without a page in between
constexpr std::chrono::seconds kFresh{2};           // an answer older than this is asked for again

std::string name_of(const fs::path& path) {
    const auto name = path.filename().u8string();
    return {name.begin(), name.end()};
}

std::string small(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
    return s;
}

bool writes(const Question& q) { return q.want == Want::NewPlace || q.want == Want::Save; }

bool fits(const fs::path& file, const Question& q) {
    const std::string ending = small(name_of(file.extension()));
    return std::any_of(q.endings.begin(), q.endings.end(), [&](const std::string& e) { return ending == "." + e; });
}

// SDL puts a slash at the end
fs::path plain(const char* path) {
    const fs::path at = path;
    return at.has_filename() ? at : at.parent_path();
}

fs::path user_folder(SDL_Folder which, const char* usual) {
    const char* at = SDL_GetUserFolder(which);
    return at ? plain(at) : home() / usual;
}

// Mounts of the network, and those that are only made when touched: with their server away, whoever looks at one hangs for minutes
struct Remote {
    struct Mount {
        bool touched = false;  // made when touched
        bool network = false;  // false: may hang too, but its files can be on this computer
    };
    std::map<fs::path, Mount> mounts;

    static Remote read();
    static std::shared_ptr<const Remote> now();

    // \\SERVER\SHARE, which only Windows has. Not \\?\C:
    static bool names_server(const fs::path& path) {
        const std::string root = path.root_name().generic_string();
        return root.starts_with("//") && root.size() > 2 && root[2] != '?' && root[2] != '.';
    }

    // the path without links if it is on one of them, or else nothing; touches none of them
    fs::path find(const fs::path& path) const {
        if (names_server(path)) return path;
        if (mounts.empty()) return {};
        std::deque<fs::path> left(path.begin(), path.end());
        fs::path at;
        for (int links = 0; !left.empty() && links < 40;) {
            const fs::path part = left.front();
            left.pop_front();
            at = part == ".." ? at.parent_path() : part.empty() || part == "." ? at : at / part;
            if (mounts.contains(at)) {
                for (const fs::path& p : left) at /= p;
                return at;
            }
            std::error_code e;
            const fs::path to = fs::read_symlink(at, e);
            if (e) continue;
            links++;
            at = at.parent_path();
            left.insert(left.begin(), to.begin(), to.end());
        }
        return {};
    }

    // what answers or does not answer as one
    fs::path drive(const fs::path& path) const {
        const fs::path at = find(path);
        if (names_server(at)) return at.relative_path().empty() ? at : at.root_path() / *at.relative_path().begin() / "";
        fs::path out = at;
        while (!out.empty() && !mounts.contains(out)) out = out.parent_path();
        if (out.empty() || out == at || !mounts.at(out).touched) return out;
        return out / *at.lexically_relative(out).begin();
    }

    bool network(const fs::path& path) const {
        fs::path at = find(path);
        if (names_server(at)) return true;
        while (!at.empty() && !mounts.contains(at)) at = at.parent_path();
        return !at.empty() && mounts.at(at).network;
    }

private:
    // a later one lies on top
    void add(const fs::path& mount, bool remote, Mount how) {
        static const fs::path home = real(browse::home());
        const bool under_home = std::mismatch(mount.begin(), mount.end(), home.begin(), home.end()).first == mount.end();  // the app runs from there
        if (remote && !under_home) mounts[mount] = how;
        else mounts.erase(mount);
    }
};

#ifdef __linux__
Remote Remote::read() {
    Remote out;
    std::ifstream in("/proc/self/mountinfo");
    for (std::string line; std::getline(in, line);) {
        std::string skipped, written, type, source, at;
        std::istringstream(line) >> skipped >> skipped >> skipped >> skipped >> written;
        if (const size_t end = line.find(" - "); end != std::string::npos) std::istringstream(line.substr(end + 3)) >> type >> source;
        for (size_t i = 0; i < written.size(); i++) {
            const bool code = written[i] == '\\' && i + 3 < written.size();  // \040 is a space
            at += code ? (char)std::stoi(written.substr(i + 1, 3), nullptr, 8) : written[i];
            if (code) i += 3;
        }
        static const std::set<std::string> kNetwork = {"nfs", "nfs4", "cifs", "smb3", "smbfs", "ceph", "afs", "9p", "fuse.sshfs", "fuse.rclone", "fuse.gvfsd-fuse", "fuse.kio-fuse",
                                                       "fuse.davfs", "fuse.davfs2", "fuse.curlftpfs", "fuse.smbnetfs", "fuse.glusterfs", "fuse.ceph-fuse", "fuse.s3fs"};
        const bool network = kNetwork.contains(type) || (type == "fuse" && source.find("://") != source.npos);  // davfs2 gives its address only
        out.add(at, network || type == "autofs" || type == "fuse" || type.starts_with("fuse."), {type == "autofs", network});
    }
    return out;
}
#elif defined(__APPLE__)
Remote Remote::read() {
    Remote out;
    std::vector<struct statfs> all((size_t)std::max(0, getfsstat(nullptr, 0, MNT_NOWAIT)) + 8);
    all.resize((size_t)std::max(0, getfsstat(all.data(), (int)(all.size() * sizeof all[0]), MNT_NOWAIT)));
    for (const struct statfs& s : all) {
        const std::string type = s.f_fstypename, source = s.f_mntfromname;
        const bool made = type == "autofs", fuse = type.find("fuse") != type.npos;  // FUSE calls everything remote; HOST:FOLDER is
        out.add(s.f_mntonname, !(s.f_flags & MNT_LOCAL), {made, !made && (!fuse || source.find(':') != source.npos)});
    }
    return out;
}
#else
Remote Remote::read() {
    Remote out;
    const DWORD letters = GetLogicalDrives();
    for (int i = 0; i < 26; i++) {
        const std::string drive = std::string(1, (char)('A' + i)) + ":";
        if (!(letters >> i & 1) || GetDriveTypeA((drive + "\\").c_str()) != DRIVE_REMOTE) continue;
        for (const std::string& name : {drive, small(drive)})
            for (const char* end : {"", "\\"}) out.mounts[name + end] = {false, true};
    }
    return out;
}
#endif

std::shared_ptr<const Remote> Remote::now() {
    static std::mutex mutex;
    static std::shared_ptr<const Remote> last;
    static Clock::time_point at;
    std::lock_guard lock(mutex);
    if (!last || Clock::now() - at > std::chrono::milliseconds(kAgain)) {
        last = std::make_shared<const Remote>(read());
        at = Clock::now();
    }
    return last;
}

struct Asked {
    std::shared_future<Clock::time_point> answer;
    Clock::time_point at;
};

Asked ask(const fs::path& drive) {
    static std::mutex mutex;
    static std::map<fs::path, Asked> all;
    std::lock_guard lock(mutex);
    Asked& now = all[drive];
    if (!now.answer.valid() || (ready(now.answer) && Clock::now() - now.answer.get() > kFresh)) {
        const auto look = [drive] {
            std::error_code e;
            fs::space(drive, e);  // no memory of the system answers this one for the server
            return Clock::now();
        };
        now = {on_thread(look).share(), Clock::now()};
    }
    return now;
}

struct Listing {
    bool whole = false, late = false;
    Clock::time_point at = {};
    std::vector<fs::path> folders = {}, files = {}, remote = {};  // remote: not looked at, so either
};

void sort(std::vector<fs::path>& all) {
    std::sort(all.begin(), all.end(), [](const fs::path& a, const fs::path& b) { return small(name_of(a)) < small(name_of(b)); });
}

Listing list(const fs::path& folder, const Remote& remote) {
    Listing out;
    const fs::path in = remote.mounts.empty() ? folder : real(folder);
    std::error_code e;
    fs::directory_iterator it(folder, e), end;
    for (; !e && it != end; it.increment(e)) {
        std::error_code ignored;
        if (name_of(it->path()).starts_with('.')) continue;
        if (!remote.mounts.empty() && (remote.mounts.contains(in / it->path().filename()) || (it->is_symlink(ignored) && !remote.find(it->path()).empty()))) out.remote.push_back(it->path());
        else if (it->is_directory(ignored)) out.folders.push_back(it->path());
        else if (it->is_regular_file(ignored)) out.files.push_back(it->path());
    }
    for (auto* all : {&out.folders, &out.files, &out.remote}) sort(*all);
    out.whole = !e;
    out.at = Clock::now();
    return out;
}

std::map<fs::path, std::shared_future<Listing>> g_reading;

// A folder that has not answered is not asked twice, and what a network drive has answered stays until the player has left the folder
Listing read(const fs::path& folder, const std::shared_ptr<const Remote>& remote, bool local) {
    std::erase_if(g_reading, [&](const auto& r) {
        const bool open = std::mismatch(r.first.begin(), r.first.end(), folder.begin(), folder.end()).first == r.first.end();
        return ready(r.second) && (!open || (local && Clock::now() - r.second.get().at > kFresh));
    });
    std::shared_future<Listing>& now = g_reading[folder];
    if (!now.valid()) {
        now = on_thread([folder, remote, local] { return list(folder, local ? *remote : Remote()); }).share();
        now.wait_for(kAtOnce);
    }
    return ready(now) ? now.get() : Listing{.late = true};
}

#ifdef __linux__
bool is_disk(const fs::path& at, const fs::path& in) {
    struct stat a{}, b{};
    return stat(at.c_str(), &a) == 0 && stat(in.c_str(), &b) == 0 && a.st_dev != b.st_dev;
}

// Cards and drives are at /run/media/NAME, /run/media/USER/NAME, /media/USER/NAME or /mnt/NAME. Plain folders there are none
std::vector<fs::path> find_drives() {
    std::vector<fs::path> out;
    const std::shared_ptr<const Remote> now = Remote::now();
    const Remote& remote = *now;
    const auto add = [&](const fs::path& link) {
        fs::path at = remote.find(link);
        if (at.empty()) at = real(link);
        if (std::find(out.begin(), out.end(), at) == out.end()) out.push_back(at);
    };
    for (const fs::path base : {"/run/media", "/media", "/mnt"}) {
        if (!remote.find(base).empty()) {
            add(base);
            continue;
        }
        const Listing names = list(base, remote);
        for (const fs::path& name : names.folders) {
            if (is_disk(name, base)) {
                add(name);
                continue;
            }
            const Listing inside = list(name, remote);
            for (const fs::path& at : inside.folders)
                if (is_disk(at, name)) add(at);
            for (const fs::path& at : inside.remote) add(at);
        }
        for (const fs::path& at : names.remote) add(at);
    }
    return out;
}

// "NAME, 512 GB card"; Steam's own formatting gives no name, and then the folder has a long number
std::string name_of_drive(const fs::path& at) {
    std::string name = name_of(at);
    if (is_remote(at)) return name;
    if (name.starts_with("mmcblk") || (name.size() >= 9 && name.find_first_not_of("0123456789abcdefABCDEF-") == std::string::npos)) name.clear();
    std::error_code e;
    const auto space = fs::space(at, e);
    struct stat s{};
    constexpr unsigned kCard = 179;  // the kernel's number for everything in a card slot
    const bool card = stat(at.c_str(), &s) == 0 && major(s.st_dev) == kCard;
    return (name.empty() ? "" : name + ", ") + text(card ? "pick_card" : "pick_drive", {std::to_string(e ? 0 : std::llround((double)space.capacity / 1e9))});
}
#else
std::vector<fs::path> find_drives() { return {}; }
std::string name_of_drive(const fs::path& at) { return name_of(at); }
#endif

}  // namespace

bool only_ours() { return steam_overlay::game_mode(); }

fs::path home() {
    const char* at = SDL_GetUserFolder(SDL_FOLDER_HOME);
    return at ? plain(at) : fs::path("/");
}

fs::path downloads() { return user_folder(SDL_FOLDER_DOWNLOADS, "Downloads"); }
std::vector<fs::path> drives() { return find_drives(); }
bool is_remote(const fs::path& path) { return !Remote::now()->find(path).empty(); }
bool on_network(const fs::path& path) { return Remote::read().network(path); }

bool away(const fs::path& path, std::chrono::milliseconds patience) {
    const fs::path drive = Remote::now()->drive(path);
    if (drive.empty()) return false;
    const Asked asked = ask(drive);
    return asked.answer.wait_until(asked.at + patience) != std::future_status::ready;
}

bool silent(const fs::path& path) {
    const fs::path drive = Remote::now()->drive(path);
    if (drive.empty()) return false;
    const Asked asked = ask(drive);
    return !ready(asked.answer) && Clock::now() - asked.at > std::chrono::milliseconds(800);
}

bool answered(const fs::path& path) {
    const fs::path drive = Remote::now()->drive(path);
    return drive.empty() || ready(ask(drive).answer);
}

fs::path real(const fs::path& path) {
    std::error_code e;
    const fs::path at = fs::canonical(path, e);
    return e ? path : at;
}

fs::path chosen(const fs::path& path) { return is_remote(path) ? path : real(path); }

void search(const std::vector<std::pair<fs::path, int>>& from, const Visit& visit) {
    std::set<fs::path> seen;
    const std::shared_ptr<const Remote> remote = Remote::now();
    for (const auto& [top, deep] : from) {
        const bool by_hand = !remote->find(top).empty();
        std::deque<std::pair<fs::path, int>> next = {{real(top), deep}};
        for (; !next.empty(); next.pop_front()) {
            const auto [folder, left] = next.front();
            if (!seen.insert(folder).second) continue;
            const Go answer = visit(folder, true);
            if (answer == Go::Stop) return;
            if (answer == Go::Past) continue;
            const Listing found = list(folder, by_hand ? Remote() : *remote);
            if (!found.whole) continue;
            for (const fs::path& f : found.files)
                if (visit(f, false) == Go::Stop) return;
            if (left > 0)
                for (const fs::path& f : found.folders) next.push_back({real(f), left - 1});
        }
    }
}

bool Page::same(const Page& o) const {
    return where == o.where && std::equal(entries.begin(), entries.end(), o.entries.begin(), o.entries.end(), [](const Entry& a, const Entry& b) { return a.path == b.path && a.name == b.name; });
}

fs::path backups() {
    const fs::path at = user_folder(SDL_FOLDER_DOCUMENTS, "Documents") / "PaintSplash";
    std::error_code e;
    return fs::is_directory(at, e) && folders::writable(at) ? at : places::all().at(folders::Kind::Save).parent_path();
}

Page places(const Question& q) {
    std::erase_if(g_reading, [](const auto& r) { return ready(r.second); });
    Page page;
    const auto add = [&](const std::string& name, const fs::path& at) {
        std::error_code e;
        if (is_remote(at) || (fs::is_directory(at, e) && (!writes(q) || folders::writable(at)))) page.entries.push_back({at, name, true});
    };
    for (const auto& [name, at] : q.also) add(name, at);
    add(text("pick_downloads"), downloads());
    add(text("pick_home"), home());
    page.drives = drives();
    for (const fs::path& at : page.drives) add(name_of_drive(at), at);
    if (page.drives.empty() && only_ours()) page.note = text("pick_no_card");
    if (places::in_flatpak() && (writes(q) || q.want == Want::FileOrFolder)) add(name_of(backups()), backups());
    return page;
}

Page look(const fs::path& folder, const Question& q) {
    const std::shared_ptr<const Remote> remote = Remote::now();
    const bool near = remote->find(folder).empty();
    Page page{near ? places::shown(folder) : folder.string(), "", {}};
    auto [whole, late, at, folders, files, unknown] = read(folder, remote, near);
    for (const fs::path& f : unknown) (fits(f, q) ? files : folders).push_back(f);
    if (!unknown.empty()) sort(folders), sort(files);
    if (!whole && folders.empty() && files.empty()) {
        page.late = late;
        page.note = text(late ? "pick_late" : "pick_gone");
        return page;
    }
    std::erase_if(files, [&](const fs::path& f) { return !fits(f, q); });
    const bool loose = q.want == Want::FileOrFolder && std::any_of(files.begin(), files.end(), [](const fs::path& f) { return small(name_of(f.extension())) == ".bin"; });
    if (q.want == Want::Save) page.entries.push_back({folder, text("pick_save"), false, true});
    else if (q.want == Want::Folder || q.want == Want::NewPlace || loose) page.entries.push_back({folder, text("pick_folder"), false, true});
    for (const fs::path& f : folders) page.entries.push_back({f, name_of(f), true});
    if (q.want == Want::File || q.want == Want::FileOrFolder)
        for (const fs::path& f : files) page.entries.push_back({f, name_of(f)});
    if (page.entries.empty()) page.note = text("pick_empty");
    return page;
}

bool arrived(const fs::path& folder) {
    const auto at = g_reading.find(folder);
    return at != g_reading.end() && ready(at->second);
}

Walk::Walk(Question question) : question_(std::move(question)) {
    const Page first = places(question_);
    if (first.entries.size() != 1) return;
    one_ = true;
    at_.push_back({first.entries[0].path, 0});
}

bool Walk::changed(const Page& shown) const {
    std::error_code e;
    if (shown.late) return arrived(at_.back().first);
    if (at_.empty()) return question_.want != Want::Save && question_.want != Want::NewPlace && !page().same(shown);
    return !shown.entries.empty() && !is_remote(at_.back().first) && !fs::is_directory(at_.back().first, e);
}

int Walk::line(const Page& shown) const {
    if (entry_.empty()) return line_;
    const auto at = std::find_if(shown.entries.begin(), shown.entries.end(), [&](const Entry& e) { return e.path == entry_; });
    return at == shown.entries.end() ? line_ : (int)(at - shown.entries.begin());
}

void Walk::stay_at(const Entry& entry) { entry_ = entry.path; }

bool Walk::up() {
    entry_.clear();
    if (at_.size() <= (one_ ? 1 : 0)) return false;
    line_ = at_.back().second;
    at_.pop_back();
    return true;
}

bool Walk::choose(int line, const Entry& entry) {
    entry_.clear();
    line_ = line;
    if (!entry.folder) return true;
    at_.push_back({entry.path, line});
    line_ = 0;
    return false;
}

}  // namespace desktop::browse
