// Host OS services that differ between macOS and Android (Linux).
#pragma once
#include <pthread.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <string>
#include <vector>

namespace platform {

inline const bool g_always_detailed_log = getenv("PAINTSPLASH_PERF_LOG") != nullptr;
inline std::atomic<bool> g_detailed_log{g_always_detailed_log};
inline bool detailed_log() { return g_detailed_log.load(std::memory_order_relaxed); }
inline void set_detailed_log(bool on) { g_detailed_log = on || g_always_detailed_log; }

// name of the calling thread, as shown by debuggers and profilers (truncated to 15 characters on Linux)
void set_thread_name(const char* name);
void set_thread_high_priority();
void set_critical_priority();
void set_record_priority();
void set_normal_priority();
void prefer_big_cores();
int thread_id();
void set_background_priority(int thread, bool background);
void set_game_priority();
void set_audio_priority();
class LowPriority {
public:
    LowPriority();
    ~LowPriority() { end(); }
    LowPriority(const LowPriority&) = delete;
    LowPriority& operator=(const LowPriority&) = delete;
    void end();

private:
    int before_ = 0;
    bool lowered_ = false;
};
// once per frame of the game (render thread): reports the frame's CPU work of the game, render and present
// threads to Android's performance hint session (no-op elsewhere)
void perf_hint_frame();
// CPU time consumed by a thread so far, in microseconds (0 if unavailable)
uint64_t thread_cpu_us(pthread_t t);

// reserve `size` bytes of zero-filled read/write memory at exactly `addr`; false if that range is taken
bool map_fixed(void* addr, size_t size);
void no_access(void* addr, size_t size);
bool guard(void* addr, size_t size);
void trim_heap();
void give_back(void* addr, size_t size);
#ifdef _WIN32
void touch(const void* addr, size_t size);
bool ever_touched(const void* addr, size_t size);
void image_id(uint8_t out[16]);
void on_fault(void (*report)(int signal, void* address, uintptr_t pc));
void* share_memory(size_t size, std::string& name);
void* shared_memory(const std::string& name);
void end_shared_memory(void* memory, const std::string& name);
int start_child(const std::vector<std::string>& arguments, const std::string& memory);
uint64_t free_space(const std::string& folder);
std::string local_folder();
std::string font_folder();
#else
inline void touch(const void*, size_t) {}
#endif
#if defined(_WIN32) || defined(__APPLE__)
uint64_t child_memory(int process);
double child_seconds(int process);
uint64_t available_memory();
uint64_t total_memory();
#endif
#ifdef __APPLE__
bool memory_short();
#endif

// write a line to the platform log (stderr; Android: logcat as well)
void log_line(const char* line);

// the process's memory mappings (and the system's limit), threads and memory, as one line into buf;
// async-signal-safe (reads /proc with plain syscalls). Issue #30: a GPU driver failed to mprotect a
// new thread's stack with "out of memory", which may be the mapping limit rather than RAM.
int process_numbers(char* buf, int size);

// print a host backtrace of the calling thread to stderr (async-signal-safe enough for the crash handler)
void print_backtrace(int fd = -1);  // also into fd (a crash log) when >= 0

#ifndef __ANDROID__
int start_again(char** argv, const std::function<void(bool)>& wait);
void shown_again();
bool lock_file(const std::string& path, bool must = true);
void unlock_file(const std::string& path = "");
std::string program_file();
void use_program(const std::string& file);

constexpr const char* kLogGoesOn = "PAINTSPLASH_LOG_GOES_ON";  // set by start_again: the next start belongs to the same session
inline bool (*log_copy)(const char* line) = nullptr;            // gets every line too. true: stderr need not have it
bool take_stderr(int fd);                                      // stderr goes to this file if it leads nowhere or there already; else false
#endif

}  // namespace platform
