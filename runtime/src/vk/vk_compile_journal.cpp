// SPDX-License-Identifier: MPL-2.0
#include "vk_compile_journal.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <filesystem>
#include <mutex>
#include <shared_mutex>
#include <unistd.h>
#include <unordered_set>

#include "runtime.h"

namespace gfx::compile_journal {
namespace {
struct Entry {
    uint32_t type, crashed;
    uint64_t id;
};
static_assert(sizeof(Entry) == 16);
inline void put_slot(int fd, const Entry& e, int slot) { (void)!pwrite(fd, &e, sizeof e, off_t(slot) * off_t(sizeof e)); }
constexpr int kSlots = 256;
std::atomic<int> g_fd{-1};
std::atomic<int> g_next{0};
thread_local int t_slot = -1;
thread_local Entry t_entry{};
constexpr uint32_t kGuessed = 0x100;                     // in Entry::type
thread_local bool t_guessed = false;
std::atomic<bool> g_guessed_crashed{false};
std::shared_mutex g_mutex;
std::unordered_set<uint64_t> g_bad;
std::atomic<bool> g_any{false};
uint64_t key_of(uint32_t type, uint64_t id) { return id ^ uint64_t(type) * 0x9E3779B97F4A7C15ull; }
const char* name(uint32_t type) {
    type &= ~kGuessed;
    return type == kModule ? "shader module" : type == kGlslang ? "shader translation (glslang)" : type == kTranslation ? "shader translation" : "pipeline";
}
}
bool guessed_crashed() { return g_guessed_crashed.load(std::memory_order_acquire); }
Guessed::Guessed(bool on) : before_(t_guessed) { t_guessed = on; }
Guessed::~Guessed() { t_guessed = before_; }

static std::string read_text(const std::string& path) {
    char b[512];
    size_t n = 0;
    if (FILE* f = fopen(path.c_str(), "rb")) {
        n = fread(b, 1, sizeof b, f);
        fclose(f);
    }
    return std::string(b, n);
}
static void write_text(const std::string& path, const std::string& text) {
    if (FILE* f = fopen(path.c_str(), "wb")) {
        fwrite(text.data(), 1, text.size(), f);
        fclose(f);
    }
}
size_t open(const std::string& dir, const std::string& key, const std::string& driver) {
    if (g_fd.load() >= 0) return g_bad.size();
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    const std::string cur = dir + "/compiling.bin", failed = dir + "/compile_failed.bin", keyPath = dir + "/compile_failed.key", guessPath = dir + "/prepare_failed.key";
    {
        if (read_text(keyPath) != key) {
            if (remove(failed.c_str()) == 0)
                LOG("[vulkan] compile journal: another GPU, driver or build: the shaders and pipelines left out are tried again");
            write_text(keyPath, key);
        }
    }
    if (FILE* f = fopen(cur.c_str(), "rb")) {
        Entry e;
        FILE* out = nullptr;
        while (fread(&e, sizeof e, 1, f) == 1) {
            if (!e.crashed || !e.type) continue;
            if (e.type == (kModule | kGuessed) || e.type == (kPipeline | kGuessed)) write_text(guessPath, driver);
            e.type &= ~kGuessed;
            if (!out) out = fopen(failed.c_str(), "ab");
            if (out) fwrite(&e, sizeof e, 1, out);
            LOG("[vulkan] compile journal: the last run crashed while compiling %s %016llx: it is left out from now on",
                name(e.type), (unsigned long long)e.id);
        }
        if (out) fclose(out);
        fclose(f);
    }
    g_guessed_crashed.store(read_text(guessPath) == driver, std::memory_order_release);
    size_t count = 0;
    {
        std::unique_lock lock(g_mutex);
        g_bad.clear();
        if (FILE* f = fopen(failed.c_str(), "rb")) {
            Entry e;
            while (fread(&e, sizeof e, 1, f) == 1)
                if (e.type) g_bad.insert(key_of(e.type, e.id));
            fclose(f);
        }
        count = g_bad.size();
        g_any.store(count > 0, std::memory_order_release);
    }
    if (count) LOG("[vulkan] compile journal: %zu shaders / pipelines left out (they crashed while compiling)", count);
    g_fd.store(::open(cur.c_str(), O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC, 0644));
    return count;
}

bool left_out(Type type, uint64_t id) {
    if (!g_any.load(std::memory_order_acquire)) return false;
    std::shared_lock lock(g_mutex);
    return g_bad.count(key_of(type, id)) != 0;
}

void begin(Type type, uint64_t id) {
    const int fd = g_fd.load(std::memory_order_relaxed);
    if (fd < 0) return;
    if (t_slot < 0) t_slot = g_next.fetch_add(1);
    if (t_slot >= kSlots) return;
    t_entry = {type | (t_guessed ? kGuessed : 0), 0, id};
    put_slot(fd, t_entry, t_slot);
}

void end() {
    const int fd = g_fd.load(std::memory_order_relaxed);
    if (fd < 0 || t_slot < 0 || t_slot >= kSlots || !t_entry.type) return;
    t_entry = {};
    put_slot(fd, t_entry, t_slot);
}

}

extern "C" int paintsplash_compile_journal_on_crash(char* out, size_t size) {
    using namespace gfx::compile_journal;
    const int fd = g_fd.load(std::memory_order_relaxed);
    if (fd < 0 || t_slot < 0 || t_slot >= kSlots || !t_entry.type) return 0;
    Entry e = t_entry;
    e.crashed = 1;
    put_slot(fd, e, t_slot);
    return snprintf(out, size, "  while the GPU driver made %s %016llx\n", name(e.type), (unsigned long long)e.id);
}
