// Host OS services: macOS (Mach) and Android/Linux implementations.
#include "platform.h"
#include "crash_info.h"
#include "native_rate.h"

#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <map>
#include <string>
#include <utility>

#ifdef __APPLE__
#include <execinfo.h>
#include <libproc.h>
#include <mach-o/dyld.h>
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <mach/mach_vm.h>
#include <pthread/qos.h>
#include <sys/sysctl.h>
#else
#include <sys/resource.h>
#include <sys/syscall.h>
#include <malloc.h>
#include <unwind.h>
#include <dlfcn.h>
#endif
#ifdef __ANDROID__
#include <android/log.h>
#include <sched.h>

#include <atomic>
#include <cerrno>
#include <mutex>
#include <optional>
#include <vector>

#include "big_cores.h"
#endif

#ifndef MAP_FIXED_NOREPLACE
#define MAP_FIXED_NOREPLACE 0x100000
#endif

namespace platform {

#ifdef __ANDROID__
static void drop_inherited_big_cores();
#endif

#ifdef __ANDROID__
// Android's own signal stack has 16 KB; unwinding a crash report needs more than 40
struct CrashStack {
    static constexpr size_t kSize = 128 << 10;
    void* memory = MAP_FAILED;
    void use() {
        if (memory != MAP_FAILED) return;
        memory = mmap(nullptr, kSize, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
        if (memory == MAP_FAILED) return;
        const stack_t s{.ss_sp = memory, .ss_flags = 0, .ss_size = kSize};
        if (sigaltstack(&s, &before) == 0) return;
        munmap(memory, kSize);
        memory = MAP_FAILED;
    }
    ~CrashStack() {
        if (memory == MAP_FAILED) return;
        sigaltstack(&before, nullptr);
        munmap(memory, kSize);
    }
    stack_t before{};
};
#endif

void set_thread_name(const char* name) {
#ifdef __APPLE__
    pthread_setname_np(name);
#else
    char n[16];
    snprintf(n, sizeof n, "%s", name);
    pthread_setname_np(pthread_self(), n);
#endif
#ifdef __ANDROID__
    drop_inherited_big_cores();  // every thread names itself first thing
    static thread_local CrashStack crash_stack;
    crash_stack.use();
#endif
}

#ifdef __ANDROID__
namespace {
struct APerformanceHintManager;
struct APerformanceHintSession;
struct Adpf {
    APerformanceHintManager* (*getManager)();
    APerformanceHintSession* (*createSession)(APerformanceHintManager*, const int32_t*, size_t, int64_t);
    int (*reportActual)(APerformanceHintSession*, int64_t);
    int (*setThreads)(APerformanceHintSession*, const int32_t*, size_t);  // Android 14+, may be null
    int (*setTarget)(APerformanceHintSession*, int64_t);
    APerformanceHintSession* session = nullptr;
    bool ok = false, failed = false;
    int64_t targetNs = 0;
};
Adpf g_adpf;
std::mutex g_hint_mu;
std::vector<int32_t> g_hint_tids;  // threads of the session, and those still to add
std::vector<uint64_t> g_hint_cpu;   // CPU time of each at the last frame, ns
bool g_hint_changed = false;

// ---- big cores (prefer_big_cores): applied once the session is known to be missing
std::vector<int32_t> g_big_tids;  // threads that asked
std::atomic<int> g_big_state{0};  // 0 undecided, 1 applied, -1 not applied (session, setting, one cluster)
cpu_set_t g_big_set;
int big_cores_mode() {
    static const int m = [] { const char* e = getenv("PAINTSPLASH_BIG_CORES"); return e ? atoi(e) : 1; }();
    return m;
}
std::atomic<bool> g_pinned_any{false};  // a thread's affinity was set (new threads drop what they inherit)
const cpu_set_t& first_cores() {
    static const cpu_set_t set = [] {
        cpu_set_t s;
        CPU_ZERO(&s);
        if (sched_getaffinity(0, sizeof s, &s) != 0)
            for (int c = 0, n = (int)sysconf(_SC_NPROCESSORS_CONF); c < n && c < CPU_SETSIZE; c++) CPU_SET(c, &s);
        return s;
    }();
    return set;
}
// the cores above the slowest cluster (by maximum clock) that the app may use; false if there are fewer than two
bool find_big_cores(cpu_set_t& set, char* desc, size_t descSize) {
    long maxf[64] = {};
    for (int c = 0; c < 64; c++) {
        char path[96];
        snprintf(path, sizeof path, "/sys/devices/system/cpu/cpu%d/cpufreq/cpuinfo_max_freq", c);
        FILE* f = fopen(path, "r");
        if (!f) continue;
        if (fscanf(f, "%ld", &maxf[c]) != 1) maxf[c] = 0;
        fclose(f);
    }
    const uint64_t big = big_cores::pick(maxf, [](int c) { return CPU_ISSET(c, &first_cores()) != 0; });
    CPU_ZERO(&set);
    size_t at = 0;
    desc[0] = 0;
    for (int c = 0; c < 64; c++)
        if (big >> c & 1) {
            CPU_SET(c, &set);
            at += snprintf(desc + at, at < descSize ? descSize - at : 0, "%s%d", at ? "," : "", c);
        }
    return big != 0;
}
void big_cores_apply(int32_t tid) {
    g_pinned_any = true;
    if (sched_setaffinity(tid, sizeof g_big_set, &g_big_set) != 0) {
        char msg[80];
        snprintf(msg, sizeof msg, "[perf] big cores: thread %d refused (%s)", tid, strerror(errno));
        log_line(msg);
    }
}
// called under g_hint_mu once the session's fate is known
void big_cores_decide(bool session) {
    if (g_big_state) return;
    const int mode = big_cores_mode();
    char desc[128];
    if (mode == 0 || (mode == 1 && session) || !find_big_cores(g_big_set, desc, sizeof desc)) {
        g_big_state = -1;
        return;
    }
    g_big_state = 1;
    for (int32_t t : g_big_tids) big_cores_apply(t);
    char msg[192];
    snprintf(msg, sizeof msg, "[perf] big cores: game and render thread kept on cores %s (%s)", desc,
             session ? "PAINTSPLASH_BIG_CORES=2" : "no performance hint session");
    log_line(msg);
}

bool adpf_load() {
    if (g_adpf.ok || g_adpf.failed) return g_adpf.ok;
    g_adpf.failed = true;
    const char* env = getenv("PAINTSPLASH_PERF_HINT");
    if (env && !strcmp(env, "0")) {
        log_line("[perf] performance hints off (PAINTSPLASH_PERF_HINT=0)");
        return false;
    }
    void* lib = dlopen("libandroid.so", RTLD_NOW);
    if (!lib) return false;
    g_adpf.getManager = (decltype(g_adpf.getManager))dlsym(lib, "APerformanceHint_getManager");
    g_adpf.createSession = (decltype(g_adpf.createSession))dlsym(lib, "APerformanceHint_createSession");
    g_adpf.reportActual = (decltype(g_adpf.reportActual))dlsym(lib, "APerformanceHint_reportActualWorkDuration");
    g_adpf.setThreads = (decltype(g_adpf.setThreads))dlsym(lib, "APerformanceHint_setThreads");
    g_adpf.setTarget = (decltype(g_adpf.setTarget))dlsym(lib, "APerformanceHint_updateTargetWorkDuration");
    if (!g_adpf.getManager || !g_adpf.createSession || !g_adpf.reportActual || !g_adpf.setTarget) {
        log_line("[perf] performance hints unavailable (Android 12 or older)");
        return false;
    }
    g_adpf.failed = false;
    g_adpf.ok = true;
    return true;
}

std::optional<uint64_t> tid_cpu_ns(int32_t tid) {
    // the kernel's per-thread CPU clock (CPUCLOCK_SCHED | per-thread); fails once the thread is gone
    clockid_t cid = (clockid_t)(((unsigned)~tid << 3) | 6);
    timespec ts;
    if (clock_gettime(cid, &ts) != 0) return std::nullopt;
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}
}  // namespace

void perf_hint_frame() {
    std::lock_guard<std::mutex> lk(g_hint_mu);
    if (!adpf_load()) {
        big_cores_decide(false);
        return;
    }
    if (g_hint_tids.empty()) return;
    // CPU time of each thread since the last frame; drop threads that have exited
    int64_t busiest = 0;
    for (size_t i = 0; i < g_hint_tids.size();) {
        const std::optional<uint64_t> now = tid_cpu_ns(g_hint_tids[i]);
        if (!now) {
            g_hint_tids.erase(g_hint_tids.begin() + i);
            g_hint_cpu.erase(g_hint_cpu.begin() + i);
            g_hint_changed = true;
            continue;
        }
        if (g_hint_cpu[i]) busiest = std::max<int64_t>(busiest, (int64_t)(*now - g_hint_cpu[i]));
        g_hint_cpu[i] = *now;
        i++;
    }
    const int64_t target = 26000000 / native_rate::pictures(1);
    const bool changed = std::exchange(g_adpf.targetNs, target) != target;
    if (!g_adpf.session) {
        APerformanceHintManager* m = g_adpf.getManager();
        g_adpf.session = m ? g_adpf.createSession(m, g_hint_tids.data(), g_hint_tids.size(), g_adpf.targetNs) : nullptr;
        if (!g_adpf.session) {
            log_line("[perf] performance hint session refused");
            g_adpf.ok = false;
            g_adpf.failed = true;
            big_cores_decide(false);
            return;
        }
        big_cores_decide(true);
        char msg[96];
        snprintf(msg, sizeof msg, "[perf] performance hint session: %zu threads, target %.1f ms", g_hint_tids.size(),
                 g_adpf.targetNs / 1e6);
        log_line(msg);
        g_hint_changed = false;
        return;
    }
    if (changed) g_adpf.setTarget(g_adpf.session, target);
    if (g_hint_changed && g_adpf.setThreads) g_adpf.setThreads(g_adpf.session, g_hint_tids.data(), g_hint_tids.size());
    g_hint_changed = false;
    if (busiest > 0) g_adpf.reportActual(g_adpf.session, busiest);
    static int64_t sum = 0, n = 0;
    if (!detailed_log()) return;
    sum += busiest;
    if (++n == 300) {
        char msg[80];
        snprintf(msg, sizeof msg, "[perf] hint: busiest thread %.1f ms per frame (300 frames)", sum / 300 / 1e6);
        log_line(msg);
        sum = n = 0;
    }
}

static void perf_hint_add_thread() {
    std::lock_guard<std::mutex> lk(g_hint_mu);
    g_hint_tids.push_back((int32_t)syscall(SYS_gettid));
    g_hint_cpu.push_back(0);
    g_hint_changed = true;
}
// A new thread inherits its creator's affinity: threads the game or render thread starts (game
// threads, shader compiles, the frame generation present thread) would crowd the big cores.
static void drop_inherited_big_cores() {
    if (!g_pinned_any.load(std::memory_order_relaxed)) return;
    sched_setaffinity(0, sizeof first_cores(), &first_cores());
}

void prefer_big_cores() {
    std::lock_guard<std::mutex> lk(g_hint_mu);
    const int32_t tid = (int32_t)syscall(SYS_gettid);
    g_big_tids.push_back(tid);
    if (g_big_state == 1) big_cores_apply(tid);
}
#else
void perf_hint_frame() {}
void prefer_big_cores() {}
#endif

void set_thread_high_priority() {
#ifdef __ANDROID__
    perf_hint_add_thread();
#endif
    if (getenv("PAINTSPLASH_NO_QOS")) return;
#ifdef __APPLE__
    // keep guest threads on performance cores: the default QoS lets macOS park them on efficiency
    // cores, which showed up as the main thread holding its core without getting CPU time
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
#else
    // Android's THREAD_PRIORITY_URGENT_DISPLAY; the scheduler favours big cores for low nice values.
    // Fails quietly where the app may not raise priorities.
    setpriority(PRIO_PROCESS, (id_t)syscall(SYS_gettid), -8);
#endif
}

void set_critical_priority() {
#ifdef __ANDROID__
    perf_hint_add_thread();
#endif
    if (getenv("PAINTSPLASH_NO_QOS")) return;
#ifdef __APPLE__
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
#else
    const id_t tid = (id_t)syscall(SYS_gettid);
    if (setpriority(PRIO_PROCESS, tid, -12) != 0) setpriority(PRIO_PROCESS, tid, -8);
#endif
}

void set_record_priority() {
#ifdef __ANDROID__
    perf_hint_add_thread();
#endif
    if (getenv("PAINTSPLASH_NO_QOS")) return;
#ifdef __APPLE__
    pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
#else
    setpriority(PRIO_PROCESS, (id_t)syscall(SYS_gettid), -4);
#endif
}

void set_normal_priority() {
    if (getenv("PAINTSPLASH_NO_QOS")) return;
#ifdef __APPLE__
    pthread_set_qos_class_self_np(QOS_CLASS_DEFAULT, 0);
#else
    setpriority(PRIO_PROCESS, (id_t)syscall(SYS_gettid), 0);
#endif
}

#ifdef __APPLE__
int thread_id() { return 0; }
void set_background_priority(int, bool) {}
void set_game_priority() {}
void set_audio_priority() {}
LowPriority::LowPriority() {}
void LowPriority::end() {}
#else
namespace {
constexpr int kAudioNice = -16, kGameNice = -8, kBackgroundNice = 10;
bool may_set_nice(int lowest) {
    static const int least = [] {
        rlimit limit{};
        if (getenv("PAINTSPLASH_NO_QOS") || getrlimit(RLIMIT_NICE, &limit) != 0) return 20;
        return limit.rlim_cur == RLIM_INFINITY ? -20 : 20 - (int)std::min<rlim_t>(limit.rlim_cur, 40);
    }();
    return least <= lowest;
}
void set_nice(int thread, int nice) { setpriority(PRIO_PROCESS, (id_t)thread, nice); }
}
int thread_id() { return (int)syscall(SYS_gettid); }
void set_background_priority(int thread, bool background) {
    if (may_set_nice(kGameNice)) set_nice(thread, background ? kBackgroundNice : kGameNice);
}
void set_game_priority() {
    if (!getenv("PAINTSPLASH_NO_QOS")) set_nice(thread_id(), kGameNice);
}
void set_audio_priority() {
    if (may_set_nice(kAudioNice)) set_nice(thread_id(), kAudioNice);
}
LowPriority::LowPriority() : before_(getpriority(PRIO_PROCESS, (id_t)thread_id())) {
    if (before_ >= kBackgroundNice || !may_set_nice(before_)) return;
    set_nice(thread_id(), kBackgroundNice);
    lowered_ = true;
}
void LowPriority::end() {
    if (std::exchange(lowered_, false)) set_nice(thread_id(), before_);
}
#endif

uint64_t thread_cpu_us(pthread_t t) {
#ifdef __APPLE__
    mach_port_t port = pthread_mach_thread_np(t);
    thread_basic_info_data_t info;
    mach_msg_type_number_t cnt = THREAD_BASIC_INFO_COUNT;
    if (thread_info(port, THREAD_BASIC_INFO, (thread_info_t)&info, &cnt) != KERN_SUCCESS) return 0;
    return (uint64_t)info.user_time.seconds * 1000000 + info.user_time.microseconds +
           (uint64_t)info.system_time.seconds * 1000000 + info.system_time.microseconds;
#else
    clockid_t cid;
    timespec ts;
    if (pthread_getcpuclockid(t, &cid) != 0 || clock_gettime(cid, &ts) != 0) return 0;
    return (uint64_t)ts.tv_sec * 1000000 + (uint64_t)ts.tv_nsec / 1000;
#endif
}

bool map_fixed(void* addr, size_t size) {
#ifdef __APPLE__
    mach_vm_address_t a = (mach_vm_address_t)addr;
    return mach_vm_allocate(mach_task_self(), &a, size, VM_FLAGS_FIXED) == KERN_SUCCESS;
#else
    // MAP_FIXED_NOREPLACE fails instead of clobbering an existing mapping; kernels older than 4.17
    // treat it as a hint, so the result is checked as well. NORESERVE: only touched pages count.
    void* p = mmap(addr, size, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED_NOREPLACE, -1, 0);
    if (p == MAP_FAILED) return false;
    if (p != addr) {
        munmap(p, size);
        return false;
    }
    return true;
#endif
}

void no_access(void* addr, size_t size) { mprotect(addr, size, PROT_NONE); }

void trim_heap() {
#if defined(__ANDROID__)
    mallopt(M_PURGE, 0);
#elif defined(__GLIBC__)
    malloc_trim(0);
#endif
}

void give_back(void* addr, size_t size) { madvise(addr, size, MADV_DONTNEED); }

bool guard(void* addr, size_t size) {
#ifdef __APPLE__
    return map_fixed(addr, size) && mprotect(addr, size, PROT_NONE) == 0;
#else
    void* p = mmap(addr, size, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED_NOREPLACE, -1, 0);
    if (p == addr) return true;
    if (p != MAP_FAILED) munmap(p, size);
    return false;
#endif
}

#ifdef __APPLE__
namespace {
bool usage(int process, rusage_info_v4& info) { return proc_pid_rusage(process, RUSAGE_INFO_V4, (rusage_info_t*)&info) == 0; }
}

uint64_t child_memory(int process) {
    rusage_info_v4 info{};
    return usage(process, info) ? info.ri_phys_footprint : 0;
}

double child_seconds(int process) {
    static const double tick = [] {
        mach_timebase_info_data_t t{};
        return mach_timebase_info(&t) == KERN_SUCCESS && t.denom ? (double)t.numer / t.denom / 1e9 : 1e-9;
    }();
    rusage_info_v4 info{};
    return usage(process, info) ? (double)(info.ri_user_time + info.ri_system_time) * tick : 0;
}

uint64_t available_memory() {
    vm_statistics64_data_t vm{};
    mach_msg_type_number_t n = HOST_VM_INFO64_COUNT;
    const mach_port_t host = mach_host_self();
    const bool ok = host_statistics64(host, HOST_VM_INFO64, (host_info64_t)&vm, &n) == KERN_SUCCESS;
    mach_port_deallocate(mach_task_self(), host);
    return ok ? ((uint64_t)vm.free_count + vm.inactive_count + vm.purgeable_count) * (uint64_t)getpagesize() : 0;
}

uint64_t total_memory() {
    uint64_t bytes = 0;
    size_t size = sizeof bytes;
    return sysctlbyname("hw.memsize", &bytes, &size, nullptr, 0) == 0 ? bytes : 0;
}

bool memory_short() {
    constexpr int kCritical = 4;
    int level = 0;
    size_t size = sizeof level;
    return sysctlbyname("kern.memorystatus_vm_pressure_level", &level, &size, nullptr, 0) == 0 && level >= kCritical;
}

int process_numbers(char* buf, int size) {
    mach_task_basic_info_data_t task{};
    mach_msg_type_number_t n = MACH_TASK_BASIC_INFO_COUNT;
    task_info(mach_task_self(), MACH_TASK_BASIC_INFO, (task_info_t)&task, &n);
    proc_taskinfo process{};
    proc_pidinfo(getpid(), PROC_PIDTASKINFO, 0, &process, sizeof process);
    const int length = snprintf(buf, size, "%d threads, RSS %llu MB, footprint %llu MB", process.pti_threadnum, (unsigned long long)task.resident_size >> 20,
                                (unsigned long long)child_memory(getpid()) >> 20);
    return length < 0 ? 0 : std::min(length, size - 1);
}
#else
namespace {
// lines of a /proc file, and the number after a "Key:" in it (-1 if missing); no allocation
long proc_lines(const char* path) {
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    char b[4096];
    long n = 0;
    ssize_t r;
    while ((r = read(fd, b, sizeof b)) > 0)
        for (ssize_t i = 0; i < r; i++) n += b[i] == '\n';
    close(fd);
    return n;
}
long proc_value(const char* path, const char* key) {
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    char b[4096];
    ssize_t r = read(fd, b, sizeof b - 1);
    close(fd);
    if (r <= 0) return -1;
    b[r] = 0;
    const size_t kl = strlen(key);
    for (char* p = b; *p; p++) {
        if ((p == b || p[-1] == '\n') && !strncmp(p, key, kl)) {
            p += kl;
            while (*p == ' ' || *p == '\t' || *p == ':') p++;
            return strtol(p, nullptr, 10);
        }
    }
    return -1;
}
}  // namespace

int process_numbers(char* buf, int size) {
    long maps = proc_lines("/proc/self/maps"), limit = proc_value("/proc/sys/vm/max_map_count", "");
    long threads = proc_value("/proc/self/status", "Threads"), rss = proc_value("/proc/self/status", "VmRSS"),
         vsz = proc_value("/proc/self/status", "VmSize");
    char lim[40];
    if (limit > 0) snprintf(lim, sizeof lim, "limit %ld", limit);
    else snprintf(lim, sizeof lim, "limit not readable, usually 65530");  // apps may not read it (SELinux)
    int n = snprintf(buf, size, "%ld memory mappings (%s), %ld threads, RSS %ld MB, address space %ld MB", maps, lim, threads,
                     rss < 0 ? -1 : rss / 1024, vsz < 0 ? -1 : vsz / 1024);
    return n < 0 ? 0 : std::min(n, size - 1);
}
#endif

void log_line(const char* line) {
#ifdef __ANDROID__
    __android_log_write(ANDROID_LOG_INFO, "paintsplash", line);
#else
    if (log_copy && log_copy(line)) return;
#endif
    fputs(line, stderr);
    fputc('\n', stderr);
}

#ifndef __APPLE__
namespace {
struct UnwindState {
    void** frames;
    int n, max;
};
_Unwind_Reason_Code unwind_cb(struct _Unwind_Context* ctx, void* arg) {
    auto* s = (UnwindState*)arg;
    uintptr_t pc = _Unwind_GetIP(ctx);
    if (pc && s->n < s->max) s->frames[s->n++] = (void*)pc;
    return s->n < s->max ? _URC_NO_REASON : _URC_END_OF_STACK;
}
}  // namespace
#endif

void print_backtrace(int fd) {
    void* frames[64];
#ifdef __APPLE__
    int nf = backtrace(frames, 64);
    backtrace_symbols_fd(frames, nf, 2);
    if (fd >= 0) backtrace_symbols_fd(frames, nf, fd);
#else
    UnwindState s{frames, 0, 64};
    _Unwind_Backtrace(unwind_cb, &s);
    for (int i = 0; i < s.n; i++) {
        Dl_info info{};
        char buf[512];
        int len;
        uint32_t gf, off;
        if (crash_info::guest_function((uintptr_t)frames[i], &gf, &off)) {
            len = snprintf(buf, sizeof buf, "  #%02d %p game function %08X+%#x\n", i, frames[i], gf, off);
        } else if (dladdr(frames[i], &info) && info.dli_fname) {
            // the library's name only: Android's install folders have names unique to each install
            const char* lib = strrchr(info.dli_fname, '/');
            len = snprintf(buf, sizeof buf, "  #%02d %p %s+%#lx (%s)\n", i, frames[i], info.dli_sname ? info.dli_sname : "?",
                           (unsigned long)((uintptr_t)frames[i] - (uintptr_t)(info.dli_saddr ? info.dli_saddr : info.dli_fbase)),
                           lib ? lib + 1 : info.dli_fname);
        }
        else
            len = snprintf(buf, sizeof buf, "  #%02d %p\n", i, frames[i]);
        if (len <= 0) continue;
        if (len >= (int)sizeof buf) len = (int)sizeof buf - 1;
#ifdef __ANDROID__
        __android_log_write(ANDROID_LOG_ERROR, "paintsplash", buf);
#endif
        write(2, buf, len);
        if (fd >= 0) write(fd, buf, len);
    }
#endif
}

#ifndef __ANDROID__
constexpr const char* kShownPipe = "PAINTSPLASH_SHOWN_PIPE";

static std::string g_program;

void use_program(const std::string& file) { g_program = file; }

#ifdef __APPLE__
std::string program_file() {
    char own[PROC_PIDPATHINFO_MAXSIZE];
    uint32_t size = sizeof own;
    return _NSGetExecutablePath(own, &size) == 0 ? own : "";
}

static void run_again(char** argv) { execv((g_program.empty() ? program_file() : g_program).c_str(), argv); }

static int pipe2(int ends[2], int) {
    if (pipe(ends) != 0) return -1;
    for (int i = 0; i < 2; i++) fcntl(ends[i], F_SETFD, FD_CLOEXEC);
    return 0;
}
#else
std::string program_file() {
    char own[PATH_MAX];
    const ssize_t n = readlink("/proc/self/exe", own, sizeof own);
    return n > 0 && n < (ssize_t)sizeof own ? std::string(own, (size_t)n) : "";
}

static void run_again(char** argv) {
    execv((g_program.empty() ? program_file() : g_program).c_str(), argv);
    execv("/proc/self/exe", argv);
}
#endif

bool take_stderr(int fd) {
    struct stat now{}, nothing{}, own{};
    const bool open = fstat(STDERR_FILENO, &now) == 0;
    const bool nowhere = open && S_ISCHR(now.st_mode) && stat("/dev/null", &nothing) == 0 && now.st_rdev == nothing.st_rdev;
    const bool there = open && fstat(fd, &own) == 0 && now.st_dev == own.st_dev && now.st_ino == own.st_ino;
    return (!open || nowhere || there) && dup2(fd, STDERR_FILENO) >= 0;
}

int start_again(char** argv, const std::function<void(bool)>& wait) {
    setenv(kLogGoesOn, "1", 1);
    if (!wait) {
        run_again(argv);
        return 1;
    }
    int ends[2];
    if (pipe2(ends, O_CLOEXEC) != 0) return 1;
    setenv(kShownPipe, std::to_string(ends[1]).c_str(), 1);
    const pid_t child = fork();
    if (child == 0) {
#ifdef __APPLE__
        setsid();
#endif
        fcntl(ends[1], F_SETFD, 0);
        run_again(argv);
        _exit(1);
    }
    ::close(ends[1]);
    if (child < 0) {
        ::close(ends[0]);
        return 1;
    }
    for (pollfd p{ends[0], POLLIN, 0}; poll(&p, 1, 0) == 0;) wait(false);
    ::close(ends[0]);
    wait(true);
#ifdef __APPLE__
    return 0;
#endif
    int status = 0;
    while (waitpid(child, &status, 0) < 0 && errno == EINTR) {}
    return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
}

void shown_again() {
    const char* end = getenv(kShownPipe);
    if (!end) return;
    (void)!write(atoi(end), "", 1);
    ::close(atoi(end));
    unsetenv(kShownPipe);
}
#endif

#ifndef __ANDROID__
static std::map<std::string, int> g_locks;

bool lock_file(const std::string& path, bool must) {
    if (g_locks.contains(path)) return true;
    const int fd = open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0644);
    if (fd < 0) return !must;
    if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
        const bool held = errno == EWOULDBLOCK;
        close(fd);
        return !must && !held;
    }
    g_locks[path] = fd;
    return true;
}

void unlock_file(const std::string& path) {
    std::erase_if(g_locks, [&](const auto& lock) { return (path.empty() || lock.first == path) && (close(lock.second), true); });
}
#endif

}  // namespace platform
