#include <dlfcn.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>
#ifdef __APPLE__
#include <sys/ucontext.h>
#elif !defined(_WIN32)
#include <ucontext.h>
#endif
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <ctime>

#include <cstring>
#include <string>
#include <thread>

#ifdef __ANDROID__
#include <android/log.h>
#include <link.h>
#endif
#ifdef ENABLE_VULKAN
namespace gfx {
const char* driver_info();  // vk/vk_window.h
const char* gpu_name();
bool driver_fallback();
}  // namespace gfx
#endif

#include "build_info.h"
#include "gx2/gx2.h"
#include "packs.h"
#include "platform.h"
#include "recomp_table.h"
#include "runtime.h"
#include "savestate.h"
#include "crash_info.h"
#include "crash_redact.h"
#include "gameid.h"
#include "release.h"
#if defined(_WIN32) || defined(__APPLE__)
#include <pthread.h>
#else
#include <sys/prctl.h>
#endif
#include "recomp/loader.h"

void mem_setup_heaps(uint32_t data_end, uint32_t mem2_end);
void trace_dump(FILE* f, unsigned last);
void mem_init_data_imports(uint32_t alloc_slot, uint32_t alloc_ex_slot, uint32_t free_slot);

#ifndef _WIN32
static struct sigaction g_prev_action[NSIG];  // handlers before ours (Android: ART/debuggerd)
#endif
static int g_crash_fd = -1;
static timespec g_boot_time;     // for the time since start in a crash log
static char g_crash_name[64] = "captures/paintsplash_%Y%m%d-%H%M%S.log";
#ifndef _WIN32
static std::atomic<int> g_crashing{0};
#endif
#ifdef __ANDROID__
static std::atomic<pid_t> g_crash_tid{0};
static char g_driver_probe[512];
static char g_driver_lib[256];
static char g_driver_dir_tail[256];
static char g_hook_dir_tail[256];
struct DriverRange {
    uintptr_t lo, hi;
};
static DriverRange g_driver_ranges[128];
static std::atomic<int> g_driver_range_count{0};

static void capture_dir_tail(const char* env_val, char* out, size_t cap) {
    out[0] = 0;
    if (!env_val || !*env_val || cap < 4) return;
    size_t len = strlen(env_val);
    while (len > 1 && env_val[len - 1] == '/') len--;
    size_t start = len;
    while (start > 0 && env_val[start - 1] != '/') start--;
    if (start == len) return;
    size_t seg = len - start;
    if (seg + 3 > cap) return;
    out[0] = '/';
    memcpy(out + 1, env_val + start, seg);
    out[1 + seg] = '/';
    out[2 + seg] = 0;
}

static bool path_is_driver(const char* path) {
    if (!path || !*path) return false;
    if (g_driver_dir_tail[0] && strstr(path, g_driver_dir_tail)) return true;
    if (g_hook_dir_tail[0] && strstr(path, g_hook_dir_tail)) return true;
    const char* base = strrchr(path, '/');
    base = base ? base + 1 : path;
    if (g_driver_lib[0] && strcmp(base, g_driver_lib) == 0) return true;
    if (strcmp(base, "libvulkan.so") == 0 || strcmp(base, "libmain_hook.so") == 0 || strcmp(base, "libhook_impl.so") == 0) return true;
    return false;
}

extern "C" void crash_cache_driver_maps() {
    int count = 0;
    dl_iterate_phdr(
        [](struct dl_phdr_info* info, size_t, void* arg) -> int {
            int& n = *(int*)arg;
            if (!info->dlpi_name || !path_is_driver(info->dlpi_name)) return 0;
            for (int i = 0; i < info->dlpi_phnum && n < 128; i++) {
                if (info->dlpi_phdr[i].p_type != PT_LOAD || !info->dlpi_phdr[i].p_memsz) continue;
                uintptr_t lo = (uintptr_t)info->dlpi_addr + (uintptr_t)info->dlpi_phdr[i].p_vaddr;
                uintptr_t hi = lo + (uintptr_t)info->dlpi_phdr[i].p_memsz;
                g_driver_ranges[n++] = {lo, hi};
            }
            return 0;
        },
        &count);
    g_driver_range_count.store(count, std::memory_order_release);
}

static bool addr_in_driver_ranges(uintptr_t addr) {
    if (!addr) return false;
    const int n = g_driver_range_count.load(std::memory_order_acquire);
    for (int i = 0; i < n; i++)
        if (addr >= g_driver_ranges[i].lo && addr < g_driver_ranges[i].hi) return true;
    return false;
}

static void clear_probe_if_game_crash(int sig, uintptr_t pc, uintptr_t lr) {
    if (sig == SIGABRT) return;  // says nothing about whose fault it was: the driver, or our own check of its answers
    if (!g_driver_probe[0] || !threads::current()) return;
#ifdef ENABLE_VULKAN
    if (gfx::driver_fallback()) return;
#endif
    uint32_t gf, off;
    if (pc && crash_info::guest_function(pc, &gf, &off)) {
        unlink(g_driver_probe);
        g_driver_probe[0] = 0;
        return;
    }
    if (addr_in_driver_ranges(pc) || addr_in_driver_ranges(lr)) return;
    unlink(g_driver_probe);
    g_driver_probe[0] = 0;
}
#endif

static crash_context::Redactor g_crash_redactor;

static void raw_crash_write(int, const char* buf, size_t n) {
    if (!n) return;
    write(2, buf, n);
    if (g_crash_fd >= 0) write(g_crash_fd, buf, n);
#ifdef __ANDROID__
    char tmp[1024];
    for (size_t off = 0; off < n;) {
        const size_t chunk = std::min<size_t>(n - off, sizeof tmp - 1);
        memcpy(tmp, buf + off, chunk);
        tmp[chunk] = 0;
        __android_log_write(ANDROID_LOG_ERROR, "paintsplash", tmp);
        off += chunk;
    }
#endif
}

static void crash_write(const char* buf, int n) {
    if (n <= 0) return;
    g_crash_redactor.write(g_crash_fd, std::string_view(buf, (size_t)n), raw_crash_write);
}

// " in libfoo.so+0x1A2A01 [symbol+0x12]" for a host address inside a loaded module (as the official
// project's crash_addr.cpp; dladdr is not async-signal-safe, the same exposure as the backtrace)
static int describe_host(char* buf, size_t cap, uintptr_t addr) {
    Dl_info di{};
    uint32_t gf, off;
    if (crash_info::guest_function(addr, &gf, &off)) {
        int n = snprintf(buf, cap, " in game function %08X+%#x", gf, off);
        return n < 0 ? 0 : (size_t)n >= cap ? (int)cap - 1 : n;
    }
    if (!dladdr((const void*)addr, &di) || !di.dli_fname) return 0;
    const char* name = strrchr(di.dli_fname, '/');
    name = name ? name + 1 : di.dli_fname;
    int n = snprintf(buf, cap, " in %s+%#lx", name, (unsigned long)(addr - (uintptr_t)di.dli_fbase));
    if (di.dli_sname && n > 0 && (size_t)n < cap)
        n += snprintf(buf + n, cap - n, " [%s+%#lx]", di.dli_sname, (unsigned long)(addr - (uintptr_t)di.dli_saddr));
    return n < 0 ? 0 : (size_t)n >= cap ? (int)cap - 1 : n;
}

static char g_crash_path[96];
void crash_log_open() {
    mkdir("captures", 0755);
    time_t t = time(nullptr);
    struct tm tmv;
    localtime_r(&t, &tmv);
    strftime(g_crash_path, sizeof g_crash_path, g_crash_name, &tmv);
    g_crash_fd = open(g_crash_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
}
void crash_log_write(const char* s, int n) { crash_write(s, n); }
static void crash_ring_out(int, const char* s, size_t n) { crash_write(s, (int)n); }
int crash_log_fd() { return g_crash_fd; }
void crash_log_close() {
    if (g_crash_fd < 0) return;
    close(g_crash_fd);
    g_crash_fd = -1;
    char buf[160];
    int n = snprintf(buf, sizeof buf, "[crash] wrote %s\n", g_crash_path);
    crash_write(buf, n);
}

int run_place(char* buf, int cap) {
    if (g_boot_time.tv_sec == 0 && g_boot_time.tv_nsec == 0) return snprintf(buf, cap, "game not started");
    timespec now{};
    clock_gettime(CLOCK_MONOTONIC, &now);
    long secs = (long)(now.tv_sec - g_boot_time.tv_sec);
    int n = snprintf(buf, cap, "%ld min %ld s after start", secs / 60, secs % 60);
    return std::min(n, cap - 1);
}

// what every crash log says after its first line: GPU, thread, time, place, app and settings
void crash_log_details() {
    char buf[512];
    int n;
#ifdef ENABLE_VULKAN
    // the GPU and its driver: many crashes are in a driver
    n = snprintf(buf, sizeof buf, "  GPU %s, driver %s\n", gfx::gpu_name(), gfx::driver_info());
    crash_write(buf, std::min<int>(n, sizeof buf - 1));
#endif
    {
        // the thread, how long the game ran, and where in the game it was
        char tname[17] = {};
#if defined(_WIN32) || defined(__APPLE__)
        pthread_getname_np(pthread_self(), tname, sizeof tname);
#else
        prctl(PR_GET_NAME, tname);
#endif
        n = snprintf(buf, sizeof buf, "  thread \"%s\", ", tname);
        n += run_place(buf + n, (int)sizeof buf - n);
        if (n > (int)sizeof buf - 2) n = sizeof buf - 2;
        buf[n++] = '\n';
        crash_write(buf, n);
        const char* info = crash_info::text();
        crash_write(info, (int)strlen(info));
    }
}

extern "C" int paintsplash_compile_journal_on_crash(char* out, size_t size) __attribute__((weak));

static void crash_report(int sig, void* address, uintptr_t pc);

#ifndef _WIN32
static void crash_handler(int sig, siginfo_t* si, void* uctx) {
    if (g_crashing.exchange(1) != 0) {
#ifdef __ANDROID__
        if (g_crash_tid.load() != gettid()) {
            timespec ts{0, 100000000};
            for (int i = 0; i < 50; i++) nanosleep(&ts, nullptr);
        }
        sigaction(sig, &g_prev_action[sig], nullptr);
        return;
#else
        _exit(128 + sig);
#endif
    }
#ifdef __ANDROID__
    g_crash_tid = gettid();
#endif
    uintptr_t pc = 0;
#ifdef __ANDROID__
    uintptr_t lr = 0;
#endif
#if defined(__aarch64__) && defined(__APPLE__)
    if (uctx) pc = (uintptr_t)((ucontext_t*)uctx)->uc_mcontext->__ss.__pc;
#elif defined(__aarch64__)
    if (uctx) {
        pc = (uintptr_t)((ucontext_t*)uctx)->uc_mcontext.pc;
#ifdef __ANDROID__
        lr = (uintptr_t)((ucontext_t*)uctx)->uc_mcontext.regs[30];
#endif
    }
#elif defined(__x86_64__) && defined(__APPLE__)
    if (uctx) pc = (uintptr_t)((ucontext_t*)uctx)->uc_mcontext->__ss.__rip;
#elif defined(__x86_64__) && defined(__linux__)
    if (uctx) pc = (uintptr_t)((ucontext_t*)uctx)->uc_mcontext.gregs[REG_RIP];
#endif
#ifdef __ANDROID__
    clear_probe_if_game_crash(sig, pc, lr);
#endif
    crash_report(sig, si->si_addr, pc);
#ifdef __ANDROID__
    // hand the fault to the previous handler (debuggerd writes its tombstone): returning re-executes
    // the faulting instruction; abort() would remove that handler first, so it gets the signal now
    sigaction(sig, &g_prev_action[sig], nullptr);
    if (sig == SIGABRT) tgkill(getpid(), gettid(), sig);
    return;
#else
    _exit(128 + sig);
#endif
}
#endif

static void crash_report(int sig, void* address, uintptr_t pc) {
    log_crash_flush();
    // a crash while compiling a shader or pipeline: noted so the next start leaves it out
    char compiling[128];
    const int compiled = paintsplash_compile_journal_on_crash ? paintsplash_compile_journal_on_crash(compiling, sizeof compiling) : 0;
    uintptr_t a = (uintptr_t)address;
    uintptr_t base = (uintptr_t)PPC_MEM_BASE;
    crash_log_open();
    char buf[512];
    int n;
    if (sig == SIGABRT)  // si_addr means nothing here
        n = snprintf(buf, sizeof buf, "\nCRASH: signal %d (abort)\n", sig);
    else if (a >= base && a < base + 0x100000000ull)
        n = snprintf(buf, sizeof buf, "\nCRASH: signal %d at guest address %08X\n", sig, (unsigned)(a - base));
    else
        n = snprintf(buf, sizeof buf, "\nCRASH: signal %d at host address %p\n", sig, address);
    crash_write(buf, n);
    crash_log_details();
    {
        char pn[200];
        int k = platform::process_numbers(pn, sizeof pn);
        crash_write("  process: ", 11);
        crash_write(pn, k);
        crash_write("\n", 1);
    }
    crash_write(compiling, compiled);
    // the faulting instruction and the module holding it (a GPU driver, a Vulkan layer, the game code)
    char where[384];
    if (pc) {
        where[describe_host(where, sizeof where, pc)] = 0;
        n = snprintf(buf, sizeof buf, "  host pc %p%s\n", (void*)pc, where);
        crash_write(buf, std::min<int>(n, sizeof buf - 1));
    }
    if (sig != SIGABRT && !(a >= base && a < base + 0x100000000ull) && describe_host(where, sizeof where, a)) {
        n = snprintf(buf, sizeof buf, "  fault address %p%s\n", address, where);
        crash_write(buf, std::min<int>(n, sizeof buf - 1));
    }
    Cpu* c = threads::current();
    if (c) {
        n = snprintf(buf, sizeof buf, "  guest lr=%08X ctr=%08X cr=%08X\n", c->lr, c->ctr, ppc_mfcr(c));
        crash_write(buf, n);
        for (int i = 0; i < 32; i += 8) {
            n = snprintf(buf, sizeof buf, "  r%-2d %08X %08X %08X %08X %08X %08X %08X %08X\n", i, c->r[i], c->r[i + 1],
                         c->r[i + 2], c->r[i + 3], c->r[i + 4], c->r[i + 5], c->r[i + 6], c->r[i + 7]);
            crash_write(buf, n);
        }
        // guest memory at registers that point into game data (heaps, objects, the stack): 128 bytes
        // each, so a crash in game code shows the state it read (e.g. a heap that ran out). The whole
        // guest address space is mapped readable (core.cpp), so these reads can't fault.
        uint32_t dumped[12];
        int nd = 0;
        for (int i = 0; i < 32 && nd < 12; i++) {
            if (i == 2 || i == 13) continue;  // the game's constant and small-data areas: always the same
            uint32_t v = c->r[i] & ~3u;
            if (v < 0x10000000u || v >= 0x80000000u) continue;
            bool seen = false;
            for (int k = 0; k < nd; k++) seen |= dumped[k] == v;
            if (seen) continue;
            dumped[nd++] = v;
            n = snprintf(buf, sizeof buf, "  memory at r%d (%08X):\n", i, v);
            crash_write(buf, n);
            for (uint32_t o = 0; o < 128; o += 32) {
                n = snprintf(buf, sizeof buf, "    +%02X %08X %08X %08X %08X %08X %08X %08X %08X\n", o, ld32(v + o),
                             ld32(v + o + 4), ld32(v + o + 8), ld32(v + o + 12), ld32(v + o + 16), ld32(v + o + 20),
                             ld32(v + o + 24), ld32(v + o + 28));
                crash_write(buf, n);
            }
        }
        // guest return chain (back-chain words on the guest stack)
        crash_write("  guest call chain:", 19);
        uint32_t sp = c->r[1];
        for (int i = 0; i < 24 && sp >= 0x10000000u && sp < 0xF0000000u; i++) {
            uint32_t prev = ld32(sp);
            if (!prev || prev <= sp || prev - sp > 0x100000u) break;
            n = snprintf(buf, sizeof buf, " %08X", ld32(prev + 4));
            crash_write(buf, n);
            sp = prev;
        }
        crash_write("\n", 1);
    }
    exception_report::note(g_crash_fd, crash_ring_out);
    crash_write("  host backtrace:\n", 18);
    platform::print_backtrace(g_crash_fd);
    crash_write("\n--- last log lines ---\n", 24);
    log_ring_write(g_crash_fd, crash_ring_out);
    crash_log_close();
    if (g_ppc_trace) {
        FILE* f = fopen("trace_dump.txt", "w");
        if (f) { trace_dump(f, 3000); fclose(f); crash_write("[trace] wrote trace_dump.txt\n", 29); }
    }
}

static void install_crash_handler() {
#ifdef _WIN32
    g_crash_redactor.initialize(getenv("USERPROFILE"), getenv("USERNAME"));
#else
    g_crash_redactor.initialize(getenv("HOME"), getenv("USER"));
#endif
#ifdef __ANDROID__
    if (const char* v = getenv("PAINTSPLASH_GPU_DRIVER_PROBE"); v && *v && strlen(v) < sizeof g_driver_probe)
        memcpy(g_driver_probe, v, strlen(v) + 1);
    if (const char* v = getenv("PAINTSPLASH_GPU_DRIVER_LIB"); v && *v && strlen(v) < sizeof g_driver_lib)
        memcpy(g_driver_lib, v, strlen(v) + 1);
    capture_dir_tail(getenv("PAINTSPLASH_GPU_DRIVER_DIR"), g_driver_dir_tail, sizeof g_driver_dir_tail);
    capture_dir_tail(getenv("PAINTSPLASH_GPU_HOOK_DIR"), g_hook_dir_tail, sizeof g_hook_dir_tail);
    crash_cache_driver_maps();
#endif
    if (const char* v = getenv("PAINTSPLASH_APP_VERSION")) {
        std::string s;
        for (const char* p = v; *p && s.size() < 16; p++)
            if (isalnum((unsigned char)*p) || *p == '.' || *p == '-') s += *p;
        if (!s.empty()) snprintf(g_crash_name, sizeof g_crash_name, "captures/paintsplash_%s_%%Y%%m%%d-%%H%%M%%S.log", s.c_str());
    }
#ifdef _WIN32
    platform::on_fault(crash_report);
#else
#ifndef __ANDROID__
    static char altstack[1 << 16];
    stack_t ss{};
    ss.ss_sp = altstack;
    ss.ss_size = sizeof altstack;
    sigaltstack(&ss, nullptr);
#endif
    struct sigaction sa{};
    sa.sa_sigaction = crash_handler;
    sa.sa_flags = SA_SIGINFO | SA_ONSTACK;
    // SIGABRT too: aborts in a GPU driver (issue #30) or fatal() get a log of their own (then the previous
    // handler, debuggerd, as for the others)
    for (int sig : {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT}) sigaction(sig, &sa, &g_prev_action[sig]);
#endif
}

static void init_data_imports() {
    uint32_t alloc = 0, alloc_ex = 0, free_ = 0;
    uint32_t iob = 0, fopen_max = 0, atexit_cleanup = 0, stdio_cleanup = 0, cpp_init = 0, cpp_cleanup = 0;
    for (unsigned i = 0; i < g_recomp_import_count; i++) {
        const RecompImport& im = g_recomp_imports[i];
        if (im.is_func) continue;
        std::string n = im.name;
        if (n == "MEMAllocFromDefaultHeap") alloc = im.addr;
        else if (n == "MEMAllocFromDefaultHeapEx") alloc_ex = im.addr;
        else if (n == "MEMFreeToDefaultHeap") free_ = im.addr;
        else if (n == "__gh_FOPEN_MAX") fopen_max = im.addr;
        else if (n == "_iob") iob = im.addr;
        else if (n == "__atexit_cleanup") atexit_cleanup = im.addr;
        else if (n == "__stdio_cleanup") stdio_cleanup = im.addr;
        else if (n == "__cpp_exception_init_ptr") cpp_init = im.addr;
        else if (n == "__cpp_exception_cleanup_ptr") cpp_cleanup = im.addr;
        else if (n == "environ") st32(im.addr, im.addr + 0x10);  // empty environment list
    }
    mem_init_data_imports(alloc, alloc_ex, free_);
    ghs_init_data_imports(iob, fopen_max, atexit_cleanup, stdio_cleanup, cpp_init, cpp_cleanup);
}

static LoadedModule g_module;
static uint32_t g_argv;

void boot_runtime() {
    clock_gettime(CLOCK_MONOTONIC, &g_boot_time);
    install_crash_handler();
    crash_info::capture_env();
    mem::init();

    LoadedModule& m = g_module;
    std::string rpx = gameid::game_rpx_path(config::game_dir);
    packs::init(config::game_dir);  // our patches: changed code (compiled with them) and data
    if (!load_rpx(rpx, m)) fatal("cannot load %s", rpx.c_str());
    packs::apply_memory();
    std::string err;
    if (!recomp::load_game_code(gameid::game_rpx_path(config::game_dir), config::code_dir, err)) fatal("game code: %s", err.c_str());
    if (m.entry != g_recomp_entry_point) fatal("%s does not match the recompiled code", rpx.c_str());
    release::select_id(gameid::dump_release(release::id(), gameid::title_id(config::game_dir)));
    LOG("[boot] game release: %s", release::name());
    LOG("[boot] %s (%s)", build::version(), build::commit());
    LOG("[boot] loaded %s: entry %08X sda %08X sda2 %08X data end %08X", rpx.c_str(), m.entry, m.sda_base, m.sda2_base,
        m.data_end);
    {
        char t[96];
        snprintf(t, sizeof t, "release %s (entry %08X)", release::name(), m.entry);
        crash_info::set("game", t);
    }

    dispatch::init();
    exception_report::sink.store(+[](const char* message) noexcept {
        LOG("[runtime error] %s", message);
    }, std::memory_order_release);
    init_data_imports();
    mem_setup_heaps(m.data_end, m.mem2_end);
    threads::init(m);

    g_argv = mem::runtime_alloc(16);
    uint32_t arg0 = mem::runtime_alloc(16);
    mem::write_cstr(arg0, gameid::game_rpx_name(config::game_dir).c_str(), 16);
    st32(g_argv, arg0);
    crash_info::index_functions();  // game functions in crash logs
}

void start_game_thread() {
    std::thread([] {
        threads::run_main(g_module, 1, g_argv);
        LOG("[boot] game main thread returned");
        end_process(0);
    }).detach();
}
