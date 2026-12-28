#include "update_install.h"

#include <archive.h>
#include <archive_entry.h>
#include <fcntl.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <fstream>
#include <memory>
#include <vector>

#ifdef __APPLE__
#include <spawn.h>
#include <stdio.h>
#include <sys/wait.h>
#endif

#include "../folders.h"
#include "../platform.h"

namespace desktop::update_install {
namespace {

namespace fs = std::filesystem;

constexpr uint64_t kMostUnpacked = 2ull << 30;
constexpr const char *kPlace = ".paintsplash-update", *kDownload = "download", *kNew = "new", *kOld = "old", *kInUse = "in-use", *kList = "list", *kLock = "lock", *kBundle = "PaintSplash.app";
#ifdef _WIN32
constexpr const char* kProgram = "PaintSplash.exe";
constexpr const char* kLibraries[] = {"avcodec-", "avutil-"};
#else
constexpr const char* kProgram = "paintsplash";
constexpr const char* kLibraries[] = {"libavcodec.so.", "libavutil.so."};
#endif

struct Swap {
    Update update;
    std::string program;
    std::vector<std::string> files;
};

bool there(const fs::path& p) {
    std::error_code e;
    return fs::exists(fs::symlink_status(p, e));
}

#ifdef _WIN32
void make_writable(const fs::path& p) {
    std::error_code e;
    fs::permissions(p, fs::perms::owner_write, fs::perm_options::add, e);
}
#endif

bool clear(const fs::path& p) {
    std::error_code e;
    fs::remove_all(p, e);
#ifdef _WIN32
    if (there(p)) {
        make_writable(p);
        for (fs::recursive_directory_iterator it(p, e), end; !e && it != end; it.increment(e)) make_writable(it->path());
        fs::remove_all(p, e);
    }
#endif
    return !there(p);
}

bool is_library(const std::string& name) {
    return std::any_of(std::begin(kLibraries), std::end(kLibraries), [&](const char* l) { return name.starts_with(l); });
}

fs::path aside(const fs::path& program) {
#ifdef _WIN32
    return program.parent_path() / (program.stem().string() + ".old.exe");
#else
    return {};
#endif
}

bool read_list(const fs::path& file, Swap& s) {
    std::ifstream in(file);
    if (!std::getline(in, s.update.package) || !std::getline(in, s.update.from) || !std::getline(in, s.update.to) || !std::getline(in, s.program)) return false;
    for (std::string line; std::getline(in, line);)
        if (line.size() > 1) s.files.push_back(line);
    return !s.program.empty() && s.program.find_first_of("/\\") == s.program.npos;
}

bool same(const fs::path& a, const fs::path& b) {
    std::error_code e;
    if (fs::file_size(a, e) != fs::file_size(b, e) || e) return false;
    std::ifstream x(a, std::ios::binary), y(b, std::ios::binary);
    std::vector<char> p(1 << 16), q(1 << 16);
    while (x && y) {
        x.read(p.data(), (std::streamsize)p.size());
        y.read(q.data(), (std::streamsize)q.size());
        if (x.gcount() != y.gcount() || !std::equal(p.begin(), p.begin() + x.gcount(), q.begin())) return false;
    }
    return x.eof() && y.eof();
}

bool replace(const fs::path& from, const fs::path& to, const fs::path& kept, const Move& move) {
#ifdef _WIN32
    if (is_library(to.filename().string())) return move(to, kept) && move(from, to);
    make_writable(to);
#endif
    std::error_code e;
    fs::create_hard_link(to, kept, e);
    if (e) {
        // not fs::copy_file: it fails where the rights can't be set (a USB stick of another owner)
        const fs::path part = kept.string() + ".part";
        std::ofstream(part, std::ios::binary) << std::ifstream(to, std::ios::binary).rdbuf();
        if (!same(to, part)) return false;
        fs::permissions(part, fs::status(to, e).permissions(), e);
        folders::sync(part);
        fs::rename(part, kept, e);
    }
    return !e && move(from, to);
}

bool undo(const fs::path& at, const fs::path& root, const Swap& s, const Move& move) {
    bool ok = true;
#ifdef _WIN32
    const fs::path program = root / s.program;
    if (there(aside(program))) ok = move(aside(program), program);
#endif
    std::error_code e;
    fs::create_directory(at / kInUse, e);
    // Windows: a library this program has loaded can be neither replaced nor removed, only renamed
    const auto set_aside = [&](const std::string& name) { return clear(at / kInUse / name) && move(root / name, at / kInUse / name); };
    for (const std::string& line : s.files) {
        const std::string name = line.substr(1);
        if (line[0] == '=' && there(at / kOld / name)) ok &= move(at / kOld / name, root / name) || (set_aside(name) && move(at / kOld / name, root / name));
        else if (line[0] == '+' && !there(at / kNew / name)) ok &= clear(root / name) || set_aside(name);
    }
    folders::sync(root);
    clear(at / kInUse);
    return ok && clear(at / kList) && clear(at / kOld) && clear(at / kNew);
}

bool plain(const std::string& part) {
    return !part.empty() && part != "." && part != ".." && std::all_of(part.begin(), part.end(), [](unsigned char c) { return c >= ' ' && c < 0x7F && !strchr("\\:*?\"<>|", c); });
}

bool inside(const std::string& name, bool deep) {
    size_t from = 0;
    for (size_t to; (to = name.find('/', from)) != name.npos; from = to + 1)
        if (!deep || !plain(name.substr(from, to - from))) return false;
    return plain(name.substr(from));
}

Unpacked unpack_to(const fs::path& file, const fs::path& to, const std::string& top, bool deep) {
    struct Closed {
        void operator()(archive* a) const { archive_read_free(a); }
    };
    const std::unique_ptr<archive, Closed> a(archive_read_new());
#ifdef __linux__
    archive_read_support_format_tar(a.get());
    archive_read_support_filter_gzip(a.get());
#else
    archive_read_support_format_zip(a.get());
#endif
#ifdef _WIN32
    const int opened = archive_read_open_filename_w(a.get(), file.c_str(), 1 << 16);
#else
    const int opened = archive_read_open_filename(a.get(), file.c_str(), 1 << 16);
#endif
    if (opened != ARCHIVE_OK) return Unpacked::Damaged;
    std::vector<char> part(1 << 16);
    uint64_t total = 0;
    archive_entry* entry;
    int r;
    while ((r = archive_read_next_header(a.get(), &entry)) == ARCHIVE_OK) {
        std::string name = archive_entry_pathname(entry) ? archive_entry_pathname(entry) : "";
        const bool folder = archive_entry_filetype(entry) == AE_IFDIR;
        if (folder && name.ends_with("/")) name.pop_back();
        if (archive_entry_hardlink(entry) || archive_entry_symlink(entry) || (!folder && archive_entry_filetype(entry) != AE_IFREG)) return Unpacked::Damaged;
        std::error_code e;
        if (folder && name == top) continue;
        if (deep && (name == "recomplauncher.json" || name == "__MACOSX" || name.starts_with("__MACOSX/"))) continue;
        if (!name.starts_with(top + "/") || !inside(name = name.substr(top.size() + 1), deep) || (folder && !deep)) return Unpacked::Damaged;
        const fs::path out = to / name;
        fs::create_directories(folder ? out : out.parent_path(), e);
        if (e) return Unpacked::NotWritten;
        if (folder) continue;
        const int fd = open(out.string().c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
        if (fd < 0) return errno == EEXIST ? Unpacked::Damaged : Unpacked::NotWritten;
        bool written = true;
        la_ssize_t n;
        while (written && (n = archive_read_data(a.get(), part.data(), part.size())) > 0) {
            if ((total += (uint64_t)n) > kMostUnpacked) n = -1;
            if (n < 0) break;
            for (la_ssize_t at = 0; at < n && written;) {
                const ssize_t done = write(fd, part.data() + at, (unsigned)(n - at));
                written = done > 0;
                if (written) at += done;
            }
        }
        written = fsync(fd) == 0 && written;
        written = close(fd) == 0 && written;
        if (!written) return Unpacked::NotWritten;
        if (n < 0) return Unpacked::Damaged;
        fs::permissions(out, (fs::perms)(archive_entry_perm(entry) & 0111 ? 0755 : 0644), e);
    }
    return r == ARCHIVE_EOF ? Unpacked::Done : Unpacked::Damaged;
}

#ifdef __APPLE__
bool genuine_bundle(const fs::path& bundle) {
    const std::string file = bundle.string();
    const char* const words[] = {"/usr/bin/codesign", "--verify", "--deep", "--strict", file.c_str(), nullptr};
    static char* const none[] = {nullptr};
    pid_t child;
    int status = 0;
    if (posix_spawn(&child, words[0], nullptr, nullptr, (char* const*)words, none) != 0) return false;
    while (waitpid(child, &status, 0) < 0 && errno == EINTR) {}
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}
#endif

}  // namespace

bool move_file(const fs::path& from, const fs::path& to) {
    std::error_code e;
    fs::rename(from, to, e);
    return !e;
}

bool move_when_free(const fs::path& from, const fs::path& to) {
#ifdef _WIN32
    constexpr int kTries = 5;  // of two seconds each: a virus scanner or OneDrive can hold a new file that long
#else
    constexpr int kTries = 1;
#endif
    for (int i = 0; i < kTries; i++)
        if (move_file(from, to)) return true;
    return false;
}

fs::path place(const Program& p) { return p.file.parent_path() / kPlace; }

fs::path download(const Program& p) { return place(p) / kDownload; }

bool can_replace(const Program& p) {
    std::error_code e;
    const fs::path at = place(p);
    if (!fs::exists(p.file, e)) return false;
    if (fs::is_symlink(fs::symlink_status(at, e))) fs::remove(at, e);
    fs::create_directory(at, e);
    const bool ok = fs::is_directory(at, e) && folders::writable(at);
    if (fs::is_empty(at, e)) fs::remove(at, e);
    return ok;
}

bool take(const Program& p) {
    std::error_code e;
    fs::create_directory(place(p), e);
    Swap other;
    return platform::lock_file((place(p) / kLock).string()) && !read_list(place(p) / kList, other);
}

void leave(const Program& p) { platform::unlock_file((place(p) / kLock).string()); }

Unpacked unpack(const Program& p, const Update& u) {
    const fs::path at = place(p), file = download(p), to = at / kNew;
    std::error_code e;
    if (p.kind == Kind::Image) {
        char head[11] = {};
        std::ifstream in(file, std::ios::binary);
        in.read(head, sizeof head);
        if (!in || std::string(head, 4) != "\x7F" "ELF" || std::string(head + 8, 3) != "AI\x02") return Unpacked::Damaged;
        in.close();
        const fs::perms was = fs::status(p.file, e).permissions();
        fs::permissions(file, e ? (fs::perms)0755 : was | fs::perms::owner_exec, e);
        folders::sync(file);
        return (fs::status(file, e).permissions() & fs::perms::owner_exec) == fs::perms::none ? Unpacked::NotWritten : Unpacked::Done;
    }
    if (!clear(to) || !fs::create_directory(to, e)) return Unpacked::NotWritten;
    const bool bundle = p.kind == Kind::Bundle;
    const Unpacked result = unpack_to(file, bundle ? to / kBundle : to, bundle ? kBundle : u.package + "-v" + u.to, bundle);
    if (result != Unpacked::Done) return clear(to), result;
#ifdef __APPLE__
    const bool good = genuine_bundle(to / kBundle);
#else
    const bool good = fs::is_regular_file(to / kProgram, e);
#endif
    if (!good) return clear(to), Unpacked::Damaged;
    folders::sync(to);
    folders::sync(at);
    return Unpacked::Done;
}

bool swap(const Program& p, const Update& u, const Move& move) {
    const fs::path at = place(p), root = p.file.parent_path(), fresh = at / kNew;
    std::error_code e;
    if (p.kind == Kind::Image) {
        if (!move(download(p), p.file)) return false;
        folders::sync(root);
        return true;
    }
#ifdef __APPLE__
    if (renamex_np((fresh / kBundle).c_str(), p.file.c_str(), RENAME_SWAP) != 0) return false;
    folders::sync(root);
    clear(download(p));
    return true;
#endif
    Swap s{u, p.file.filename().string(), {}};
    for (fs::directory_iterator it(fresh, e), end; !e && it != end; it.increment(e)) {
        const std::string name = it->path().filename().string();
        const fs::path now = root / name;
        if (name == kProgram) continue;
        if (!there(now)) s.files.push_back("+" + name);
        else if (!fs::is_regular_file(now, e)) return false;
        else if (!same(it->path(), now)) s.files.push_back("=" + name);
    }
    for (fs::directory_iterator it(root, e), end; !e && it != end; it.increment(e)) {
        const std::string name = it->path().filename().string();
        if (is_library(name) && !there(fresh / name)) s.files.push_back("-" + name);
    }
    std::string list = u.package + "\n" + u.from + "\n" + u.to + "\n" + s.program + "\n";
    for (const std::string& line : s.files) list += line + "\n";
    if (e || !clear(at / kOld) || !fs::create_directory(at / kOld, e) || !folders::write_whole(at / kList, list)) return false;
    bool ok = true;
#ifdef _WIN32
    ok = clear(aside(p.file));
#endif
    for (const std::string& line : s.files) {
        const std::string name = line.substr(1);
        if (ok && line[0] == '=') ok = replace(fresh / name, root / name, at / kOld / name, move);
        else if (ok && line[0] == '+') ok = move(fresh / name, root / name);
    }
    folders::sync(root);
#ifdef _WIN32
    ok = ok && move(p.file, aside(p.file)) && move(fresh / kProgram, p.file);
#else
    ok = ok && move(fresh / kProgram, p.file);
#endif
    folders::sync(root);
    if (ok) clear(download(p));
    else undo(at, root, s, move);
    return ok;
}

void repair(Program& p, const std::string& package, const std::string& own, const Move& move) {
    const fs::path at = place(p), root = p.file.parent_path();
    if (!there(at) || !platform::lock_file((at / kLock).string())) return;
    Swap s;
    bool done = true;
    if (read_list(at / kList, s)) {
        if (s.update.package != package) done = false;
        else if (own == s.update.from) {
            done = undo(at, root, s, move);
            if (done) p.file = root / s.program;
        } else {
#ifdef _WIN32
            done = clear(aside(root / s.program));
#endif
            if (done && own == s.update.to) {
                clear(download(p));
                for (const std::string& line : s.files)
                    if (line[0] == '-') done &= clear(root / line.substr(1));
            }
        }
    }
    clear(at / kInUse);
    if (done) done = clear(at / kNew) && clear(at / kOld) && clear(at / kList);
    leave(p);
    std::error_code e;
    fs::remove(at / kLock, e);
    if (done && fs::is_empty(at, e)) fs::remove(at, e);
}

bool left_over(const Program& p, const std::string& own) {
    Swap s;
    return read_list(place(p) / kList, s) && s.update.to == own;
}

void forget(const Program& p) {
    const fs::path at = place(p);
    std::error_code e;
    Swap s;
    if (!there(at) || read_list(at / kList, s) || !platform::lock_file((at / kLock).string())) return;
    leave(p);
    clear(at);
}

}  // namespace desktop::update_install
