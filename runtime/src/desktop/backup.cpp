#include "backup.h"

#include <archive.h>
#include <archive_entry.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <set>
#include <thread>
#include <tuple>

#include "../folders.h"
#include "../kept_saves.h"
#include "../release.h"
#include "../runtime.h"
#include "../savestate.h"
#include "../ui/texts.h"
#include "options.h"
#include "places.h"

bool fs_save_busy(std::chrono::steady_clock::time_point now);

namespace desktop::backup {
namespace {

namespace fs = std::filesystem;
using folders::Kind;
using ui::text;

constexpr uint64_t kSaveFile = 16ull << 20, kSaveAll = 128ull << 20, kState = 512ull << 20, kAll = 5 * kState + kSaveAll;
constexpr int kMaxEntries = 2048;
constexpr const char *kSettings = "desktop-settings.txt", *kIncoming = "restoring", *kReady = "save-restored", *kKept = "save-before-import", *kRemoving = "-removing";
// kUndo is there while a restore puts its files in place: "save" in it = it brings a save (kReady), "settings" = those before it.
// The states before it are in kBefore in their folder, an empty file there: that slot was empty.
// At the end kUndo gets kRemoving behind its name until kBefore is gone: kBefore without either belongs to a restore that did
// not end, in a folder that was missing when the rest was taken back
constexpr const char *kUndo = "restore-undo", *kBefore = "before-import";
constexpr auto kSaveTime = std::chrono::seconds(15);

fs::path g_data;

fs::path at(Kind kind) { return places::all().at(kind); }

bool holds_save(const fs::path& dir) {
    std::error_code e;
    return fs::is_directory(dir / "user", e) && !fs::is_empty(dir / "user", e);
}

int slot_of(const std::string& name) {
    return name.size() == 9 && name.starts_with("slot") && name[4] >= '1' && name[4] <= '5' && (name.ends_with(".bin") || name.ends_with(".png")) ? name[4] - '0' : 0;
}

using cemu_save::save_name;

bool plain(const std::string& name) { return !name.empty() && name != "." && name != ".." && name.find_first_of("/\\") == name.npos; }

constexpr const char* kDay = "%Y-%m-%d %H:%M:%S";

std::string stamp(const char* format, time_t at) {
    struct tm t;
    char out[64];
    localtime_r(&at, &t);
    strftime(out, sizeof out, format, &t);
    return out;
}

void sync(const fs::path& path) {
    if (const int fd = ::open(path.string().c_str(), O_RDONLY | O_CLOEXEC); fd >= 0) {
        fsync(fd);
        ::close(fd);
    }
}

void sync_all(const fs::path& path) {
    std::error_code e;
    for (fs::recursive_directory_iterator it(path, e), end; !e && it != end; it.increment(e)) sync(it->path());
    sync(path);
}

bool drop(const fs::path& path) {
    std::error_code e;
    if (!fs::exists(path, e)) return true;
    fs::path away = path;
    away += kRemoving;
    fs::remove_all(away, e);
    fs::rename(path, away, e);
    if (e) return false;
    fs::remove_all(away, e);
    return true;
}

bool set_states_aside(const fs::path& states, const std::vector<int>& slots) {
    std::error_code e;
    const fs::path before = states / kBefore;
    if (!fs::create_directory(before, e)) return false;
    for (int n : slots)
        for (const char* ending : {".bin", ".png"}) {
            const std::string name = "slot" + std::to_string(n) + ending;
            if (fs::exists(states / name, e)) fs::rename(states / name, before / name, e);
            else if (!e && !std::ofstream(before / name)) return false;
            if (e) return false;
        }
    sync(before);
    sync(states);
    return true;
}

fs::path ended() { return g_data / (std::string(kUndo) + kRemoving); }

void drop_states_aside() {
    std::error_code e;
    const fs::path states = at(Kind::States);
    if (places::all().missing(Kind::States) || !drop(states / kBefore)) return;
    sync(states);
    fs::remove_all(ended(), e);
}

bool end_undo() {
    std::error_code e;
    fs::remove_all(ended(), e);
    fs::rename(g_data / kUndo, ended(), e);
    if (e) return false;
    sync(g_data);
    drop_states_aside();
    return true;
}

// The settings: at the start their file, before it is read, else those in use where they are replaced already
enum class Settings { AtStart, Replaced, Untouched };

// All a restore has put in place that did not come to its end
bool take_back(Settings settings) {
    std::error_code e;
    const fs::path undo = g_data / kUndo, states = at(Kind::States), before = states / kBefore;
    const bool begun = fs::exists(undo, e);
    if (e) return false;
    if (!begun && fs::exists(ended(), e)) return drop_states_aside(), true;
    if (!begun && !fs::exists(before, e)) return !e;
    if (fs::exists(undo / "save", e) && !drop(g_data / kReady)) return false;
    if (places::all().missing(Kind::States)) return false;
    std::vector<fs::path> names;
    if (fs::exists(before, e))
        for (fs::directory_iterator it(before, e), end; !e && it != end; it.increment(e)) names.push_back(it->path().filename());
    for (const fs::path& name : names) {
        if (e) return false;
        if (fs::file_size(before / name, e)) fs::rename(before / name, states / name, e);
        else if (!e && (fs::remove(states / name, e), !e)) fs::remove(before / name, e);
    }
    if (e) return false;
    sync(states);
    if (settings == Settings::Replaced && !options::replace((undo / "settings").string())) return false;
    if (settings == Settings::AtStart && fs::exists(undo / "settings", e)) {
        std::ifstream in(undo / "settings", std::ios::binary);
        const std::string text(std::istreambuf_iterator<char>(in), {});
        if (!in.is_open() || in.bad() || !folders::write_whole(at(Kind::Settings), text)) return false;
    }
    if (begun && !end_undo()) return false;
    if (!begun && !drop(before)) return false;
    LOG("[backup] a restore that did not end is taken back");
    return true;
}

std::vector<fs::path> files_in(const fs::path& dir, const Stop& stop = nullptr) {
    std::vector<fs::path> out;
    std::error_code e;
    for (fs::recursive_directory_iterator it(dir, e), end; !e && it != end && !(stop && stop()); it.increment(e))
        if (it->is_regular_file(e)) out.push_back(it->path().lexically_relative(dir));
    std::sort(out.begin(), out.end());
    return out;
}

std::vector<fs::path> save_files(const fs::path& save) {
    std::vector<fs::path> out;
    for (const char* part : {"user", "common"})
        for (const fs::path& f : files_in(save / part)) out.push_back(part / f);
    return out;
}

std::vector<fs::path> kept_folders() {
    std::vector<fs::path> out, in = {g_data};
    if (places::all().custom(Kind::Save)) in.push_back(at(Kind::Save).parent_path());
    for (const fs::path& folder : in) {
        std::error_code e;
        for (fs::directory_iterator it(folder, e), end; !e && it != end; it.increment(e))
            if (it->path().filename().string().starts_with(kKept) && !it->path().string().ends_with(kRemoving) && holds_save(it->path())) out.push_back(it->path());
    }
    std::sort(out.begin(), out.end(), [](const fs::path& a, const fs::path& b) { return a.filename() > b.filename(); });
    return out;
}

bool move_file(const fs::path& from, const fs::path& to) {
    std::error_code e;
    fs::rename(from, to, e);
    if (!e) return true;
    fs::path part = to;
    part += ".tmp";
    fs::copy_file(from, part, fs::copy_options::overwrite_existing, e);
    if (!e) {
        sync(part);
        fs::rename(part, to, e);
    }
    std::error_code ignored;
    fs::remove(part, ignored);
    return !e;
}

bool is_kept(const fs::path& save) {
    const auto before = kept_folders();
    return std::any_of(before.begin(), before.end(), [&](const fs::path& f) { return !folders::same(f, save) && kept_saves::same(f, save); });
}

// the save in place is set aside, and goes back when the restored one cannot take its place
bool exchange(const fs::path& ready, const fs::path& save) {
    std::error_code e, back;
    fs::path old;
    if (fs::exists(save, e)) fs::rename(save, old = folders::aside(Kind::Save, g_data), e);
    if (e) return false;
    fs::rename(ready, save, e);
    if (old.empty()) return !e;
    if (e) fs::rename(old, save, back);
    else if (!holds_save(old) || is_kept(old)) drop(old);
    return !e;
}

bool same_disk(const fs::path& a, const fs::path& b) {
    struct stat x{}, y{};
    return !stat(a.string().c_str(), &x) && !stat(b.string().c_str(), &y) && x.st_dev == y.st_dev;
}

// "": the folders of the save and the states have the room for what is copied there. In the usual ones it only gets another name
std::string no_room(const fs::path& in, bool save, const std::vector<int>& slots) {
    std::error_code e;
    const fs::path states = at(Kind::States), home = at(Kind::Save).parent_path();
    const uint64_t for_save = save && places::all().custom(Kind::Save) ? folders::size_of(Kind::Save, in / "save") + folders::kSpare : 0;
    uint64_t for_states = 0;
    if (!slots.empty() && !same_disk(in, states))
        for (int n : slots)
            for (const char* ending : {".bin", ".png"})
                if (const uint64_t size = fs::file_size(in / "states" / ("slot" + std::to_string(n) + ending), e); !e) for_states += size;
    const bool one = same_disk(home, states);
    for (const auto& [kind, folder, own, other] : {std::tuple(Kind::Save, home, for_save, for_states), std::tuple(Kind::States, states, for_states, for_save)}) {
        const uint64_t need = own + (one ? other : 0);
        const auto space = fs::space(folder, e);
        if (!own || e || space.available >= need) continue;
        const uint64_t needs = (need + (1 << 20) - 1) >> 20, has = space.available >> 20;
        return places::label(kind) + ": " + places::shown(at(kind)) + "\n\n" + text("space_text", {std::to_string(needs), std::to_string(has), std::to_string(needs - has)});
    }
    return "";
}

struct Closed {
    void operator()(archive* a) const { archive_free(a); }
    void operator()(archive_entry* a) const { archive_entry_free(a); }
};

struct Opened {
    int fd;
    ~Opened() {
        if (fd >= 0) ::close(fd);
    }
};

bool add(archive* zip, const fs::path& file, const std::string& name, bool pack) {
    std::error_code e;
    const uint64_t size = fs::file_size(file, e);
    std::ifstream in(file, std::ios::binary);
    if (e || !in) return false;
    std::unique_ptr<archive_entry, Closed> entry(archive_entry_new());
    archive_entry_set_pathname_utf8(entry.get(), name.c_str());
    archive_entry_set_size(entry.get(), (la_int64_t)size);
    archive_entry_set_filetype(entry.get(), AE_IFREG);
    archive_entry_set_perm(entry.get(), 0644);
    struct stat st{};
    archive_entry_set_mtime(entry.get(), stat(file.string().c_str(), &st) ? time(nullptr) : st.st_mtime, 0);
    if (pack) archive_write_zip_set_compression_deflate(zip);
    else archive_write_zip_set_compression_store(zip);
    if (archive_write_header(zip, entry.get()) != ARCHIVE_OK) return false;
    std::vector<char> part(1 << 20);
    uint64_t left = size;
    while (left) {
        in.read(part.data(), (std::streamsize)std::min<uint64_t>(left, part.size()));
        const auto n = in.gcount();
        if (n <= 0 || archive_write_data(zip, part.data(), (size_t)n) != n) return false;
        left -= (uint64_t)n;
    }
    return in.peek() == EOF && archive_write_finish_entry(zip) == ARCHIVE_OK;
}

void copy_with_times(const fs::path& from, const fs::path& to, std::error_code& e) {
    fs::create_directories(to.parent_path(), e);
    fs::copy_file(from, to, fs::copy_options::overwrite_existing, e);
    std::error_code ignored;
    fs::permissions(to, fs::perms::owner_write, fs::perm_options::add, ignored);  // not "read-only": the game writes it again
    if (const auto time = fs::last_write_time(from, ignored); !ignored) fs::last_write_time(to, time, ignored);
}

// the half second keeps the difference between the two clocks from ending in the second before
void set_time(const fs::path& file, time_t at) {
    using namespace std::chrono;
    std::error_code ignored;
    fs::last_write_time(file, fs::file_time_type::clock::now() + duration_cast<fs::file_time_type::duration>(system_clock::from_time_t(at) - system_clock::now() + milliseconds(500)), ignored);
}

fs::path place(const std::string& name) {
    const fs::path in = g_data / kIncoming;
    if (name.starts_with("save/user/") && plain(name.substr(10))) return in / name;
    if (name.starts_with("save/common/") && plain(name.substr(12))) return in / name;
    if (name.starts_with("states/") && slot_of(name.substr(7))) return in / name;
    return name == kSettings ? in / name : fs::path();
}

std::string unzip(const fs::path& file) {
    const std::string damaged = text("backup_damaged"), full = text("files_not_written");
    const std::unique_ptr<archive, Closed> zip(archive_read_new());
    archive_read_support_format_zip_seekable(zip.get());
    if (archive_read_open_filename(zip.get(), file.string().c_str(), 1 << 16) != ARCHIVE_OK) return damaged;
    std::set<std::string> names;
    std::vector<char> part(1 << 20);
    uint64_t all = 0, saves = 0;
    archive_entry* entry;
    int r;
    while ((r = archive_read_next_header(zip.get(), &entry)) == ARCHIVE_OK) {
        const char* given = archive_entry_pathname_utf8(entry);
        if (!given) given = archive_entry_pathname(entry);
        const std::string name = given ? given : "";
        if (!names.insert(name).second || names.size() > kMaxEntries) return damaged;
        const fs::path to = archive_entry_filetype(entry) == AE_IFREG ? place(name) : fs::path();
        if (to.empty()) continue;
        std::error_code e;
        fs::create_directories(to.parent_path(), e);
        std::ofstream out(to, std::ios::binary);
        const bool state = name.starts_with("states/");
        uint64_t size = 0;
        for (la_ssize_t n; (n = archive_read_data(zip.get(), part.data(), part.size())) != 0;) {
            if (n < 0) return damaged;
            size += (uint64_t)n;
            all += (uint64_t)n;
            saves += state ? 0 : (uint64_t)n;
            if (size > (state ? kState : kSaveFile) || saves > kSaveAll || all > kAll) return damaged;
            out.write(part.data(), n);
        }
        if (!out.flush()) return full;
        out.close();
        if (!state && archive_entry_mtime_is_set(entry)) set_time(to, archive_entry_mtime(entry));
    }
    return r == ARCHIVE_EOF ? "" : damaged;
}

std::string take_file(const fs::path& file) {
    std::error_code e;
    const std::string name = file.filename().string(), ending = fs::path(name).extension().string();
    if (ending == ".zip" || ending == ".ZIP") return unzip(file);
    const fs::path to = save_name(name) ? place("save/user/" + name) : slot_of(name) ? place("states/" + name) : fs::path();
    if (to.empty()) return "";
    if (fs::file_size(file, e) > (save_name(name) ? kSaveFile : kState) || e) return text("backup_damaged");
    copy_with_times(file, to, e);
    return e ? text("files_not_written") : "";
}

uint64_t mine() { return release::title_of(release::id()); }

const char* region(uint64_t title) {
    release::Id id = release::Id::CS_USA;
    release::of_title(title, id);
    return id == release::Id::CS_EUR ? "region_eur" : id == release::Id::CS_JPN ? "region_jpn" : "region_usa";
}

Found look() {
    const fs::path in = g_data / kIncoming;
    std::error_code e;
    Found f;
    f.parts = {holds_save(in / "save"), false, fs::is_regular_file(in / kSettings, e)};
    for (int n = 1; n <= ss::kSlots; n++)
        if (fs::is_regular_file(in / "states" / ("slot" + std::to_string(n) + ".bin"), e)) f.slots.push_back(n);
    f.parts.states = !f.slots.empty();
    return f;
}

Found with_saves(cemu_save::Found& seen, const char* nothing) {
    Found found = seen.saves.size() == 1 ? take(seen.saves[0]) : look();
    if (seen.saves.size() > 1) found.saves = std::move(seen.saves);
    found.cut_short = seen.cut_short;
    if (found.error.empty() && !found.parts.any() && found.saves.empty()) found.error = text(found.cut_short ? "backup_cemu_limit" : nothing);
    return found;
}

}  // namespace

void use(const std::string& data) { g_data = data; }

Parts there() {
    std::error_code e;
    Parts p{holds_save(at(Kind::Save)), false, fs::exists(at(Kind::Settings), e)};
    for (int n = 1; n <= ss::kSlots; n++) p.states |= fs::is_regular_file(at(Kind::States) / ("slot" + std::to_string(n) + ".bin"), e);
    return p;
}

int states_megabytes() {
    uint64_t all = 0;
    const fs::path states = at(Kind::States);
    for (const fs::path& f : files_in(states)) {
        std::error_code e;
        if (slot_of(f.string())) all += fs::file_size(states / f, e);
    }
    return (int)((all + (1 << 20) - 1) >> 20);
}

std::string name(const Parts& p) {
    const std::string only = p.save + p.states + p.settings > 1 ? "" : text(p.save ? "backup_name_save" : p.states ? "backup_name_states" : "backup_name_settings") + "-";
    std::string name = "PaintSplash-" + only + stamp("%Y-%m-%d-%H.%M", time(nullptr)) + ".zip";
    std::replace(name.begin(), name.end(), ' ', '-');
    return name;
}

std::string write(const std::string& file, const Parts& parts) {
    const auto start = std::chrono::steady_clock::now();
    while (std::chrono::steady_clock::now() - start < kSaveTime && (fs_save_busy(std::chrono::steady_clock::now()) || ss::writes_pending()))
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    const std::string part = file + ".part";
    const fs::path save = at(Kind::Save), states = at(Kind::States);
    bool readable = true;
    {
        const Opened out{::open(part.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0666)};
        if (out.fd < 0) return text("files_not_written");
        const std::unique_ptr<archive, Closed> zip(archive_write_new());
        archive_write_set_format_zip(zip.get());
        archive_write_zip_set_compression_deflate(zip.get());
        if (archive_write_open_fd(zip.get(), out.fd) != ARCHIVE_OK) return text("files_not_written");
        if (parts.save)
            for (const fs::path& f : save_files(save)) readable = readable && add(zip.get(), save / f, "save/" + f.generic_string(), true);
        if (parts.states)
            for (const fs::path& f : files_in(states))
                if (slot_of(f.string())) readable = readable && add(zip.get(), states / f, "states/" + f.string(), false);
        if (parts.settings) readable = readable && add(zip.get(), at(Kind::Settings), kSettings, true);
        const bool written = archive_write_close(zip.get()) == ARCHIVE_OK;
        if (!readable || !written) LOG("[backup] %s", archive_error_string(zip.get()) ? archive_error_string(zip.get()) : "cannot read");
        if (!written) readable = false;
    }
    std::error_code e;
    if (readable) {
        sync(part);
        fs::rename(part, file, e);
        if (!e) return "";
    }
    fs::remove(part, e);
    return text("files_not_written");
}

Found read(const std::vector<std::string>& files, const Stop& stop) {
    forget();
    std::error_code e;
    std::string error;
    cemu_save::Found saves;
    for (const std::string& f : files) {
        if (!fs::is_directory(f, e)) {
            error = take_file(f);
        } else {
            cemu_save::Found in = cemu_save::look(f, mine(), at(Kind::Save), stop);
            const bool single = in.saves.empty() && !in.present, known = std::any_of(in.saves.begin(), in.saves.end(), [](const auto& s) { return s.title != 0; });
            saves.saves.insert(saves.saves.end(), std::make_move_iterator(in.saves.begin()), std::make_move_iterator(in.saves.end()));
            saves.cut_short |= in.cut_short;
            if (known) continue;
            for (const fs::path& inside : files_in(f, stop))
                if (error.empty() && ((single && inside.extension() == ".bin") || slot_of(inside.filename().string()))) error = take_file(fs::path(f) / inside);
        }
        if (!error.empty()) break;
    }
    if (const fs::path save = g_data / kIncoming / "save"; save_files(save) == std::vector<fs::path>{"user/cf.bin"}) fs::remove_all(save, e);
    Found found;
    if (error.empty()) found = with_saves(saves, "backup_nothing_files");
    else found.error = text("backup_failed", {error});
    if (!found.error.empty()) forget();
    return found;
}

Found read_kept(const std::string& folder) {
    forget();
    std::error_code e;
    for (const fs::path& f : save_files(folder))
        if (!e) copy_with_times(fs::path(folder) / f, g_data / kIncoming / "save" / f, e);
    Found found = look();
    if (e || !found.parts.save) {
        found.error = text("backup_failed", {text("files_not_written")});
        forget();
    }
    return found;
}

Found read_cemu(const std::string& folder, const Stop& stop) {
    forget();
    cemu_save::Found saves = cemu_save::look(folder, mine(), at(Kind::Save), stop);
    std::erase_if(saves.saves, [](const auto& s) { return s.ours; });
    return with_saves(saves, "backup_cemu_none");
}

Found take(const cemu_save::Save& save) {
    const fs::path to = g_data / kIncoming / "save";
    std::error_code e;
    fs::remove_all(to, e);
    Found found;
    if (!save.whole) {
        found.error = text("backup_cemu_damaged");
        return found;
    }
    for (const auto& [part, files] : {std::pair("user", &save.user), std::pair("common", &save.common)})
        for (const fs::path& f : *files)
            if (!e) copy_with_times(f, to / part / f.filename(), e);
    found = look();
    if (e || !found.parts.save) found.error = text("backup_failed", {text("files_not_written")});
    found.about = text("backup_saved_on", {day(save)});
    if (!save.account.empty()) found.about += "\n" + text("backup_cemu_account", {save.account});
    if (save.title && save.title != mine()) found.about += "\n\n" + text("backup_cemu_region", {text(region(save.title)), text(region(mine()))});
    return found;
}

std::string day(const cemu_save::Save& save) { return stamp(kDay, save.saved); }

std::string whose(const cemu_save::Save& save) {
    std::string who = save.account.empty() ? "" : text("backup_cemu_account", {save.account});
    if (save.title && save.title != mine()) who += (who.empty() ? "" : ", ") + text(region(save.title));
    return who;
}

std::string restore(const Parts& parts, std::vector<int>& refused, bool from_kept) {
    const fs::path in = g_data / kIncoming, undo = g_data / kUndo, states = at(Kind::States);
    const std::string failed = text("backup_failed", {text("files_not_written")});
    std::error_code e;
    refused.assign(5, 0);
    sync_all(in);
    std::vector<int> slots;
    if (parts.states) {
        if (!places::all().custom(Kind::States)) fs::create_directories(states, e);
        for (int n : look().slots) {
            const ss::Fit fit = ss::fit((in / "states" / ("slot" + std::to_string(n) + ".bin")).string());
            if (fit == ss::Fit::Fits) slots.push_back(n);
            else refused[(int)fit]++;
        }
    }
    if (const std::string full = no_room(in, parts.save, slots); !full.empty()) {
        forget();
        return full;
    }
    const auto prepare = [&] {
        if ((from_kept && !kept_saves::put_away(at(Kind::Save), g_data)) || !take_back(Settings::Untouched) || !drop(states / kBefore)) return false;
        const fs::path made = in / kUndo;
        fs::create_directories(made, e);
        if (e || (parts.save && !folders::write_whole(made / "save", ""))) return false;
        if (parts.settings && fs::exists(at(Kind::Settings), e)) fs::copy_file(at(Kind::Settings), made / "settings", e);
        else if (parts.settings && !e && !folders::write_whole(made / "settings", "")) return false;
        if (e) return false;
        sync_all(made);
        fs::rename(made, undo, e);
        sync(g_data);
        return !e;
    };
    auto settings = Settings::Untouched;
    const auto put_in_place = [&] {
        if (!slots.empty() && !set_states_aside(states, slots)) return false;
        for (int n : slots) {
            const std::string slot = "slot" + std::to_string(n);
            if (!move_file(in / "states" / (slot + ".bin"), states / (slot + ".bin"))) return false;
            move_file(in / "states" / (slot + ".png"), states / (slot + ".png"));
        }
        if (!slots.empty()) sync(states);
        if (parts.save) {
            if (!drop(g_data / kReady)) return false;
            fs::rename(in / "save", g_data / kReady, e);
            if (e) return false;
            sync(g_data);
        }
        if (parts.settings) {
            if (!options::replace((in / kSettings).string())) return false;
            settings = Settings::Replaced;
        }
        return end_undo();
    };
    bool ok = prepare();
    if (ok && !put_in_place()) {
        take_back(settings);
        ok = false;
    }
    forget();
    return ok ? "" : failed;
}

bool unfinished() {
    std::error_code e;
    return fs::exists(g_data / kUndo, e) || e;
}

void forget() {
    std::error_code e;
    fs::remove_all(g_data / kIncoming, e);
}

std::string about(const fs::path& save) {
    const auto [minutes, number] = kept_saves::about(save);
    char played[32], cards[8];
    snprintf(played, sizeof played, "%d:%02d", minutes / 60, minutes % 60);
    snprintf(cards, sizeof cards, "%04d", number);
    return minutes < 0 ? "" : text("save_played", {played}) + (number < 0 ? "" : ", " + text("opt_shuffle") + " " + cards);
}

std::vector<Kept> kept() {
    std::vector<Kept> out;
    const auto add = [&](const fs::path& f, int64_t saved, bool imported) { out.push_back({f.string(), stamp(kDay, saved), about(f), saved, imported}); };
    for (const kept_saves::Kept& k : kept_saves::list(g_data)) add(k.folder, k.saved, false);
    for (const fs::path& f : kept_folders()) add(f, folders::changed(Kind::Save, f), true);
    std::stable_sort(out.begin(), out.end(), [](const Kept& a, const Kept& b) { return a.saved > b.saved; });
    return out;
}

bool room_to_keep() { return kept_saves::room(at(Kind::Save), g_data); }

bool finish() {
    std::error_code e;
    bool ok = take_back(Settings::AtStart);
    forget();
    if (ok) fs::remove_all(at(Kind::States) / (std::string(kBefore) + kRemoving), e);
    const fs::path save = at(Kind::Save), ready = g_data / kReady;
    if (ok && holds_save(ready)) {
        e.clear();
        if (!fs::exists(save.parent_path(), e)) e = std::make_error_code(std::errc::io_error);
        else if (places::all().custom(Kind::Save)) {
            folders::Copy job{Kind::Save, ready, save, nullptr, "", 0, 0};
            if (kept_saves::same(ready, save) || folders::copy(job) == folders::Result::Done) {
                if (!drop(ready)) e = std::make_error_code(std::errc::io_error);  // it would go in again, over what is played until then
                if (!job.kept.empty() && is_kept(job.kept)) folders::remove(Kind::Save, job.kept);
            } else e = std::make_error_code(std::errc::io_error);
        } else if (!exchange(ready, save)) e = std::make_error_code(std::errc::io_error);
        ok &= !e;
        LOG("[backup] the restored save %s", e ? "could not be put in place" : "is in place");
        sync(g_data);
    }
    std::vector<fs::path> left;
    for (fs::directory_iterator it(g_data, e), end; !e && it != end; it.increment(e))
        if (it->path().string().ends_with(kRemoving) && it->path() != ended()) left.push_back(it->path());
    for (const fs::path& f : left) fs::remove_all(f, e);
    return ok;
}

bool delete_save() {
    bool ok = places::all().empty(Kind::Save);
    for (const fs::path& f : kept_folders()) ok &= folders::remove(Kind::Save, f);
    for (const fs::path& f : kept_saves::all(g_data)) ok &= folders::remove(Kind::Save, f);
    return ok;
}

bool remove_game(const std::vector<std::string>& made) {
    bool ok = places::all().remove_game();
    for (const char* name : {"game", "game-extracting", "game-before-extract", "states"}) ok &= drop(g_data / name);
    for (const std::string& f : made) ok &= drop(f);
    return ok;
}

}  // namespace desktop::backup
