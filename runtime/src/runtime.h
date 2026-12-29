// Internal runtime API shared by the loader, dispatcher, threads and HLE libraries.
#pragma once
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <string>
#include <vector>

#include "guest_map.h"
#include "ppc.h"
#include "exception_report.h"

// ---- guest memory layout ----
namespace mem {
constexpr uint32_t kMem2Start = 0x10000000;   // app data + heap (MEM2)
constexpr uint32_t kMem2End = guestmap::kMem2DefaultEnd;
constexpr uint32_t kRuntimeStart = 0x60000000; // runtime-owned guest objects (stacks, OS structs)
constexpr uint32_t kRuntimeEnd = 0x70000000;
constexpr uint32_t kHostStart = 0x68000000;    // ... of them host-only (not part of save states)
constexpr uint32_t kFixedStart = 0x6FFF0000;   // fixed slots for small buffers the guest may keep pointers to
constexpr uint32_t kFixedSize = 0x10000;
constexpr uint32_t kFgBucket = 0xE0000000;     // foreground bucket
constexpr uint32_t kFgBucketSize = 0x02800000;
constexpr uint32_t kMem1 = 0xF4000000;         // MEM1, 32 MiB
constexpr uint32_t kMem1Size = 0x02000000;
constexpr uint32_t kHleFuncBase = guestmap::kHleFuncBase;

void init();
// bump allocator for runtime-owned guest memory (never freed). Guest-visible objects (the game may
// keep pointers to them) go through runtime_alloc and are part of save states; scratch memory that
// only host code uses (shader copies, service thread stacks) through host_alloc.
uint32_t runtime_alloc(uint32_t size, uint32_t align = 16);
uint32_t host_alloc(uint32_t size, uint32_t align = 16);
uint32_t runtime_top();
struct AllocRec { uint32_t addr, size; uint64_t tag; };
void adopt_runtime_objects(uint32_t top, const std::vector<AllocRec>& recs);
std::vector<AllocRec> runtime_alloc_log();  // sorted by address
inline uint8_t* ptr(uint32_t ea) { return PPC_MEM_BASE + ea; }
inline uint32_t guest(const void* p) { return (uint32_t)((const uint8_t*)p - PPC_MEM_BASE); }
std::string read_cstr(uint32_t ea);
void write_cstr(uint32_t ea, const std::string& s, uint32_t max);
}  // namespace mem

// ---- loader ----
struct LoadedModule {
    uint32_t entry;
    uint32_t sda_base;   // r13
    uint32_t sda2_base;  // r2
    uint32_t stack_size;
    uint32_t data_end;   // end of .bss: first free MEM2 address
    uint32_t mem2_end = mem::kMem2End;
};
bool load_rpx(const std::string& path, LoadedModule& out);

// ---- dispatch ----
namespace dispatch {
void init();
// register a host function callable from guest code; returns its guest address
uint32_t register_host(PpcFunc fn, const char* name);
void set(uint32_t addr, PpcFunc fn);
PpcFunc lookup(uint32_t addr);
uint32_t containing(uint32_t addr);  // entry of the game function containing addr (0: none)
// save states: host functions by name, and one put at a given address (a state's own layout)
PpcFunc host_by_name(const std::string& name);
void place_host(uint32_t addr, PpcFunc fn, const std::string& name);
struct HostName {
    const char* name;
    HostName(const char* name, PpcFunc fn);
};
}  // namespace dispatch

// call a guest function from host code (on the current guest thread)
uint32_t guest_call(Cpu* c, uint32_t fn, std::initializer_list<uint32_t> args = {});
float guest_call_f32(Cpu* c, uint32_t fn, std::initializer_list<uint32_t> args = {});
uint32_t guest_call_preserving(Cpu* c, uint32_t fn, std::initializer_list<uint32_t> args = {});

struct GuestVolatileGuard {
    Cpu* c;
    uint32_t r0;
    uint32_t r[10];
    double f_ps0[14];
    double f_ps1[14];
    uint8_t cr[32];
    uint8_t xer_so, xer_ov, xer_ca, xer_bc;
    uint32_t fpscr;
    uint32_t gqr[8];
    uint32_t res_addr, res_val;
    explicit GuestVolatileGuard(Cpu* cpu);
    ~GuestVolatileGuard();
    GuestVolatileGuard(const GuestVolatileGuard&) = delete;
    GuestVolatileGuard& operator=(const GuestVolatileGuard&) = delete;
};

// ---- threads ----
// Per-core scheduling: like the hardware, only one guest thread runs on each emulated core at a
// time, chosen by priority. Code that blocks the host thread (waits, sleeps, I/O) runs inside a
// BlockingScope so other threads on the core can run meanwhile.
namespace threads {
void block_begin();   // give up the core
void block_end();     // take it back (waits for a turn)
bool ensure_core();   // service threads entering guest code; true if the core was taken
void release_core();
void set_service_core(uint32_t core);
int disable_interrupts();
void restore_interrupts(Cpu* c, int prev);
void report_sched();  // log per-thread core usage
void dump_state();
}  // namespace threads
struct BlockingScope {
    BlockingScope() { threads::block_begin(); }
    ~BlockingScope() { threads::block_end(); }
    BlockingScope(const BlockingScope&) = delete;
};

namespace threads {
void init(const LoadedModule& m);
void run_main(const LoadedModule& m, int argc, uint32_t argv);  // does not return until the game exits
Cpu* current();          // Cpu of the calling host thread (null if not a guest thread)
uint32_t current_thread();  // guest OSThread* of the calling thread
// a Cpu + guest stack for host-created threads that need to call guest code (alarms, audio)
Cpu* make_service_cpu(const char* name, uint32_t stack_size = 0x10000);
// service threads bracket their guest work (callbacks, guest memory access) with these, so a save
// state can wait until they are idle; service_begin blocks while the game is frozen
void service_begin();
void service_end();
// a blocking sleep that counts as parked for save states (OSSleepTicks, GX2WaitForVsync)
void park_sleep_until(std::chrono::steady_clock::time_point t,
                      bool precise = false, void (*before_resume)() = nullptr);
bool park_wait_until(std::mutex& m, std::condition_variable& cv,
                     std::chrono::steady_clock::time_point deadline,
                     bool (*pred)(void*), void* ctx);

// ---- save states (savestate.cpp) ----
// Freeze every other guest thread at a parked point; the caller (the game's main thread, between
// frames) gives up its core meanwhile. False (and `busy` names the culprits) if they did not all
// park within the timeout; thaw() must be called either way.
// entry_mode: threads still running after entry_after_ms park at a guest function entry
// (1: any such thread, 2: only at the place a loaded snapshot has them)
bool quiesce(int timeout_ms, std::string& busy, int entry_mode = 0, int entry_after_ms = 0);
void thaw();
}  // namespace threads

// ---- time ----
namespace timebase {
constexpr uint64_t kTicksPerSec = 62156250ull;  // Espresso bus clock / 4
uint64_t now();  // host ticks since boot (monotonic; host-side timing)
// guest-visible time (OSGetTime, mftb, alarms): host time plus an offset that a loaded save state
// sets so the guest's clock continues from the moment it was saved
uint64_t guest_now();
uint64_t simulation_now();
uint64_t to_guest(uint64_t host_ticks);
uint64_t to_host(uint64_t guest_ticks);
void set_guest_now(uint64_t guest_ticks);
void stand_still(bool on);
}

// ---- HLE registration ----
struct HleReg {
    const char* lib;
    const char* name;
    PpcFunc fn;
    HleReg(const char* l, const char* n, PpcFunc f);
};
PpcFunc hle_find(const char* lib, const char* name);  // null if not implemented
uint32_t mem_default_alloc(uint32_t size, int32_t align);
void mem_default_free(uint32_t p);
void mem_on_swap();
void mem_on_leave();
void mem_restored();
void ghs_os_mutex_init(uint32_t addr);
void ghs_os_mutex_lock(uint32_t addr);
void ghs_os_mutex_unlock(uint32_t addr);
void ghs_init_data_imports(uint32_t iob, uint32_t fopen_max, uint32_t atexit, uint32_t stdio, uint32_t cpp_init, uint32_t cpp_cleanup);
void ghs_ss_save(uint8_t* saved);
void ghs_ss_load(const uint8_t* saved);
void ghs_cpp_exception_init_thread(Cpu* c, uint32_t thread);
void ghs_cpp_exception_cleanup_thread(Cpu* c, uint32_t thread);
void ghs_run_atexit_cleanup(Cpu* c, int status);
void ghs_run_stdio_cleanup(Cpu* c);
void ghs_run_exit_cleanup(Cpu* c, int status);
[[noreturn]] void ghs_exit(Cpu* c, int status);

struct HlePassThrough {};
struct ThreadRetire : HlePassThrough {};
struct GuestExit : HlePassThrough { uint32_t value; };
#define HLE(lib, name)                                                        \
    static void hle_impl_##lib##_##name(Cpu* c);                               \
    extern "C" void imp_##lib##_##name(Cpu* c) {                               \
        exception_report::boundary<HlePassThrough>("HLE " #lib "." #name, [&] { \
            hle_impl_##lib##_##name(c);                                       \
        });                                                                  \
    }                                                                        \
    static HleReg hle_reg_##lib##_##name(#lib, #name, imp_##lib##_##name);       \
    static void hle_impl_##lib##_##name(Cpu* c)

// argument helpers (PPC SysV ABI)
inline uint32_t arg(Cpu* c, int i) { return c->r[3 + i]; }
inline uint64_t arg64(Cpu* c, int reg) { return ((uint64_t)c->r[reg] << 32) | c->r[reg + 1]; }  // reg = first of pair
inline void ret(Cpu* c, uint32_t v) { c->r[3] = v; }
inline void ret64(Cpu* c, uint64_t v) { c->r[3] = (uint32_t)(v >> 32); c->r[4] = (uint32_t)v; }

// ---- logging ----
extern bool g_trace_hle;
void log_msg(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
[[noreturn]] void fatal(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
#define LOG(...) log_msg(__VA_ARGS__)
bool log_flush();
extern void (*g_before_end)();
[[noreturn]] void end_process(int status);
void log_crash_flush();
void log_ring_write(int fd, void (*out)(int, const char*, size_t));
#define TRACE(...) do { if (g_trace_hle) log_msg(__VA_ARGS__); } while (0)
std::string guest_backtrace(const Cpu* c, int max_frames = 8);

uint32_t system_language();

// ---- configuration ----
namespace config {
extern std::string game_dir;   // extracted game root (contains code/, content/, meta/)
extern std::string save_dir;   // host directory for save data
extern std::string cache_dir;  // host directory for shader caches ("" = platform default)
extern std::string code_dir;
extern std::string packs_dir;
}

// ---- boot (main.cpp) ----
void boot_runtime();       // memory, executable, OS layer; fatal on error
void start_game_thread();  // runs the game's entry point on its own thread (exits the process when it returns)
