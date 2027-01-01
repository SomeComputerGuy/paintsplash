#include "browse.h"

#include <SDL3/SDL.h>
#include <sys/stat.h>
#ifdef __linux__
#include <sys/sysmacros.h>
#endif

#include <algorithm>
#include <cmath>
#include <deque>
#include <set>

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

bool entries(const fs::path& folder, std::vector<fs::path>& folders, std::vector<fs::path>& files) {
    std::error_code e;
    fs::directory_iterator it(folder, e), end;
    for (; !e && it != end; it.increment(e)) {
        std::error_code ignored;
        if (name_of(it->path()).starts_with('.')) continue;
        if (it->is_directory(ignored)) folders.push_back(it->path());
        else if (it->is_regular_file(ignored)) files.push_back(it->path());
    }
    for (auto* all : {&folders, &files})
        std::sort(all->begin(), all->end(), [](const fs::path& a, const fs::path& b) { return small(name_of(a)) < small(name_of(b)); });
    return !e;
}

#ifdef __linux__
bool is_disk(const fs::path& at, const fs::path& in) {
    struct stat a{}, b{};
    return stat(at.c_str(), &a) == 0 && stat(in.c_str(), &b) == 0 && a.st_dev != b.st_dev;
}

// cards and drives are at /run/media/NAME, /run/media/USER/NAME, /media/USER/NAME or /mnt/NAME
std::vector<fs::path> find_drives() {
    std::vector<fs::path> out;
    const auto add = [&](const fs::path& link) {
        const fs::path at = real(link);
        if (std::find(out.begin(), out.end(), at) == out.end()) out.push_back(at);
    };
    for (const fs::path base : {"/run/media", "/media", "/mnt"}) {
        std::vector<fs::path> names, ignored;
        entries(base, names, ignored);
        for (const fs::path& name : names) {
            if (is_disk(name, base)) {
                add(name);
                continue;
            }
            std::vector<fs::path> inside;
            entries(name, inside, ignored);
            for (const fs::path& at : inside) add(at);
        }
    }
    return out;
}

// "NAME, microSD card (512 GB)"; Steam's own formatting gives no name, and then the folder has a long number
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

fs::path real(const fs::path& path) {
    std::error_code e;
    const fs::path at = fs::canonical(path, e);
    return e ? path : at;
}

void search(const std::vector<std::pair<fs::path, int>>& from, const Visit& visit) {
    std::set<fs::path> seen;
    for (const auto& [top, deep] : from) {
        std::deque<std::pair<fs::path, int>> next = {{real(top), deep}};
        for (; !next.empty(); next.pop_front()) {
            const auto [folder, left] = next.front();
            if (!seen.insert(folder).second) continue;
            const Go answer = visit(folder, true);
            if (answer == Go::Stop) return;
            std::vector<fs::path> folders, files;
            if (answer == Go::Past || !entries(folder, folders, files)) continue;
            for (const fs::path& f : files)
                if (visit(f, false) == Go::Stop) return;
            if (left > 0)
                for (const fs::path& f : folders) next.push_back({real(f), left - 1});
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
        if (fs::is_directory(at, e) && (!writes(q) || folders::writable(at))) page.entries.push_back({at, name, true});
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
    std::vector<fs::path> folders, files;
    if (!entries(folder, folders, files) && folders.empty() && files.empty()) {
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
