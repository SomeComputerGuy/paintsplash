#include <archive.h>
#include <archive_entry.h>

#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <windows.h>

#include <process.h>
#else
#include <sys/wait.h>
#include <unistd.h>
#endif

#include "desktop/update_install.h"
#include "platform.h"
#include "recomp_table.h"

namespace fs = std::filesystem;
using namespace desktop::update_install;

const RecompEntry* g_recomp_funcs = nullptr;
unsigned g_recomp_func_count = 0;

void log_msg(const char* format, ...) {
    va_list a;
    va_start(a, format);
    vfprintf(stderr, format, a);
    fputc('\n', stderr);
    va_end(a);
}

namespace {

constexpr const char *kOldVersion = "0.7.0", *kNewVersion = "0.7.1", *kPackage = "paintsplash-test";
constexpr int kEnded = 77, kRefused = 3;
#ifdef _WIN32
constexpr const char *kProgram = "PaintSplash.exe", *kCodec = "avcodec-63.dll", *kUtilOld = "avutil-61.dll", *kUtilNew = "avutil-62.dll";
#else
constexpr const char *kProgram = "paintsplash", *kCodec = "libavcodec.so.63", *kUtilOld = "libavutil.so.61", *kUtilNew = "libavutil.so.62";
#endif

using Files = std::map<std::string, std::string>;
int g_failed = 0, g_done = 0;
fs::path g_work;
std::string g_self;

void check(const std::string& what, bool ok) {
    g_done++;
    if (!ok) {
        printf("FAILED %s\n", what.c_str());
        fflush(stdout);
        g_failed++;
    }
}

std::string read(const fs::path& file) {
    std::ostringstream out;
    out << std::ifstream(file, std::ios::binary).rdbuf();
    return out.str();
}

void write(const fs::path& file, const std::string& bytes, bool program = false) {
    fs::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary) << bytes;
    if (program) fs::permissions(file, (fs::perms)0755);
}

Files all(const fs::path& root) {
    Files found;
    for (const auto& f : fs::recursive_directory_iterator(root))
        if (f.is_regular_file()) found[f.path().lexically_relative(root).generic_string()] = read(f.path());
    return found;
}

void pause(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

void wipe(const fs::path& p) {
    std::error_code e;
    for (fs::recursive_directory_iterator it(p, e), end; !e && it != end; it.increment(e))
        if (it->is_regular_file()) fs::permissions(it->path(), fs::perms::owner_write, fs::perm_options::add);
    // Windows: a deleted file stays in its folder for as long as another program, a virus scanner for example, has it open
    for (int i = 0; i < 100; i++, pause(100)) {
        fs::remove_all(p, e);
        if (!e) return;
    }
    fs::remove_all(p);
}

int run(const fs::path& program, const std::vector<std::string>& words, bool wait = true) {
#ifdef _WIN32
    std::vector<std::wstring> wide = {L"\"" + program.wstring() + L"\""};
    for (const std::string& w : words) wide.push_back(L"\"" + fs::path(w).wstring() + L"\"");
    std::vector<const wchar_t*> pointers;
    for (const auto& w : wide) pointers.push_back(w.c_str());
    pointers.push_back(nullptr);
    return (int)_wspawnv(wait ? _P_WAIT : _P_NOWAIT, program.c_str(), pointers.data());
#else
    const pid_t child = fork();
    if (!child) {
        std::vector<char*> pointers = {(char*)program.c_str()};
        for (const std::string& w : words) pointers.push_back((char*)w.c_str());
        pointers.push_back(nullptr);
        execv(program.c_str(), pointers.data());
        _exit(127);
    }
    if (!wait) return 0;
    int status = 0;
    waitpid(child, &status, 0);
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
#endif
}

struct Entry {
    std::string name, bytes;
    int type = AE_IFREG, mode = 0644;
};

void pack(const fs::path& file, const std::vector<Entry>& entries) {
    archive* a = archive_write_new();
#ifdef __linux__
    archive_write_set_format_pax_restricted(a);
    archive_write_add_filter_gzip(a);
#else
    archive_write_set_format_zip(a);
#endif
#ifdef _WIN32
    check("the archive is made", archive_write_open_filename_w(a, file.c_str()) == ARCHIVE_OK);
#else
    check("the archive is made", archive_write_open_filename(a, file.c_str()) == ARCHIVE_OK);
#endif
    for (const Entry& f : entries) {
        archive_entry* e = archive_entry_new();
        archive_entry_set_pathname(e, f.name.c_str());
        archive_entry_set_filetype(e, (unsigned)f.type);
        archive_entry_set_perm(e, (unsigned short)f.mode);
        if (f.type == AE_IFLNK) archive_entry_set_symlink(e, f.bytes.c_str());
        else archive_entry_set_size(e, (int64_t)f.bytes.size());
        archive_write_header(a, e);
        if (f.type == AE_IFREG) archive_write_data(a, f.bytes.data(), f.bytes.size());
        archive_entry_free(e);
    }
    archive_write_free(a);
}

#ifdef _WIN32
void hold(const fs::path& file, int ms) {
    const HANDLE h = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    std::thread([h, ms] {
        pause(ms);
        CloseHandle(h);
    }).detach();
}
#endif

int child(int argc, char** argv) {
    Program p{(Kind)atoi(argv[2]), fs::path(argv[3])};
    const std::string step = argv[1], version = read(p.file).ends_with("NEW") ? kNewVersion : kOldVersion;
#ifdef _WIN32
    LoadLibraryExW((p.file.parent_path() / kCodec).c_str(), nullptr, DONT_RESOLVE_DLL_REFERENCES);
#endif
    if (step == "--repair") {
        repair(p, kPackage, version);
        return 0;
    }
    if (step == "--updated") {
        const fs::path aside = p.file.parent_path() / (p.file.stem().string() + ".old.exe");
        repair(p, kPackage, version);
        const bool left = left_over(p, version) && fs::exists(aside);
        int tries = 0;
        for (; tries < 10 && left_over(p, version); tries++) {
            pause(1000);
            repair(p, kPackage, version);
        }
        write(argv[4], (left ? "in use, " : "") + std::string(left_over(p, version) || fs::exists(aside) ? "left over" : "clean"));
        return 0;
    }
    const std::string more = argc > 5 ? argv[5] : "";
    int left = argc > 4 ? atoi(argv[4]) : -1;
    const bool refuse = more == "refuse";
    const Move move = [&](const fs::path& from, const fs::path& to) {
        if (left-- != 0) return move_when_free(from, to);
        if (refuse) return false;
#ifdef _WIN32
        TerminateProcess(GetCurrentProcess(), kEnded);
#endif
        _exit(kEnded);
    };
    const Update u{kPackage, kOldVersion, kNewVersion};
    if (!can_replace(p) || !take(p)) return 4;
    if (unpack(p, u) != Unpacked::Done) return 5;
#ifdef _WIN32
    if (more == "held") {
        hold(place(p) / "new" / kProgram, 1000);
        hold(place(p) / "new" / kCodec, 4000);
        hold(p.file.parent_path() / "ffmpeg-source.txt", 1000);
    }
#endif
    const bool done = swap(p, u, move);
    leave(p);
    if (done && more == "start") {
        run(p.file, {"--updated", argv[2], argv[3], argv[6]}, false);
        pause(2500);
    }
    return done ? 0 : kRefused;
}

#ifdef __APPLE__

void make_bundle(const fs::path& bundle, const std::string& program) {
    write(bundle / "Contents/MacOS/paintsplash", program, true);
    write(bundle / "Contents/Info.plist", "<?xml version=\"1.0\"?><plist version=\"1.0\"><dict><key>CFBundleIdentifier</key><string>io.github.somecomputerguy.updatetest</string>"
                                          "<key>CFBundleExecutable</key><string>paintsplash</string><key>CFBundlePackageType</key><string>APPL</string></dict></plist>\n");
    check("signed " + bundle.string(), run("/usr/bin/codesign", {"--force", "--sign", "-", bundle.string()}) == 0);
}

void bundles() {
    const fs::path root = g_work / "Приложения 日本", app = root / "Paint Splash 1.app", made = g_work / "made";
    const Program p{Kind::Bundle, app};
    for (const bool damaged : {false, true}) {
        wipe(g_work);
        make_bundle(app, g_self);
        make_bundle(made / "PaintSplash.app", g_self);
        write(made / "PaintSplash.app/Contents/Resources/new.txt", "NEW");
        check("signed again", run("/usr/bin/codesign", {"--force", "--sign", "-", (made / "PaintSplash.app").string()}) == 0);
        if (damaged) write(made / "PaintSplash.app/Contents/Resources/new.txt", "NEVER");
        check("marked", run("/usr/bin/xattr", {"-w", "io.github.somecomputerguy.test", "x", (made / "PaintSplash.app/Contents/Resources/new.txt").string()}) == 0);
        write(root / "portable/data/save.txt", "mine");
        fs::create_directory(place(p));
        check("packed", run("/usr/bin/ditto", {"-c", "-k", "--norsrc", "--noextattr", "--keepParent", (made / "PaintSplash.app").string(), download(p).string()}) == 0);
        const Files before = all(app);
        const int result = run(app / "Contents/MacOS/paintsplash", {"--swap", "2", app.string()});
        if (damaged) {
            check("a bundle with a wrong signature is refused", result == 5 && all(app) == before);
            continue;
        }
        check("the running bundle is replaced: " + std::to_string(result), result == 0 && all(app) == all(made / "PaintSplash.app"));
        check("the new bundle is whole", run("/usr/bin/codesign", {"--verify", "--deep", "--strict", app.string()}) == 0);
        check("the new bundle starts", run(app / "Contents/MacOS/paintsplash", {"--repair", "2", app.string()}) == 0);
        check("nothing is left over", !fs::exists(place(p)) && read(root / "portable/data/save.txt") == "mine");
    }
}

#else

void folders_replaced() {
    const fs::path root = g_work / "Ж ü 日本 program", program = root / "Мой Paint Splash.exe";
    const Program p{Kind::Folder, program};
    const std::string top = std::string(kPackage) + "-v" + kNewVersion + "/", name = program.filename().string();
    const Files mine = {{"portable/data/save.txt", "mine"}, {"game/code/game.rpx", "mine too"}, {"notes.txt", "keep"}};
    Files before = mine, after = mine;
    before.insert({{name, g_self}, {kCodec, g_self + "1"}, {kUtilOld, "util 61"}, {"licenses.txt", "same"}, {"ffmpeg-source.txt", "old text"}});
    after.insert({{name, g_self + "NEW"}, {kCodec, g_self + "22"}, {kUtilNew, "util 62"}, {"licenses.txt", "same"}, {"ffmpeg-source.txt", "new text"}, {"added.txt", "added"}});
    const std::vector<Entry> good = {{top, "", AE_IFDIR, 0755}, {top + kProgram, g_self + "NEW", AE_IFREG, 0755}, {top + kCodec, g_self + "22", AE_IFREG, 0755}, {top + kUtilNew, "util 62", AE_IFREG, 0755},
                                     {top + "licenses.txt", "same"}, {top + "ffmpeg-source.txt", "new text"}, {top + "added.txt", "added"}};
    bool read_only = false;
    const auto prepare = [&](const std::vector<Entry>& entries) {
        wipe(root);
        for (const auto& [file, bytes] : before) write(root / file, bytes, file == name);
        if (read_only)
            for (const char* file : {name.c_str(), kCodec, kUtilOld, "ffmpeg-source.txt"}) fs::permissions(root / file, (fs::perms)0222, fs::perm_options::remove);
        fs::create_directory(place(p));
        pack(download(p), entries);
    };
    const auto start = [&](const char* step, const std::vector<std::string>& more = {}) {
        const fs::path aside = root / (program.stem().string() + ".old.exe"), own = fs::exists(program) ? program : aside;
        std::vector<std::string> words = {step, "0", own.string()};
        words.insert(words.end(), more.begin(), more.end());
        return run(own, words);
    };
    int steps, missing;
    const auto every_step = [&] {
        for (steps = missing = 0;; steps++) {
            prepare(good);
            const int result = start("--swap", {std::to_string(steps)});
            const std::string at = std::string(read_only ? "read-only, " : "") + "ended at step " + std::to_string(steps);
            missing += !fs::exists(program);
            const bool committed = fs::exists(program) && read(program).ends_with("NEW");
            check(at + ": result " + std::to_string(result), result == kEnded || (result == 0 && committed));
            check(at + ": the next start works", start("--repair") == 0);
            start("--repair");
            std::error_code e;
            if (!committed) fs::remove(download(p), e);
            fs::remove(place(p), e);
            const Files now = all(root);
            check(at + ": all files " + (committed ? "new" : "old"), now == (committed ? after : before));
            if (now != (committed ? after : before))
                for (const auto& [file, bytes] : now) printf("  %s %zu\n", file.c_str(), bytes.size());
            if (result != kEnded) break;
            prepare(good);
            check(at + ": a refused step is told", start("--swap", {std::to_string(steps), "refuse"}) == kRefused);
            wipe(place(p));
            check(at + ": a refused step changes nothing", all(root) == before);
        }
        check("every step was tried", steps >= 4);
        printf("folder%s: %d steps, the program was missing after %d of them\n", read_only ? ", read-only files" : "", steps, missing);
    };
    every_step();
    read_only = true;
    every_step();
    read_only = false;

    prepare(good);
    const fs::path report = g_work / "report.txt";
    check("updated and started again", start("--swap", {"-1", "start", report.string()}) == 0);
    for (int i = 0; i < 150 && !fs::exists(report); i++) pause(200);
    pause(200);
#ifdef _WIN32
    const char* const expected = "in use, clean";
#else
    const char* const expected = "clean";
#endif
    check("the new program cleans up while the old one still runs: " + read(report), read(report) == expected);
    check("nothing is left over", all(root) == after && !fs::exists(place(p)));
#ifdef _WIN32
    prepare(good);
    check("files held by another program", start("--swap", {"-1", "held"}) == 0 && start("--repair") == 0 && all(root) == after);
#endif

    const auto refused = [&](const std::string& what, Entry bad, bool alone = false) {
        std::vector<Entry> entries = good;
        if (alone) entries.erase(entries.begin() + 1);
        else entries.push_back(std::move(bad));
        prepare(entries);
        check(what + " is refused", start("--swap") == 5);
        wipe(place(p));
        check(what + " changes nothing", all(root) == before && !fs::exists(g_work / "out.txt") && !fs::exists(root.parent_path() / "out.txt"));
    };
    refused("a path with ..", {top + "../out.txt", "x"});
    refused("a path out of the folder", {"../out.txt", "x"});
    refused("a full path", {(g_work / "out.txt").generic_string(), "x"});
    refused("another folder", {"other/out.txt", "x"});
    refused("a file in a folder", {top + "portable/data/save.txt", "x"});
    refused("a backslash", {top + "..\\out.txt", "x"});
    refused("a drive", {top + "C:out.txt", "x"});
    refused("a link", {top + "link", "../out.txt", AE_IFLNK});
    refused("a file twice", {top + "added.txt", "x"});
    refused("an archive without the program", {}, true);
    prepare(good);
    fs::resize_file(download(p), fs::file_size(download(p)) / 2);
    check("half an archive is refused", start("--swap") == 5);

    prepare(good);
    fs::remove(root / "ffmpeg-source.txt");
    fs::create_directory(root / "ffmpeg-source.txt");
    check("a folder in the way", start("--swap") == kRefused && fs::is_directory(root / "ffmpeg-source.txt") && read(program) == g_self);

    prepare(good);
    check("held by another copy: ready", take(p));
    check("held by another copy: refused", start("--swap") == 4);
    leave(p);
    check("free again", start("--swap") == 0);
}

void images() {
#ifdef __linux__
    const fs::path root = g_work / "Ж ü 日本 image", image = root / "paintsplash-linux-x86_64-v0.7.0.AppImage";
    const Program p{Kind::Image, image};
    std::string next = "\x7F" "ELF    AI\x02";
    next += "NEW";
    for (const int mode : {0755, 0700, 0644}) {
        wipe(root);
        write(image, g_self);
        fs::permissions(image, (fs::perms)mode);
        write(download(p), next);
        const Update u{kPackage, kOldVersion, kNewVersion};
        check("image taken", can_replace(p) && take(p) && unpack(p, u) == Unpacked::Done && swap(p, u));
        leave(p);
        check("image replaced", read(image) == next && fs::status(image).permissions() == (fs::perms)(mode | 0100));
        Program again = p;
        repair(again, kPackage, kNewVersion);
        check("image: nothing is left over", !fs::exists(place(p)));
    }
    write(download(p), "<html>");
    check("no image is refused", unpack(p, {}) == Unpacked::Damaged && read(image) == next);
#endif
}

#endif

}  // namespace

int main(int argc, char** argv) {
    if (argc > 3) return child(argc, argv);
    if (argc != 2) return 2;
    g_work = fs::absolute(argv[1]);
    g_self = read(platform::program_file());
    wipe(g_work);
#ifdef __APPLE__
    bundles();
#else
    folders_replaced();
    images();
#endif
    wipe(g_work);
    printf("%d checks, %d failed\n", g_done, g_failed);
    return g_failed != 0;
}
