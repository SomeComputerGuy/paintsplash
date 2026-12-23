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
#endif
#ifdef ENABLE_VULKAN
namespace gfx {
const char* driver_info();  // vk/vk_window.h
const char* gpu_name();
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
#include "gameid.h"
#include "release.h"
#if defined(_WIN32) || defined(__APPLE__)
#include <pthread.h>
#else
#include <sys/prctl.h>
#endif
#ifdef PAINTSPLASH_DEVICE_RECOMP
#include "recomp/loader.h"
#endif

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
#endif

static void crash_write(const char* buf, int n) {
    if (n <= 0) return;
    write(2, buf, n);
    if (g_crash_fd >= 0) write(g_crash_fd, buf, n);
#ifdef __ANDROID__
    __android_log_write(ANDROID_LOG_ERROR, "paintsplash", buf);
#endif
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

extern "C" void paintsplash_compile_journal_on_crash() __attribute__((weak));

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
#if defined(__aarch64__) && defined(__APPLE__)
    if (uctx) pc = (uintptr_t)((ucontext_t*)uctx)->uc_mcontext->__ss.__pc;
#elif defined(__aarch64__)
    if (uctx) pc = (uintptr_t)((ucontext_t*)uctx)->uc_mcontext.pc;
#elif defined(__x86_64__) && defined(__linux__)
    if (uctx) pc = (uintptr_t)((ucontext_t*)uctx)->uc_mcontext.gregs[REG_RIP];
#endif
    crash_report(sig, si->si_addr, pc);
#ifdef __ANDROID__
    // hand the fault to the previous handler (debuggerd writes its tombstone): returning re-executes
    // the faulting instruction
    sigaction(sig, &g_prev_action[sig], nullptr);
    return;
#else
    _exit(128 + sig);
#endif
}
#endif

static void crash_report(int sig, void* address, uintptr_t pc) {
    log_crash_flush();
    // a crash while compiling a shader or pipeline: noted so the next start leaves it out
    if (paintsplash_compile_journal_on_crash) paintsplash_compile_journal_on_crash();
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
    crash_write("  host backtrace:\n", 18);
    platform::print_backtrace(g_crash_fd);
    exception_report::note(g_crash_fd, crash_ring_out);
    crash_write("\n--- last log lines ---\n", 24);
    log_ring_write(g_crash_fd, crash_ring_out);
    crash_log_close();
    if (g_ppc_trace) {
        FILE* f = fopen("trace_dump.txt", "w");
        if (f) { trace_dump(f, 3000); fclose(f); crash_write("[trace] wrote trace_dump.txt\n", 29); }
    }
}

static void install_crash_handler() {
    if (const char* v = getenv("PAINTSPLASH_APP_VERSION")) {
        std::string s;
        for (const char* p = v; *p && s.size() < 16; p++)
            if (isalnum((unsigned char)*p) || *p == '.' || *p == '-') s += *p;
        if (!s.empty()) snprintf(g_crash_name, sizeof g_crash_name, "captures/paintsplash_%s_%%Y%%m%%d-%%H%%M%%S.log", s.c_str());
    }
#ifdef _WIN32
    platform::on_fault(crash_report);
#else
    static char altstack[1 << 16];
    stack_t ss{};
    ss.ss_sp = altstack;
    ss.ss_size = sizeof altstack;
    sigaltstack(&ss, nullptr);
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
#ifdef PAINTSPLASH_DEVICE_RECOMP
    packs::init(config::game_dir);  // mod packs: patched code (compiled with them) and data
    if (!load_rpx(rpx, m)) fatal("cannot load %s", rpx.c_str());
    packs::apply_memory();
    std::string err;
    if (!recomp::load_game_code(gameid::game_rpx_path(config::game_dir), config::code_dir, err)) fatal("game code: %s", err.c_str());
#else
    if (!load_rpx(rpx, m)) fatal("cannot load %s", rpx.c_str());
#endif
    if (m.entry != g_recomp_entry_point) fatal("%s does not match the recompiled code", rpx.c_str());
    mem::set_game_loaded();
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
    if (!dispatch::seal_native_text()) LOG("[boot] dispatch seal failed");
    else if (!dispatch::native_text_sealed()) LOG("[boot] dispatch seal not in effect");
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

#ifdef ENABLE_METAL
int main(int argc, char** argv) {
    bool warm_shaders = false;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--game") && i + 1 < argc) config::game_dir = argv[++i];
        else if (!strcmp(argv[i], "--save") && i + 1 < argc) config::save_dir = argv[++i];
        else if (!strcmp(argv[i], "--trace")) g_trace_hle = true;
        else if (!strcmp(argv[i], "--warm-shaders")) warm_shaders = true;
    }
    boot_runtime();
    // the game runs on its own threads; the process main thread belongs to the window system
    gfx::init();
    if (warm_shaders) {
        // compile the shader head start once (fills the macOS Metal shader cache), then quit
        int gfx_headstart_warm();
        return gfx_headstart_warm();
    }
    start_game_thread();
    gfx::run_main_loop();
    return 0;
}
#endif
