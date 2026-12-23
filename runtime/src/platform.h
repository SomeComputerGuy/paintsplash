// Host OS services that differ between macOS and Android (Linux).
#pragma once
#include <pthread.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

namespace platform {

// name of the calling thread, as shown by debuggers and profilers (truncated to 15 characters on Linux)
void set_thread_name(const char* name);
void set_thread_high_priority();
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
bool lock_file(const std::string& path);
void unlock_file();
#endif

}  // namespace platform
