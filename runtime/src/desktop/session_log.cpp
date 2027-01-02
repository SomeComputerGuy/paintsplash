#include "session_log.h"

#include <fcntl.h>
#include <unistd.h>

#include <cstdlib>
#include <ctime>
#include <fstream>
#include <iterator>
#include <mutex>
#include <string>

#include "../build_info.h"
#include "../platform.h"

namespace desktop::session_log {
namespace {

namespace fs = std::filesystem;

constexpr size_t kMost = 8 << 20, kFirst = 1 << 20, kLast = 4 << 20;
constexpr size_t kGame = 4 << 10;  // a log with less is from a start that did not get to the game, and not worth the one before

fs::path g_folder;
std::mutex g_mutex;
int g_file = -1;
bool g_only = false;

std::string time_now(const char* format) {
    const time_t now = time(nullptr);
    struct tm t;
    char out[32];
    localtime_r(&now, &t);
    return {out, strftime(out, sizeof out, format, &t)};
}

bool put(const std::string& text) { return ::write(g_file, text.data(), (unsigned)text.size()) == (ssize_t)text.size(); }

// The start says what runs and with which settings, the end is what the player reports
bool shorten() {
    std::ifstream in(now(), std::ios::binary);
    const std::string all{std::istreambuf_iterator<char>(in), {}};
    if (all.size() < kFirst + kLast) return false;
    const size_t first = all.find('\n', kFirst), last = all.find('\n', all.size() - kLast);
    if (first == all.npos || last == all.npos || ftruncate(g_file, (off_t)first + 1) != 0) return false;
    return put("[log] " + std::to_string((last - first) >> 10) + " KB left out here\n" + all.substr(last + 1));
}

bool write(const char* line) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_file < 0) return false;
    put(time_now("%H:%M:%S ") + line + "\n");
    // the size of the file, because what drivers write to stderr can be in it too
    if (lseek(g_file, 0, SEEK_END) > (off_t)kMost && !shorten()) {
        ::close(g_file);
        g_file = -1;
    }
    return g_only;
}

}  // namespace

void open(const fs::path& folder, bool goes_on) {
    g_folder = folder;
    goes_on |= getenv(platform::kLogGoesOn) != nullptr;
    unsetenv(platform::kLogGoesOn);
    std::error_code e;
    fs::create_directories(folder, e);
    if (!goes_on && fs::file_size(now(), e) > kGame && !e) fs::rename(now(), before(), e);
    g_file = ::open(now().string().c_str(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    if (g_file < 0) return void(g_folder.clear());
    g_only = platform::take_stderr(g_file);
    platform::log_copy = write;
    platform::log_line(("[log] Paint Splash " + std::string(build::version()) + " (" + build::commit() + ") started on " + time_now("%Y-%m-%d")).c_str());
}

fs::path now() { return g_folder.empty() ? fs::path() : g_folder / "log.txt"; }
fs::path before() { return g_folder.empty() ? fs::path() : g_folder / "log-before.txt"; }

}  // namespace desktop::session_log
