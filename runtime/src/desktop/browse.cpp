#include "browse.h"

#include <SDL3/SDL.h>
#include <sys/stat.h>
#ifdef __linux__
#include <sys/sysmacros.h>
#endif

#include <algorithm>
#include <cmath>
#include <deque>
#include <fstream>
#include <set>
#include <sstream>

#include "../folders.h"
#include "../ui/texts.h"
#include "places.h"
#include "steam_overlay.h"

namespace desktop::browse {
namespace {

namespace fs = std::filesystem;
using ui::text;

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
    std::set<fs::path> mounts;

    static Remote now();

    // is the path on one of them, also through links; touches none of them
    bool has(const fs::path& path) const {
        if (mounts.empty()) return false;
        std::deque<fs::path> left(path.begin(), path.end());
        fs::path at;
        for (int links = 0; !left.empty() && links < 40;) {
            const fs::path part = left.front();
            left.pop_front();
            at = part == ".." ? at.parent_path() : part.empty() || part == "." ? at : at / part;
            if (mounts.contains(at)) return true;
            std::error_code e;
            const fs::path to = fs::read_symlink(at, e);
            if (e) continue;
            links++;
            at = at.parent_path();
            left.insert(left.begin(), to.begin(), to.end());
        }
        return false;
    }
};

#ifdef __linux__
Remote Remote::now() {
    Remote out;
    const fs::path home = real(browse::home());
    std::ifstream in("/proc/self/mountinfo");
    for (std::string line; std::getline(in, line);) {
        std::string skipped, written, type, at;
        std::istringstream(line) >> skipped >> skipped >> skipped >> skipped >> written;
        if (const size_t end = line.find(" - "); end != std::string::npos) std::istringstream(line.substr(end + 3)) >> type;
        for (size_t i = 0; i < written.size(); i++) {
            const bool code = written[i] == '\\' && i + 3 < written.size();  // \040 is a space
            at += code ? (char)std::stoi(written.substr(i + 1, 3), nullptr, 8) : written[i];
            if (code) i += 3;
        }
        static const std::set<std::string> kTypes = {"nfs", "nfs4", "cifs", "smb3", "smbfs", "ceph", "afs", "9p", "fuse", "autofs"};
        const fs::path mount = at;
        const bool under_home = std::mismatch(mount.begin(), mount.end(), home.begin(), home.end()).first == mount.end();  // the app runs from there
        if (!under_home && (kTypes.contains(type) || type.starts_with("fuse."))) out.mounts.insert(mount);
        else out.mounts.erase(mount);  // a later one lies on top
    }
    return out;
}
#else
Remote Remote::now() { return {}; }
#endif

struct Listing {
    bool whole = false;
    std::vector<fs::path> folders, files;
};

void sort(std::vector<fs::path>& all) {
    std::sort(all.begin(), all.end(), [](const fs::path& a, const fs::path& b) { return small(name_of(a)) < small(name_of(b)); });
}

// Without what is on a network drive
Listing list(const fs::path& folder, const Remote& remote) {
    Listing out;
    const fs::path in = remote.mounts.empty() ? folder : real(folder);
    std::error_code e;
    fs::directory_iterator it(folder, e), end;
    for (; !e && it != end; it.increment(e)) {
        std::error_code ignored;
        if (name_of(it->path()).starts_with('.')) continue;
        if (!remote.mounts.empty() && (remote.mounts.contains(in / it->path().filename()) || (it->is_symlink(ignored) && remote.has(it->path())))) continue;
        if (it->is_directory(ignored)) out.folders.push_back(it->path());
        else if (it->is_regular_file(ignored)) out.files.push_back(it->path());
    }
    sort(out.folders);
    sort(out.files);
    out.whole = !e;
    return out;
}

#ifdef __linux__
bool is_disk(const fs::path& at, const fs::path& in) {
    struct stat a{}, b{};
    return stat(at.c_str(), &a) == 0 && stat(in.c_str(), &b) == 0 && a.st_dev != b.st_dev;
}

// cards and drives are at /run/media/NAME, /run/media/USER/NAME, /media/USER/NAME or /mnt/NAME
std::vector<fs::path> find_drives() {
    std::vector<fs::path> out;
    const Remote remote = Remote::now();
    const auto add = [&](const fs::path& link) {
        const fs::path at = real(link);
        if (std::find(out.begin(), out.end(), at) == out.end()) out.push_back(at);
    };
    for (const fs::path base : {"/run/media", "/media", "/mnt"}) {
        if (remote.has(base)) continue;
        const Listing names = list(base, remote);
        for (const fs::path& name : names.folders) {
            if (is_disk(name, base)) {
                add(name);
                continue;
            }
            for (const fs::path& at : list(name, remote).folders) add(at);
        }
    }
    return out;
}

// "NAME, 512 GB card"; Steam's own formatting gives no name, and then the folder has a long number
std::string name_of_drive(const fs::path& at) {
    std::string name = name_of(at);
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
bool is_remote(const fs::path& path) { return Remote::now().has(path); }

fs::path real(const fs::path& path) {
    std::error_code e;
    const fs::path at = fs::canonical(path, e);
    return e ? path : at;
}

void search(const std::vector<std::pair<fs::path, int>>& from, const Visit& visit) {
    std::set<fs::path> seen;
    const Remote remote = Remote::now();
    for (const auto& [top, deep] : from) {
        const bool by_hand = remote.has(top);
        std::deque<std::pair<fs::path, int>> next = {{real(top), deep}};
        for (; !next.empty(); next.pop_front()) {
            const auto [folder, left] = next.front();
            if (!seen.insert(folder).second) continue;
            const Go answer = visit(folder, true);
            if (answer == Go::Stop) return;
            if (answer == Go::Past) continue;
            const Listing found = list(folder, by_hand ? Remote() : remote);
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
    Page page;
    const auto add = [&](const std::string& name, const fs::path& at) {
        std::error_code e;
        if (!is_remote(at) && fs::is_directory(at, e) && (!writes(q) || folders::writable(at))) page.entries.push_back({at, name, true});
    };
    for (const auto& [name, at] : q.also) add(name, at);
    add(text("pick_downloads"), downloads());
    add(text("pick_home"), home());
    const std::vector<fs::path> all = drives();
    for (const fs::path& at : all) add(name_of_drive(at), at);
    if (all.empty() && only_ours()) page.note = text("pick_no_card");
    if (places::in_flatpak() && (writes(q) || q.want == Want::FileOrFolder)) add(name_of(backups()), backups());
    return page;
}

Page look(const fs::path& folder, const Question& q) {
    Page page{places::shown(folder), "", {}};
    auto [whole, folders, files] = list(folder, Remote::now());
    if (!whole && folders.empty() && files.empty()) {
        page.note = text("pick_gone");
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

Walk::Walk(Question question) : question_(std::move(question)) {
    const Page first = places(question_);
    if (first.entries.size() != 1) return;
    one_ = true;
    at_.push_back({first.entries[0].path, 0});
}

bool Walk::changed(const Page& shown) const {
    std::error_code e;
    if (at_.empty()) return question_.want != Want::Save && question_.want != Want::NewPlace && !page().same(shown);
    return !shown.entries.empty() && !fs::is_directory(at_.back().first, e);
}

int Walk::line() const {
    if (entry_.empty()) return line_;
    const Page now = page();
    const auto at = std::find_if(now.entries.begin(), now.entries.end(), [&](const Entry& e) { return e.path == entry_; });
    return at == now.entries.end() ? line_ : (int)(at - now.entries.begin());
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
