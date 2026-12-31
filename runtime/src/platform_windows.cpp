#include <windows.h>

#include <avrt.h>
#include <psapi.h>
#include <winternl.h>

#include <dlfcn.h>
#include <pthread.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include "crash_info.h"
#include "platform.h"
#include "runtime.h"

#ifdef __aarch64__
#define PC_OF(c) (c).Pc
#else
#define PC_OF(c) (c).Rip
#endif

namespace {

std::wstring wide(const char* s, int n = -1) {
    std::wstring out(MultiByteToWideChar(CP_UTF8, 0, s, n, nullptr, 0), 0);
    MultiByteToWideChar(CP_UTF8, 0, s, n, out.data(), (int)out.size());
    if (n < 0 && !out.empty()) out.pop_back();
    return out;
}

std::string narrow(const wchar_t* s) {
    std::string out(WideCharToMultiByte(CP_UTF8, 0, s, -1, nullptr, 0, nullptr, nullptr), 0);
    WideCharToMultiByte(CP_UTF8, 0, s, -1, out.data(), (int)out.size(), nullptr, nullptr);
    if (!out.empty()) out.pop_back();
    return out;
}

int error_number(DWORD e) {
    switch (e) {
    case ERROR_FILE_NOT_FOUND: case ERROR_PATH_NOT_FOUND: case ERROR_INVALID_NAME: case ERROR_BAD_NETPATH: return ENOENT;
    case ERROR_ALREADY_EXISTS: case ERROR_FILE_EXISTS: return EEXIST;
    case ERROR_DISK_FULL: case ERROR_HANDLE_DISK_FULL: return ENOSPC;
    case ERROR_NOT_ENOUGH_MEMORY: case ERROR_COMMITMENT_LIMIT: return ENOMEM;
    case ERROR_INVALID_HANDLE: return EBADF;
    default: return EACCES;
    }
}

int failed(DWORD e = GetLastError()) {
    errno = error_number(e);
    return -1;
}

template <class Try>
DWORD until_free(bool denied_too, Try attempt) {
    constexpr DWORD kPatience = 2000;
    for (DWORD waited = 0, pause = 5;; pause = std::min<DWORD>(pause * 2, 100)) {
        const DWORD e = attempt();
        if ((e != ERROR_SHARING_VIOLATION && !(denied_too && e == ERROR_ACCESS_DENIED)) || waited >= kPatience) return e;
        Sleep(pause);
        waited += pause;
    }
}

uint64_t ticks(FILETIME t) { return (uint64_t)t.dwHighDateTime << 32 | t.dwLowDateTime; }

constexpr size_t kPage = 4096, kStep = 1 << 20;
std::atomic<uintptr_t> g_window{0}, g_window_end{0};
std::pair<uintptr_t, uintptr_t> g_guards[4];
std::atomic<int> g_guard_count{0};

bool commit(uintptr_t at) {
    const uintptr_t from = g_window, to = g_window_end;
    if (at < from || at >= to) return false;
    uintptr_t lo = std::max(at & ~(kStep - 1), from), hi = std::min((at & ~(kStep - 1)) + kStep, to);
    for (int i = 0; i < g_guard_count; i++) {
        const auto [a, b] = g_guards[i];
        if (at >= a && at < b) return false;
        if (b <= at) lo = std::max(lo, b);
        if (a > at) hi = std::min(hi, a);
    }
    return VirtualAlloc((void*)lo, hi - lo, MEM_COMMIT, PAGE_READWRITE) != nullptr;
}

LONG CALLBACK first_touch(EXCEPTION_POINTERS* e) {
    const EXCEPTION_RECORD& r = *e->ExceptionRecord;
    if (r.ExceptionCode != EXCEPTION_ACCESS_VIOLATION || r.NumberParameters < 2 || r.ExceptionInformation[0] > 1) return EXCEPTION_CONTINUE_SEARCH;
    const DWORD last = GetLastError();
    const bool done = commit(r.ExceptionInformation[1]);
    SetLastError(last);
    return done ? EXCEPTION_CONTINUE_EXECUTION : EXCEPTION_CONTINUE_SEARCH;
}

}  // namespace

int setenv(const char* name, const char* value, int overwrite) {
    if (!overwrite && getenv(name)) return 0;
    return _putenv_s(name, value) == 0 ? 0 : -1;
}
int unsetenv(const char* name) { return _putenv_s(name, "") == 0 ? 0 : -1; }

int fsync(int fd) {
    const HANDLE h = (HANDLE)_get_osfhandle(fd);
    if (FlushFileBuffers(h)) return 0;
    const DWORD e = GetLastError();
    const HANDLE writes = e == ERROR_ACCESS_DENIED ? ReOpenFile(h, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, 0) : INVALID_HANDLE_VALUE;
    if (writes == INVALID_HANDLE_VALUE) return failed(e);
    const bool done = FlushFileBuffers(writes);
    const DWORD again = GetLastError();
    CloseHandle(writes);
    return done ? 0 : failed(again);
}

namespace {
std::mutex g_flush_m;
std::condition_variable g_flushed;
int g_flushing = 0;
}  // namespace

void fsync_later(int fd) {
    constexpr int kMost = 64;
    HANDLE copy = nullptr;
    if (!DuplicateHandle(GetCurrentProcess(), (HANDLE)_get_osfhandle(fd), GetCurrentProcess(), &copy, 0, FALSE, DUPLICATE_SAME_ACCESS)) return;
    const auto flush = [](PTP_CALLBACK_INSTANCE, void* file) {
        FlushFileBuffers((HANDLE)file);
        CloseHandle((HANDLE)file);
        std::lock_guard<std::mutex> lk(g_flush_m);
        g_flushing--;
        g_flushed.notify_all();
    };
    {
        std::unique_lock<std::mutex> lk(g_flush_m);
        g_flushed.wait(lk, [] { return g_flushing < kMost; });
        g_flushing++;
    }
    if (!TrySubmitThreadpoolCallback(flush, copy, nullptr)) flush(nullptr, copy);
}

void sync() {
    std::unique_lock<std::mutex> lk(g_flush_m);
    g_flushed.wait(lk, [] { return g_flushing == 0; });
}

ssize_t pread(int fd, void* out, size_t n, off_t at) {
    platform::touch(out, n);
    OVERLAPPED o{};
    o.Offset = (DWORD)at;
    o.OffsetHigh = (DWORD)((uint64_t)at >> 32);
    DWORD done = 0;
    if (ReadFile((HANDLE)_get_osfhandle(fd), out, (DWORD)std::min<size_t>(n, 1u << 30), &done, &o)) return done;
    return GetLastError() == ERROR_HANDLE_EOF ? 0 : failed();
}

ssize_t pwrite(int fd, const void* in, size_t n, off_t at) {
    platform::touch(in, n);
    OVERLAPPED o{};
    o.Offset = (DWORD)at;
    o.OffsetHigh = (DWORD)((uint64_t)at >> 32);
    DWORD done = 0;
    return WriteFile((HANDLE)_get_osfhandle(fd), in, (DWORD)std::min<size_t>(n, 1u << 30), &done, &o) ? (ssize_t)done : failed();
}

static bool writable(int fd) {
    struct { ACCESS_MASK access; } info{};
    IO_STATUS_BLOCK status;
    constexpr auto kAccess = (FILE_INFORMATION_CLASS)8;
    static const auto query = (decltype(&NtQueryInformationFile))GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationFile");
    return !query || query((HANDLE)_get_osfhandle(fd), &status, &info, sizeof info, kAccess) != 0 || (info.access & (FILE_WRITE_DATA | FILE_APPEND_DATA));
}

int mkdir(const char* path, int) {
    if (_mkdir(path) == 0) return 0;
    const DWORD now = GetFileAttributesW(wide(path).c_str());
    if (now != INVALID_FILE_ATTRIBUTES && (now & FILE_ATTRIBUTE_DIRECTORY)) errno = EEXIST;
    return -1;
}

int fcntl(int fd, int) { return writable(fd) ? O_RDWR : O_RDONLY; }

long sysconf(int name) { return name == _SC_PAGESIZE ? 4096 : (long)(platform::total_memory() / 4096); }

struct mallinfo mallinfo() {
    PROCESS_MEMORY_COUNTERS_EX m{};
    m.cb = sizeof m;
    GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&m, sizeof m);
    return {m.PrivateUsage};
}

extern "C" {

int __wrap_open(const char* path, int flags, ...) {
    if (flags & O_DIRECTORY) {
        errno = EISDIR;
        return -1;
    }
    const int kind = flags & (O_RDONLY | O_WRONLY | O_RDWR);
    const DWORD access = kind == O_RDONLY ? GENERIC_READ : kind == O_WRONLY ? GENERIC_WRITE : GENERIC_READ | GENERIC_WRITE;
    const DWORD how = (flags & O_CREAT) ? (flags & O_EXCL) ? CREATE_NEW : (flags & O_TRUNC) ? CREATE_ALWAYS : OPEN_ALWAYS : (flags & O_TRUNC) ? TRUNCATE_EXISTING : OPEN_EXISTING;
    SECURITY_ATTRIBUTES inherit{sizeof inherit, nullptr, FALSE};
    HANDLE h = INVALID_HANDLE_VALUE;
    const DWORD e = until_free(false, [&, name = wide(path)] {
        h = CreateFileW(name.c_str(), access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, &inherit, how, FILE_ATTRIBUTE_NORMAL, nullptr);
        return h == INVALID_HANDLE_VALUE ? GetLastError() : 0;
    });
    if (e) return failed(e);
    const int fd = _open_osfhandle((intptr_t)h, (flags & (O_APPEND | O_RDONLY)) | _O_BINARY | _O_NOINHERIT);
    if (fd < 0) CloseHandle(h);
    return fd;
}

FILE* __wrap_fopen(const char* path, const char* mode) {
    const bool plus = strchr(mode, '+') != nullptr;
    const int flags = (plus ? O_RDWR : *mode == 'r' ? O_RDONLY : O_WRONLY) | (*mode == 'w' ? O_CREAT | O_TRUNC : *mode == 'a' ? O_CREAT | O_APPEND : 0);
    const int fd = __wrap_open(path, flags);
    if (fd < 0) return nullptr;
    const char kind[] = {*mode, 'b', plus ? '+' : '\0', '\0'};
    FILE* f = _fdopen(fd, kind);
    if (!f) _close(fd);
    return f;
}

static DWORD rename_once(const std::wstring& from, const std::wstring& to) {
    const HANDLE h = CreateFileW(from.c_str(), DELETE | SYNCHRONIZE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (h == INVALID_HANDLE_VALUE) return GetLastError();
    wchar_t full[32768];
    const DWORD n = GetFullPathNameW(to.c_str(), 32768, full, nullptr);
    std::vector<char> room(sizeof(FILE_RENAME_INFO) + (n + 1) * sizeof(wchar_t));
    auto* info = (FILE_RENAME_INFO*)room.data();
    constexpr DWORD kReplace = 1, kPosix = 2;
    info->Flags = kReplace | kPosix;
    info->FileNameLength = n * sizeof(wchar_t);
    memcpy(info->FileName, full, (n + 1) * sizeof(wchar_t));
    const bool done = n && SetFileInformationByHandle(h, (FILE_INFO_BY_HANDLE_CLASS)22, info, (DWORD)room.size());
    CloseHandle(h);
    return done || MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) ? 0 : GetLastError();
}

int __wrap_rename(const char* from, const char* to) {
    const std::wstring a = wide(from), b = wide(to);
    // elsewhere a "read-only" file can be replaced too (the flag for it is refused before Windows 10 1809)
    if (const DWORD now = GetFileAttributesW(b.c_str()); now != INVALID_FILE_ATTRIBUTES && (now & FILE_ATTRIBUTE_READONLY)) SetFileAttributesW(b.c_str(), now & ~FILE_ATTRIBUTE_READONLY);
    const DWORD e = until_free(true, [&] { return rename_once(a, b); });
    return e ? failed(e) : 0;
}

void __real__ZNSt3__14__fs10filesystem8__renameERKNS1_4pathES4_PNS_10error_codeE(const std::filesystem::path& from, const std::filesystem::path& to, std::error_code* error);

void __wrap__ZNSt3__14__fs10filesystem8__renameERKNS1_4pathES4_PNS_10error_codeE(const std::filesystem::path& from, const std::filesystem::path& to, std::error_code* error) {
    std::error_code e;
    until_free(true, [&] {
        e.clear();
        __real__ZNSt3__14__fs10filesystem8__renameERKNS1_4pathES4_PNS_10error_codeE(from, to, &e);
        return e == std::errc::permission_denied ? ERROR_ACCESS_DENIED : ERROR_SUCCESS;
    });
    if (error) *error = e;
    else if (e) throw std::filesystem::filesystem_error("rename", from, to, e);
}

int __real__ZNSt3__126__libcpp_condvar_timedwaitEPPvS1_P8timespec(void** condition, void** mutex, timespec* until);

int __wrap__ZNSt3__126__libcpp_condvar_timedwaitEPPvS1_P8timespec(void** condition, void** mutex, timespec* until) {
    using namespace std::chrono;
    const auto left = seconds(until->tv_sec) + nanoseconds(until->tv_nsec) - duration_cast<nanoseconds>(system_clock::now().time_since_epoch());
    if (left >= milliseconds(1) || left <= nanoseconds(0)) return __real__ZNSt3__126__libcpp_condvar_timedwaitEPPvS1_P8timespec(condition, mutex, until);
    ReleaseSRWLockExclusive((SRWLOCK*)mutex);
    std::this_thread::sleep_for(left);
    AcquireSRWLockExclusive((SRWLOCK*)mutex);
    return ETIMEDOUT;
}

void __wrap__ZNSt3__111this_thread9sleep_forERKNS_6chrono8durationIxNS_5ratioILx1ELx1000000000EEEEE(const std::chrono::nanoseconds& time) {
    if (time.count() <= 0) return;
    struct Timer {
        HANDLE h = CreateWaitableTimerExW(nullptr, nullptr, 2, TIMER_ALL_ACCESS);
        ~Timer() { if (h) CloseHandle(h); }
    };
    thread_local Timer timer;
    LARGE_INTEGER due;
    due.QuadPart = -std::max<int64_t>(1, time.count() / 100);
    if (timer.h && SetWaitableTimer(timer.h, &due, 0, nullptr, nullptr, FALSE)) WaitForSingleObject(timer.h, INFINITE);
    else Sleep((DWORD)std::min<int64_t>((time.count() + 999999) / 1000000, INFINITE - 1));
}

}

void* dlopen(const char* file, int) { return file ? (void*)LoadLibraryW(wide(file).c_str()) : (void*)GetModuleHandleW(nullptr); }
void* dlsym(void* library, const char* name) { return (void*)GetProcAddress((HMODULE)library, name); }
int dladdr(const void* address, Dl_info* info) {
    static thread_local char name[512];
    HMODULE m = nullptr;
    wchar_t path[MAX_PATH];
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)address, &m) || !m) return 0;
    if (!GetModuleFileNameW(m, path, MAX_PATH)) return 0;
    const wchar_t* file = wcsrchr(path, L'\\');
    WideCharToMultiByte(CP_UTF8, 0, file ? file + 1 : path, -1, name, sizeof name, nullptr, nullptr);
    *info = {name, m, nullptr, nullptr};
    return 1;
}

void* mmap(void*, size_t size, int, int, int fd, off_t offset) {
    const HANDLE map = CreateFileMappingW((HANDLE)_get_osfhandle(fd), nullptr, PAGE_READONLY, 0, 0, nullptr);
    if (!map) return MAP_FAILED;
    void* p = MapViewOfFile(map, FILE_MAP_READ, (DWORD)((uint64_t)offset >> 32), (DWORD)offset, size);
    CloseHandle(map);
    return p ? p : MAP_FAILED;
}
int munmap(void* address, size_t) { return UnmapViewOfFile(address) ? 0 : failed(); }

namespace {
std::mutex g_children_m;
std::unordered_map<pid_t, HANDLE> g_children;
constexpr UINT kKilled = 0x1000 | SIGKILL;

HANDLE child(pid_t process) {
    std::lock_guard<std::mutex> lk(g_children_m);
    const auto it = g_children.find(process);
    return it == g_children.end() ? nullptr : it->second;
}

std::wstring quoted(const std::string& argument) {
    std::wstring out = L"\"";
    size_t slashes = 0;
    for (const wchar_t c : wide(argument.c_str())) {
        if (c == L'"') out.append(slashes + 1, L'\\');
        slashes = c == L'\\' ? slashes + 1 : 0;
        out += c;
    }
    out.append(slashes, L'\\');
    return out + L"\"";
}

std::string g_program;

HANDLE start(const std::vector<std::string>& arguments, std::vector<HANDLE> handles, HANDLE job, pid_t* process) {
    const std::wstring exe = wide((g_program.empty() ? platform::program_file() : g_program).c_str());
    std::wstring line = L"\"" + exe + L"\"";
    for (const std::string& a : arguments) line += L" " + quoted(a);
    STARTUPINFOEXW info{};
    info.StartupInfo.cb = sizeof info;
    for (DWORD which : {STD_INPUT_HANDLE, STD_OUTPUT_HANDLE, STD_ERROR_HANDLE}) {
        HANDLE own = which == STD_INPUT_HANDLE ? GetStdHandle(which) : (HANDLE)_get_osfhandle(which == STD_OUTPUT_HANDLE ? 1 : 2), copy = nullptr;
        if (own == INVALID_HANDLE_VALUE || !own || !DuplicateHandle(GetCurrentProcess(), own, GetCurrentProcess(), &copy, 0, TRUE, DUPLICATE_SAME_ACCESS)) copy = nullptr;
        (which == STD_INPUT_HANDLE ? info.StartupInfo.hStdInput : which == STD_OUTPUT_HANDLE ? info.StartupInfo.hStdOutput : info.StartupInfo.hStdError) = copy;
        if (copy) handles.push_back(copy);
    }
    const size_t copies = handles.size();
    info.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    std::vector<char> room(size);
    info.lpAttributeList = (LPPROC_THREAD_ATTRIBUTE_LIST)room.data();
    InitializeProcThreadAttributeList(info.lpAttributeList, 1, 0, &size);
    if (copies) UpdateProcThreadAttribute(info.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles.data(), copies * sizeof(HANDLE), nullptr, nullptr);
    PROCESS_INFORMATION made{};
    const BOOL ok = CreateProcessW(exe.c_str(), line.data(), nullptr, nullptr, copies != 0, EXTENDED_STARTUPINFO_PRESENT | CREATE_SUSPENDED | CREATE_NO_WINDOW, nullptr, nullptr, &info.StartupInfo, &made);
    DeleteProcThreadAttributeList(info.lpAttributeList);
    for (HANDLE h : {info.StartupInfo.hStdInput, info.StartupInfo.hStdOutput, info.StartupInfo.hStdError})
        if (h) CloseHandle(h);
    if (!ok) return nullptr;
    if (job && !AssignProcessToJobObject(job, made.hProcess)) {
        TerminateProcess(made.hProcess, 1);
        CloseHandle(made.hThread);
        CloseHandle(made.hProcess);
        return nullptr;
    }
    AllowSetForegroundWindow(made.dwProcessId);
    ResumeThread(made.hThread);
    CloseHandle(made.hThread);
    if (process) *process = (pid_t)made.dwProcessId;
    return made.hProcess;
}
}  // namespace

std::string platform::program_file() {
    wchar_t own[32768];
    const DWORD n = GetModuleFileNameW(nullptr, own, 32768);
    return n && n < 32768 ? narrow(own).c_str() : "";
}

void platform::use_program(const std::string& file) { g_program = file; }

pid_t waitpid(pid_t process, int* status, int flags) {
    const HANDLE h = child(process);
    if (!h) {
        errno = ECHILD;
        return -1;
    }
    if (WaitForSingleObject(h, flags & WNOHANG ? 0 : INFINITE) == WAIT_TIMEOUT) return 0;
    DWORD code = 0;
    GetExitCodeProcess(h, &code);
    CloseHandle(h);
    std::lock_guard<std::mutex> lk(g_children_m);
    g_children.erase(process);
    if (code >= 0x1000 && code != kKilled) LOG("[process] a process ended with code %08lX", code);
    if (status) *status = code < 0x1000 ? (int)code & 0xFF : 0x10000 | (code == kKilled ? SIGKILL : code == STATUS_NO_MEMORY ? SIGABRT : SIGSEGV);
    return process;
}

int kill(pid_t process, int) {
    const HANDLE h = child(process);
    return h && TerminateProcess(h, kKilled) ? 0 : -1;
}

namespace platform {

void set_thread_name(const char* name) {
    char n[16];
    snprintf(n, sizeof n, "%s", name);
    pthread_setname_np(pthread_self(), n);
    SetThreadDescription(GetCurrentThread(), wide(name).c_str());
    ULONG room = 64 << 10;
    SetThreadStackGuarantee(&room);
}

void perf_hint_frame() {}

namespace {
bool may_change() {
    static const bool may = getenv("PAINTSPLASH_NO_QOS") == nullptr;
    return may;
}
void set_priority(int priority) {
    if (may_change()) SetThreadPriority(GetCurrentThread(), priority);
}
void full_speed(HANDLE thread) {
    THREAD_POWER_THROTTLING_STATE state{THREAD_POWER_THROTTLING_CURRENT_VERSION, THREAD_POWER_THROTTLING_EXECUTION_SPEED, 0};
    SetThreadInformation(thread, ThreadPowerThrottling, &state, sizeof state);
}
}  // namespace

void prefer_big_cores() {
    if (may_change()) full_speed(GetCurrentThread());
}
void set_thread_high_priority() {
    set_priority(THREAD_PRIORITY_ABOVE_NORMAL);
    prefer_big_cores();
}
void set_critical_priority() { set_thread_high_priority(); }
void set_record_priority() { set_priority(THREAD_PRIORITY_NORMAL); }
void set_normal_priority() { set_priority(THREAD_PRIORITY_NORMAL); }
int thread_id() { return (int)GetCurrentThreadId(); }
void set_background_priority(int thread, bool background) {
    if (!may_change()) return;
    if (const HANDLE h = OpenThread(THREAD_SET_INFORMATION, FALSE, (DWORD)thread)) {
        SetThreadPriority(h, background ? THREAD_PRIORITY_BELOW_NORMAL : THREAD_PRIORITY_ABOVE_NORMAL);
        CloseHandle(h);
    }
}
void set_game_priority() { set_priority(THREAD_PRIORITY_ABOVE_NORMAL); }
void set_audio_priority() {
    DWORD task = 0;
    if (may_change() && !AvSetMmThreadCharacteristicsW(L"Audio", &task)) set_priority(THREAD_PRIORITY_TIME_CRITICAL);
}
LowPriority::LowPriority() : before_(GetThreadPriority(GetCurrentThread())) {
    if (!may_change() || before_ == THREAD_PRIORITY_ERROR_RETURN || before_ <= THREAD_PRIORITY_BELOW_NORMAL) return;
    lowered_ = SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
}
void LowPriority::end() {
    if (std::exchange(lowered_, false)) SetThreadPriority(GetCurrentThread(), before_);
}

uint64_t thread_cpu_us(pthread_t t) {
    FILETIME made, ended, kernel, user;
    return GetThreadTimes((HANDLE)pthread_gethandle(t), &made, &ended, &kernel, &user) ? (ticks(kernel) + ticks(user)) / 10 : 0;
}

void trim_heap() {
    HEAP_OPTIMIZE_RESOURCES_INFORMATION all{HEAP_OPTIMIZE_RESOURCES_CURRENT_VERSION, 0};
    HeapSetInformation(nullptr, HeapOptimizeResources, &all, sizeof all);
    HeapCompact(GetProcessHeap(), 0);
}

bool map_fixed(void* addr, size_t size) {
    if (g_window || VirtualAlloc(addr, size, MEM_RESERVE, PAGE_READWRITE) != addr) return false;
    g_window_end = (uintptr_t)addr + size;
    g_window = (uintptr_t)addr;
    return AddVectoredExceptionHandler(1, first_touch) != nullptr;
}

bool guard(void* addr, size_t size) {
    const uintptr_t a = (uintptr_t)addr;
    if (a < g_window || a >= g_window_end) return VirtualAlloc(addr, size, MEM_RESERVE, PAGE_NOACCESS) == addr;
    const int n = g_guard_count;
    if (n == 4) return false;
    g_guards[n] = {a, a + size};
    g_guard_count = n + 1;
    return true;
}

namespace {
std::mutex g_touched_m;
uintptr_t g_touched = 0, g_touched_end = 0;

bool touched(uintptr_t at, uintptr_t& end) {
    std::lock_guard<std::mutex> lk(g_touched_m);
    if (at < g_touched || at >= g_touched_end) {
        MEMORY_BASIC_INFORMATION info;
        if (!VirtualQuery((void*)at, &info, sizeof info)) return end = UINTPTR_MAX, true;
        end = (uintptr_t)info.BaseAddress + info.RegionSize;
        if (info.State != MEM_COMMIT) return false;
        g_touched = at;
        g_touched_end = end;
    }
    end = g_touched_end;
    return true;
}
}  // namespace

void touch(const void* addr, size_t size) {
    const uintptr_t from = (uintptr_t)addr;
    if (from < g_window || from >= g_window_end) return;
    for (uintptr_t at = from, end; at < from + size;) {
        if (touched(at, end)) {
            at = end;
            continue;
        }
        if (!commit(at)) return;
        at = (at & ~(kStep - 1)) + kStep;
    }
}

bool ever_touched(const void* addr, size_t size) {
    uintptr_t end;
    return touched((uintptr_t)addr, end) || end < (uintptr_t)addr + size;
}

void no_access(void* addr, size_t size) { guard(addr, size); }

void give_back(void* addr, size_t size) {
    std::lock_guard<std::mutex> lk(g_touched_m);
    const uintptr_t from = (uintptr_t)addr;
    if (from < g_touched_end && from + size > g_touched) g_touched = std::min(from + size, g_touched_end);
    VirtualFree(addr, size, MEM_DECOMMIT);
}

void log_line(const char* line) {
    fputs(line, stderr);
    fputc('\n', stderr);
    fflush(stderr);
}

int process_numbers(char* buf, int size) {
    PROCESS_MEMORY_COUNTERS_EX m{};
    m.cb = sizeof m;
    GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&m, sizeof m);
    DWORD handles = 0;
    GetProcessHandleCount(GetCurrentProcess(), &handles);
    const int n = snprintf(buf, size, "%lu handles, RAM %llu MB, committed %llu MB, free RAM %llu MB of %llu MB", handles, (unsigned long long)m.WorkingSetSize >> 20,
                           (unsigned long long)m.PrivateUsage >> 20, (unsigned long long)available_memory() >> 20, (unsigned long long)total_memory() >> 20);
    return n < 0 ? 0 : std::min(n, size - 1);
}

void image_id(uint8_t out[16]) {
    const auto base = (const uint8_t*)GetModuleHandleW(nullptr);
    const auto* nt = (const IMAGE_NT_HEADERS64*)(base + ((const IMAGE_DOS_HEADER*)base)->e_lfanew);
    const IMAGE_DATA_DIRECTORY& d = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_DEBUG];
    const auto* entry = (const IMAGE_DEBUG_DIRECTORY*)(base + d.VirtualAddress);
    for (size_t i = 0; d.VirtualAddress && i < d.Size / sizeof *entry; i++)
        if (entry[i].Type == IMAGE_DEBUG_TYPE_CODEVIEW && entry[i].SizeOfData >= 20) return (void)memcpy(out, base + entry[i].AddressOfRawData + 4, 16);
    memcpy(out, &nt->FileHeader.TimeDateStamp, sizeof nt->FileHeader.TimeDateStamp);
}

namespace {
const CONTEXT* g_fault_context = nullptr;
DWORD g_fault_thread = 0;
void (*g_on_fault)(int, void*, uintptr_t) = nullptr;

int signal_of(DWORD code) {
    switch (code) {
    case EXCEPTION_ILLEGAL_INSTRUCTION: case EXCEPTION_PRIV_INSTRUCTION: return SIGILL;
    case EXCEPTION_INT_DIVIDE_BY_ZERO: case EXCEPTION_INT_OVERFLOW: case EXCEPTION_FLT_DIVIDE_BY_ZERO: case EXCEPTION_FLT_INVALID_OPERATION: return SIGFPE;
    default: return SIGSEGV;
    }
}

LONG WINAPI unhandled(EXCEPTION_POINTERS* e) {
    const EXCEPTION_RECORD& r = *e->ExceptionRecord;
    constexpr DWORD kCppThrow = 0x20474343;
    if (r.ExceptionCode == kCppThrow) return EXCEPTION_CONTINUE_EXECUTION;
    static std::atomic<DWORD> busy{0};
    DWORD none = 0;
    if (!busy.compare_exchange_strong(none, GetCurrentThreadId())) {
        if (none == GetCurrentThreadId()) TerminateProcess(GetCurrentProcess(), r.ExceptionCode);
        Sleep(INFINITE);
    }
    g_fault_context = e->ContextRecord;
    g_fault_thread = GetCurrentThreadId();
    const bool memory = (r.ExceptionCode == EXCEPTION_ACCESS_VIOLATION || r.ExceptionCode == EXCEPTION_IN_PAGE_ERROR) && r.NumberParameters >= 2;
    g_on_fault(signal_of(r.ExceptionCode), memory ? (void*)r.ExceptionInformation[1] : r.ExceptionAddress, (uintptr_t)r.ExceptionAddress);
    TerminateProcess(GetCurrentProcess(), r.ExceptionCode);
    return EXCEPTION_EXECUTE_HANDLER;
}

void aborted(int) {
    g_on_fault(SIGABRT, nullptr, 0);
    TerminateProcess(GetCurrentProcess(), 128 + SIGABRT);
}
}  // namespace

void on_fault(void (*report)(int signal, void* address, uintptr_t pc)) {
    g_on_fault = report;
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    SetUnhandledExceptionFilter(unhandled);
    signal(SIGABRT, aborted);
}

void print_backtrace(int fd) {
    CONTEXT c;
    if (g_fault_context && g_fault_thread == GetCurrentThreadId()) c = *g_fault_context;
    else RtlCaptureContext(&c);
    for (int i = 0; i < 64 && PC_OF(c); i++) {
        const DWORD64 pc = PC_OF(c);
        char buf[512];
        Dl_info info{};
        uint32_t gf, off;
        int len;
        if (crash_info::guest_function(pc, &gf, &off)) len = snprintf(buf, sizeof buf, "  #%02d %p game function %08X+%#x\n", i, (void*)pc, gf, off);
        else if (dladdr((void*)pc, &info)) len = snprintf(buf, sizeof buf, "  #%02d %p %s+%#llx\n", i, (void*)pc, info.dli_fname, (unsigned long long)(pc - (uintptr_t)info.dli_fbase));
        else len = snprintf(buf, sizeof buf, "  #%02d %p\n", i, (void*)pc);
        len = std::clamp(len, 0, (int)sizeof buf - 1);
        (void)!write(2, buf, len);
        if (fd >= 0) (void)!write(fd, buf, len);
        DWORD64 base = 0, frame = 0;
        void* handler = nullptr;
#ifdef __aarch64__
        const DWORD64 inside = c.ContextFlags & CONTEXT_UNWOUND_TO_CALL ? pc - 4 : pc;
#else
        const DWORD64 inside = pc;
#endif
        if (RUNTIME_FUNCTION* f = RtlLookupFunctionEntry(inside, &base, nullptr)) {
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, inside, f, &c, &handler, &frame, nullptr);
        } else {
#ifdef __aarch64__
            if (c.ContextFlags & CONTEXT_UNWOUND_TO_CALL || c.Lr == pc) return;
            c.Pc = c.Lr;
            c.ContextFlags |= CONTEXT_UNWOUND_TO_CALL;
#else
            MEMORY_BASIC_INFORMATION m;
            if (!VirtualQuery((void*)c.Rsp, &m, sizeof m) || m.State != MEM_COMMIT || (m.Protect & (PAGE_NOACCESS | PAGE_GUARD))) return;
            c.Rip = *(DWORD64*)c.Rsp;
            c.Rsp += 8;
#endif
        }
    }
}

namespace {
constexpr const char* kShownEvent = "PAINTSPLASH_SHOWN_EVENT";
}

int start_again(char** argv, const std::function<void(bool)>& wait) {
    std::vector<std::string> arguments;
    for (char** a = argv + 1; *a; a++) arguments.push_back(*a);
    log_line("[start] starting again");
    if (!wait) {
        // the program before this one keeps its window until the event is set or this process ends
        const char* shown = getenv(kShownEvent);
        const HANDLE event = shown ? (HANDLE)(uintptr_t)strtoull(shown, nullptr, 10) : nullptr;
        const HANDLE process = start(arguments, event ? std::vector<HANDLE>{event} : std::vector<HANDLE>{}, nullptr, nullptr);
        if (!process) return 1;
        const HANDLE both[] = {event, process};
        if (event) WaitForMultipleObjects(2, both, FALSE, INFINITE);
        CloseHandle(process);
        return 0;
    }
    SECURITY_ATTRIBUTES inherit{sizeof inherit, nullptr, TRUE};
    const HANDLE event = CreateEventW(&inherit, TRUE, FALSE, nullptr);
    if (!event) return 1;
    setenv(kShownEvent, std::to_string((uintptr_t)event).c_str(), 1);
    const HANDLE process = start(arguments, {event}, nullptr, nullptr);
    if (!process) {
        CloseHandle(event);
        return 1;
    }
    const HANDLE both[] = {event, process};
    DWORD what;
    while ((what = WaitForMultipleObjects(2, both, FALSE, 0)) == WAIT_TIMEOUT) wait(false);
    wait(true);
    DWORD code = 0;
    if (what != WAIT_OBJECT_0) GetExitCodeProcess(process, &code);
    CloseHandle(process);
    CloseHandle(event);
    return (int)code;
}

void shown_again() {
    const char* event = getenv(kShownEvent);
    if (!event) return;
    const HANDLE h = (HANDLE)(uintptr_t)strtoull(event, nullptr, 10);
    SetEvent(h);
    CloseHandle(h);
    unsetenv(kShownEvent);
}

static std::map<std::string, HANDLE> g_locks;

bool lock_file(const std::string& path, bool must) {
    if (g_locks.contains(path)) return true;
    const HANDLE file = CreateFileW(wide(path.c_str()).c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return !must && GetLastError() != ERROR_SHARING_VIOLATION;
    g_locks[path] = file;
    return true;
}

void unlock_file(const std::string& path) {
    std::erase_if(g_locks, [&](const auto& lock) { return (path.empty() || lock.first == path) && (CloseHandle(lock.second), true); });
}

void* share_memory(size_t size, std::string& name) {
    SECURITY_ATTRIBUTES inherit{sizeof inherit, nullptr, TRUE};
    const HANDLE map = CreateFileMappingW(INVALID_HANDLE_VALUE, &inherit, PAGE_READWRITE, (DWORD)((uint64_t)size >> 32), (DWORD)size, nullptr);
    if (!map) return nullptr;
    void* view = MapViewOfFile(map, FILE_MAP_ALL_ACCESS, 0, 0, size);
    if (!view) {
        CloseHandle(map);
        return nullptr;
    }
    name = std::to_string((uintptr_t)map);
    return view;
}

void* shared_memory(const std::string& name) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    return MapViewOfFile((HANDLE)(uintptr_t)strtoull(name.c_str(), nullptr, 10), FILE_MAP_ALL_ACCESS, 0, 0, 0);
}

void end_shared_memory(void* memory, const std::string& name) {
    UnmapViewOfFile(memory);
    CloseHandle((HANDLE)(uintptr_t)strtoull(name.c_str(), nullptr, 10));
}

int start_child(const std::vector<std::string>& arguments, const std::string& memory) {
    static const HANDLE job = [] {
        const HANDLE j = CreateJobObjectW(nullptr, nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit{};
        limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_DIE_ON_UNHANDLED_EXCEPTION;
        SetInformationJobObject(j, JobObjectExtendedLimitInformation, &limit, sizeof limit);
        return j;
    }();
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    pid_t process = 0;
    const HANDLE h = start(arguments, {(HANDLE)(uintptr_t)strtoull(memory.c_str(), nullptr, 10)}, job, &process);
    if (!h) return -1;
    SetPriorityClass(h, BELOW_NORMAL_PRIORITY_CLASS);
    std::lock_guard<std::mutex> lk(g_children_m);
    g_children[process] = h;
    return (int)process;
}

uint64_t child_memory(int process) {
    PROCESS_MEMORY_COUNTERS m{};
    m.cb = sizeof m;
    const HANDLE h = process ? child(process) : GetCurrentProcess();
    return h && GetProcessMemoryInfo(h, &m, sizeof m) ? m.WorkingSetSize : 0;
}

double child_seconds(int process) {
    FILETIME made, ended, kernel, user;
    const HANDLE h = process ? child(process) : GetCurrentProcess();
    return h && GetProcessTimes(h, &made, &ended, &kernel, &user) ? (double)(ticks(kernel) + ticks(user)) / 1e7 : 0;
}

uint64_t available_memory() {
    MEMORYSTATUSEX m{};
    m.dwLength = sizeof m;
    return GlobalMemoryStatusEx(&m) ? std::min(m.ullAvailPhys, m.ullAvailPageFile) : 0;
}

uint64_t total_memory() {
    MEMORYSTATUSEX m{};
    m.dwLength = sizeof m;
    return GlobalMemoryStatusEx(&m) ? m.ullTotalPhys : 0;
}

uint64_t free_space(const std::string& folder) {
    ULARGE_INTEGER free{};
    return GetDiskFreeSpaceExW(wide(folder.c_str()).c_str(), &free, nullptr, nullptr) ? free.QuadPart : UINT64_MAX;
}

std::string local_folder() {
    wchar_t path[32768];
    const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", path, 32768);
    return n && n < 32768 ? narrow(path) : ".";
}

std::string font_folder() {
    wchar_t path[MAX_PATH];
    const UINT n = GetWindowsDirectoryW(path, MAX_PATH);
    return n && n < MAX_PATH ? narrow(path) + "/Fonts" : "C:/Windows/Fonts";
}

void log_to(const std::string& file) {
    if (_get_osfhandle(2) >= 0 && GetFileType((HANDLE)_get_osfhandle(2)) != FILE_TYPE_UNKNOWN) return;
    const HANDLE h = CreateFileW(wide(file.c_str()).c_str(), FILE_APPEND_DATA | SYNCHRONIZE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    const int fd = _open_osfhandle((intptr_t)h, _O_BINARY | _O_APPEND);
    if (fd < 0) {
        CloseHandle(h);
        return;
    }
    if (_fileno(stderr) < 0) (void)freopen("NUL", "w", stderr);
    const int err = _fileno(stderr);
    if (err >= 0 && err != fd) _dup2(fd, err);
    if (fd != 2 && err != 2) _dup2(fd, 2);
    if (fd != 2 && fd != err) _close(fd);
    SetStdHandle(STD_ERROR_HANDLE, (HANDLE)_get_osfhandle(2));
}

}  // namespace platform
