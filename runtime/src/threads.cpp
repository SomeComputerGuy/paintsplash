// Guest threads run on host pthreads. OS synchronization objects live in guest
// memory (the game allocates them) and are backed by host objects keyed by
// their guest address.
#include <pthread.h>
#include <sched.h>
#include <unistd.h>

#include <algorithm>
#include <cstring>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <map>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include "frame_log.h"
#include "platform.h"
#include "runtime.h"
#include "game_clock.h"
#include "scheduler_tick.h"
#include "short_wait.h"
#include "native_quiescence_audit.h"
#include "savestate.h"
#include "state_metadata_validation.h"
#include "no_destroy.h"
#include "rendezvous.h"
#include "hle/os_time.h"
#include "packs.h"
#include "fixed_seed.h"
#include "thread_chain.h"

static void wake_timed_events();
static void set_timed_still(bool on);

// ---------------------------------------------------------------- time
namespace timebase {
static const auto g_boot = std::chrono::steady_clock::now();
static inline uint64_t ns_to_ticks(uint64_t ns) {
    uint64_t q = (uint64_t)(((unsigned __int128)ns * 1989ull) >> 8);
    return q / 125ull;
}
uint64_t now() {
    auto ns = (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - g_boot).count();
    return ns_to_ticks(ns);
}
static std::atomic<int64_t> g_guest_offset{0};
static std::atomic<uint64_t> g_still{0};
static std::atomic<uint64_t> g_still_at{0};
static uint64_t running_now() {
    if (!game_clock::shifted()) return now();
    const auto s = game_clock::sample();
    const auto boot = std::chrono::duration_cast<std::chrono::nanoseconds>(g_boot.time_since_epoch()).count();
    return ns_to_ticks((uint64_t)(s.guest - boot));
}
uint64_t simulation_now() {
    if (const uint64_t at = g_still_at.load(std::memory_order_acquire)) return at;
    return running_now() - g_still.load(std::memory_order_acquire);
}
void stand_still(bool on) {
    const uint64_t at = g_still_at.load();
    if (on && !at) g_still_at.store(std::max<uint64_t>(running_now() - g_still.load(), 1));
    if (!on && at) {
        g_still.store(running_now() - at);
        g_still_at.store(0);
    }
    set_timed_still(on);
}
uint64_t guest_now() { return simulation_now() + (uint64_t)g_guest_offset.load(std::memory_order_relaxed); }
uint64_t to_guest(uint64_t host_ticks) { return host_ticks + (uint64_t)g_guest_offset.load(std::memory_order_relaxed); }
uint64_t to_host(uint64_t guest_ticks) { return guest_ticks - (uint64_t)g_guest_offset.load(std::memory_order_relaxed); }
void set_guest_now(uint64_t guest_ticks) { g_guest_offset = (int64_t)(guest_ticks - simulation_now()); }
}  // namespace timebase

extern "C" uint64_t ppc_timebase(void) { return timebase::guest_now(); }

static std::chrono::nanoseconds ticks_to_ns(uint64_t t) {
    return std::chrono::nanoseconds((int64_t)((unsigned __int128)t * 1000000000ull / timebase::kTicksPerSec));
}

static void add_still(std::chrono::steady_clock::time_point& tp, uint64_t& still) {
    const uint64_t s = timebase::g_still.load();
    tp += ticks_to_ns(s - still);
    still = s;
}

// ---------------------------------------------------------------- OSThread
// Offsets into the guest OSThread structure (see Cemu coreinit_Thread.h)
namespace osthread {
constexpr uint32_t kSize = 0x6A0;
constexpr uint32_t kState = 0x324;
constexpr uint32_t kAttr = 0x325;
constexpr uint32_t kId = 0x326;
constexpr uint32_t kSuspend = 0x328;
constexpr uint32_t kEffPrio = 0x32C;
constexpr uint32_t kBasePrio = 0x330;
constexpr uint32_t kExitValue = 0x334;
constexpr uint32_t kStackBase = 0x394;
constexpr uint32_t kStackEnd = 0x398;
constexpr uint32_t kEntry = 0x39C;
constexpr uint32_t kSpecific = 0x57C;
constexpr uint32_t kName = 0x5C0;
constexpr uint32_t kAffinity = 0x304;
enum State : uint8_t { NONE = 0, READY = 1, RUNNING = 2, WAITING = 4, MORIBUND = 8 };
}  // namespace osthread

struct HMutex;
struct HEvent;

struct HostThread {
    uint32_t guest = 0;
    Cpu cpu{};
    std::mutex m;
    std::condition_variable cv;
    int suspend = 1;
    std::atomic<bool> initialized{false};
    std::atomic<bool> started{false};
    std::atomic<bool> exited{false};
    uint32_t exit_value = 0;
    uint32_t entry = 0, argc = 0, argv = 0;
    uint32_t core = 1;  // emulated core this thread is bound to (for OSGetCoreId)
    pthread_t pt{};
    bool pt_joinable = false;
    // scheduling
    int prio = 16;            // lower runs first; service threads (alarms, audio) use -1
    bool holds_core = false;
    bool below_runs = false;
    bool queued = false;
    std::condition_variable turn;
    uint32_t held_core = 0;   // core actually held (affinity may change while holding)
    int irq_off = 0;          // OSDisableInterrupts: no preemption
    bool service = false;
    // statistics
    std::chrono::steady_clock::time_point acquired;
    std::atomic<uint64_t> held_ns{0}, wait_ns{0};
    bool has_self = false;
    pthread_t self{};
    uint64_t last_cpu_us = 0;
    bool is_main = false;
    bool extra_core = false;
    // save states: whether the thread is parked at a point where its whole state is its Cpu plus
    // guest memory plus the HLE objects (see park_wait)
    std::atomic<int> wst{0};   // kRunning, kParked or kRequester
    std::atomic<bool> unparking{false};
    uint8_t wait_kind = 0;     // WaitKind of the park
    uint32_t wait_obj = 0;     // guest address of the object waited on
    std::atomic<bool> woken{false};  // wakeup token of OSWaitEvent / OSSleepThread (guarded by the object's mutex)
    // loading a save state: park at this function entry (thread saved there, see try_entry_park)
    bool has_target = false;
    uint32_t tgt_fn = 0, tgt_r1 = 0, tgt_lr = 0;
    // loading a save state saved elsewhere ("rebuild"): the thread leaves its host stack (retire:
    // ThreadRetire thrown at its park) and enters the saved call chain again (see rebuild_run)
    std::atomic<bool> retire{false};
    std::mutex* park_m = nullptr;                 // the wait it is parked in (woken to retire)
    std::condition_variable* park_cv = nullptr;
    int fate = 0;                                 // FateNone, then after retiring: FateWait, FateRebuild, FateDrop
    bool unwound = false;                         // retired: its host stack is gone (guarded by m)
    std::vector<uint32_t> chain;                  // saved return addresses, outermost first
    uint32_t chain_root = 0, chain_final = 0;     // the function entered first; the innermost callee
    size_t chain_pos = 0;
    uint32_t jump_ctr = 0; bool jump_valid = false;
    bool resuming = false;                        // entering the chain (ppc_entry)
    uint32_t forward_to = 0;                      // after the chain: the function to enter (not one on the way)
    bool rejoin = false;                          // re-entering its saved wait: registered there already
    threads::ShortWaits quick;
    struct MutexCacheEntry { uint32_t addr = 0; HMutex* mx = nullptr; };
    struct EventCacheEntry { uint32_t addr = 0; HEvent* ev = nullptr; };
    MutexCacheEntry mx_cache[16];
    MutexCacheEntry fmx_cache[16];
    EventCacheEntry ev_cache[16];
    bool woken_from_own_core = false;
    uint8_t stage = 0;
    bool pending_exit = false;
};
// fates of a retired thread
enum Fate { FateNone, FateWait, FateRebuild, FateDrop };
enum WaitState { kRunning = 0, kParked = 1, kRequester = 2 };
enum WaitKind : uint8_t { W_NONE, W_MUTEX, W_EVENT, W_MSG_SEND, W_MSG_RECV, W_SLEEPQ, W_JOIN, W_RDV, W_SLEEP, W_SERVICE, W_ENTRY, W_SEMA };

// core from an affinity mask (bit0 = core 0, bit1 = core 1, bit2 = core 2); fallback if none set
static uint32_t core_from_affinity(uint32_t mask, uint32_t fallback) {
    mask &= 7;
    if (!mask || mask == 7) return fallback;
    return (uint32_t)__builtin_ctz(mask);
}

bool g_trace_msg = getenv("PAINTSPLASH_TRACE_MSG") != nullptr;
static std::mutex g_threads_mutex;
static std::unordered_map<uint32_t, HostThread*> g_threads;  // by guest OSThread*
static thread_local HostThread* t_self = nullptr;
static thread_local Cpu* t_cpu = nullptr;
static uint32_t g_sda_base, g_sda2_base;
static uint16_t g_next_id = 1;

namespace threads {
Cpu* current() { return t_cpu; }
uint32_t current_thread() { return t_self ? t_self->guest : 0; }
}  // namespace threads

static constexpr uint32_t kMaxCores = 4;

// The game has a second drawing worker, gfx::dr::Manager(1), that it never uses on the Wii U. With this setting it
// runs on a core of its own (3); the game goes on seeing core 2, whose places in its lists of three are free.
static bool extra_thread_enabled() {
    static const bool on = [] {
        const char* e = getenv("PAINTSPLASH_EXTRA_THREAD");
        return e && atoi(e) != 0;
    }();
    return on;
}

static constexpr std::string_view kFirstWorkerName = "gfx::dr::Manager(0)";
static constexpr std::string_view kExtraWorkerName = "gfx::dr::Manager(1)";

static uint32_t guest_core_id(const HostThread* t) {
    if (!t) return 1u;
    return t->core >= 3u ? 2u : t->core;
}

volatile int g_core_preempt[kMaxCores];
// The device-recompiled code reads the running thread's copy (Cpu::preempt, one load from the Cpu at
// hand): whatever sets a core's flag sets it in its owner's Cpu too, and the slow path (ppc_entry)
// refreshes the thread's copy from the flags when it is done.
static inline void set_cpu_preempt(Cpu& c, bool v) { __atomic_store_n(&c.preempt, (uint32_t)v, __ATOMIC_RELAXED); }

struct CoreSched {
    std::mutex m;
    HostThread* owner = nullptr;
    std::deque<HostThread*> ready;  // FIFO among equal priorities
    bool contended = false;
};
static NoDestroy<CoreSched[kMaxCores]> g_sched_store;
static CoreSched (&g_sched)[kMaxCores] = g_sched_store.value;
static NoDestroy<threads::SchedulerTick> g_tick_store;
static threads::SchedulerTick& g_tick = g_tick_store.value;

static HostThread* best_ready(CoreSched& k) {  // k.m held
    HostThread* b = nullptr;
    for (HostThread* t : k.ready)  // priority, then those not parked, then FIFO
        if (!b || t->prio < b->prio || (t->prio == b->prio && b->wst.load() == kParked && t->wst.load() != kParked)) b = t;
    return b;
}

static void wake_ready(CoreSched& k) {  // k.m held
    for (HostThread* t : k.ready) t->turn.notify_one();
}

static void note_contention(CoreSched& k) {  // k.m held
    bool on = false;
    if (k.owner)
        for (HostThread* t : k.ready) on |= t->queued && t->prio <= k.owner->prio;
    if (on == k.contended) return;
    k.contended = on;
    g_tick.ready_delta(on ? 1 : -1);
}

static void sched_tick_thread();
static void mem_watch_thread();

// diagnostics for stalls: where every guest thread is
static void log_all_threads() {
    std::lock_guard<std::mutex> lk(g_threads_mutex);
    for (auto& [g, t] : g_threads)
        LOG("[sched]   thread \"%s\" core %u prio %d %s lr %08X r3 %08X r31 %08X", mem::read_cstr(ld32(t->guest + osthread::kName)).c_str(),
            t->core, t->prio, t->holds_core ? "running" : "waiting/blocked", t->cpu.lr, t->cpu.r[3], t->cpu.r[31]);
}

// save states: threads that do not reach an HLE wait (pollers) park at a guest function entry.
// 0 off, 1 any thread may (saving), 2 only threads at their saved place (loading)
static std::atomic<int> g_entry_parks{0};
static bool entry_can_park(HostThread* t, uint32_t fn);
static void park_here(HostThread* t, uint32_t fn);

static void note_contention() {
    for (CoreSched& k : g_sched) {
        std::lock_guard<std::mutex> lk(k.m);
        note_contention(k);
        wake_ready(k);
    }
}

static const bool g_sched_stats = getenv("PAINTSPLASH_SCHED_STATS") != nullptr;

static void core_wait(HostThread* t, std::unique_lock<std::mutex>& lk, uint32_t fn, bool park) {
    static std::once_flag tick;
    std::call_once(tick, [] {
        std::thread(sched_tick_thread).detach();
        if (getenv("PAINTSPLASH_WATCH_MEM")) std::thread(mem_watch_thread).detach();
    });
    std::chrono::steady_clock::time_point start{};
    bool has_start = false;
    if (g_sched_stats) {
        start = std::chrono::steady_clock::now();
        has_start = true;
    }
    bool warned = false;
    t->queued = false;
    for (;;) {
        if (park || (fn && g_entry_parks.load())) {
            lk.unlock();
            if (park || entry_can_park(t, fn)) {
                park = false;
                lk.lock();
                t->queued = false;
                note_contention(g_sched[t->held_core]);
                lk.unlock();
                try {
                    park_here(t, fn);
                } catch (const ThreadRetire&) {
                    std::lock_guard<std::mutex> l(g_sched[t->held_core].m);
                    std::erase(g_sched[t->held_core].ready, t);
                    throw;
                }
                if (g_sched_stats) { start = std::chrono::steady_clock::now(); has_start = true; }
                else has_start = false;
                lk = std::unique_lock<std::mutex>(g_sched[t->held_core].m);
                wake_ready(g_sched[t->held_core]);
                continue;
            }
            lk.lock();
        }
        const uint32_t core = t->held_core;
        CoreSched& k = g_sched[core];
        if (!k.owner && best_ready(k) == t) break;
        if (!has_start) { start = std::chrono::steady_clock::now(); has_start = true; }
        if (!t->queued) {
            t->queued = true;
            note_contention(k);
            if (k.owner && t->prio < k.owner->prio) {
                g_core_preempt[core] = 1;
                set_cpu_preempt(k.owner->cpu, true);
            }
        }
        t->turn.wait_for(lk, std::chrono::seconds(2));
        if (!warned && std::chrono::steady_clock::now() - start > std::chrono::seconds(10)) {
            warned = true;
            std::string a = mem::read_cstr(ld32(t->guest + osthread::kName));
            std::string b = k.owner ? mem::read_cstr(ld32(k.owner->guest + osthread::kName)) : "-";
            LOG("[sched] \"%s\" (prio %d) waiting >10s for core %u held by \"%s\" (prio %d, pc %08X)", a.c_str(), t->prio, core,
                b.c_str(), k.owner ? k.owner->prio : 0, k.owner ? k.owner->cpu.lr : 0);
            if (k.owner) {  // what the owner works on (e.g. a spinlock address in its registers)
                const Cpu& o = k.owner->cpu;
                LOG("[sched]   owner r3-r10 %08X %08X %08X %08X %08X %08X %08X %08X r24-r31 %08X %08X %08X %08X %08X %08X %08X %08X",
                    o.r[3], o.r[4], o.r[5], o.r[6], o.r[7], o.r[8], o.r[9], o.r[10], o.r[24], o.r[25], o.r[26], o.r[27], o.r[28],
                    o.r[29], o.r[30], o.r[31]);
            }
            lk.unlock();
            log_all_threads();
            lk.lock();
        }
    }
    const uint32_t core = t->held_core;
    CoreSched& k = g_sched[core];
    std::erase(k.ready, t);
    t->queued = false;
    k.owner = t;
    note_contention(k);
    t->holds_core = true;
    auto now = std::chrono::steady_clock::now();
    if (g_sched_stats && has_start)
        t->wait_ns += (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(now - start).count();
    t->acquired = now;
    t->cpu.core = core;
    HostThread* next = best_ready(k);
    g_core_preempt[core] = (next && next->prio < t->prio) || g_ppc_trace;  // (tracing: every entry, see ppc_entry)
    set_cpu_preempt(t->cpu, g_core_preempt[core] || t->resuming || g_entry_parks.load(std::memory_order_relaxed) != 0);
}

static std::unique_lock<std::mutex> core_queue(HostThread* t) {
    const uint32_t core = t->core;
    std::unique_lock<std::mutex> lk(g_sched[core].m);
    t->held_core = core;
    g_sched[core].ready.push_back(t);
    return lk;
}

static void core_acquire(HostThread* t) {
    if (t->holds_core) return;
    auto lk = core_queue(t);
    core_wait(t, lk, 0, false);
}

static void core_leave(CoreSched& k, HostThread* t) {
    if (k.owner == t) k.owner = nullptr;
    note_contention(k);
    t->holds_core = false;
    if (g_sched_stats)
        t->held_ns += (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t->acquired).count();
    g_core_preempt[t->held_core] = g_ppc_trace;
    set_cpu_preempt(t->cpu, g_ppc_trace || t->resuming);
}

static void core_release(HostThread* t) {
    if (!t->holds_core) return;
    CoreSched& k = g_sched[t->held_core];
    HostThread* next;
    {
        std::lock_guard<std::mutex> lk(k.m);
        core_leave(k, t);
        next = best_ready(k);
    }
    if (next) next->turn.notify_one();
}

// Like Cafe OS (and Cemu): strict priority, and equal-priority threads round-robin every time slice
// (games busy-wait on other threads of the same core and priority). Lower priorities never preempt.
static constexpr auto kSlice = std::chrono::microseconds(500);

static bool should_yield(CoreSched& k, HostThread* t) {  // k.m held
    HostThread* next = best_ready(k);
    if (!next) return false;
    if (next->prio < t->prio) return true;
    return next->prio == t->prio && std::chrono::steady_clock::now() - t->acquired >= kSlice;
}

namespace threads { static std::string thread_name(HostThread* t); }

// Rebuilding a call chain (save state loaded elsewhere than it was saved): the thread enters the
// outermost function of the saved chain; each function's entry check (ppc_entry, from the recompiled
// code's entry) continues at the call whose return address is next in the chain, which enters the
// next function the same way. Every register is in the Cpu at a call (recomp/locals.cpp), so a
// function entered at its call needs nothing but the saved Cpu and guest memory. At the innermost
// call the thread parks; after the load it makes that call (an HLE wait again, or the function it
// was parked at the entry of).
static void park_rebuilt(HostThread* t);
static uint32_t resume_step(HostThread* t, Cpu* c, uint32_t fn, uint32_t size) {
    if (t->chain_pos >= t->chain.size()) {
        // after the chain: the thread was parked at the entry of forward_to, which the innermost call
        // reached through another function's branch; that one's code ran already: straight there
        uint32_t to = t->forward_to;
        t->resuming = false;
        t->forward_to = 0;
        if (!to || to == fn) return 0;
        c->pc = to;
        ppc_dispatch(c);
        return 1;
    }
    uint32_t ra = t->chain[t->chain_pos];
    if (ra - fn >= size) {
        // entered on the way to the next function of the chain without a frame of its own (a call
        // whose callee went on by a branch, or a hook calling the game's function): enter that one
        // here; when it returns, so does this function
        uint32_t next = dispatch::containing(ra);
        if (!next || next == fn) ppc_resume_failed(c);
        c->pc = next;
        ppc_dispatch(c);
        return 1;
    }
    size_t k = t->chain_pos++;
    bool last = t->chain_pos == t->chain.size();
    // the callee of that call: calls through ctr / lr (bctrl, blrl) read it there; the call sets lr
    uint32_t callee = last ? t->chain_final : dispatch::containing(t->chain[k + 1]);
    c->ctr = callee;
    c->lr = callee;
    if (last) {
        t->resuming = t->forward_to != 0;
        park_rebuilt(t);  // until the load is done
        if (t->resuming) {  // the next entry check forwards (scheduling may have cleared it)
            g_core_preempt[c->core] = 1;
            set_cpu_preempt(*c, true);
        }
    }
    if (last && t->jump_valid) c->ctr = t->jump_ctr;
    return ra;
}

// the device-recompiled code's entry check (recomp/ops.c ppcop_enter) only reads g_core_preempt;
// while tracing is on, the flags stay set and the trace happens here
// the thread's copy of the flags after the slow path: still set while its core's flag is (another
// thread's turn, as before with the shared flag), it rebuilds a call chain, traces or may park
static void refresh_cpu_preempt(Cpu* c, HostThread* t) {
    const uint32_t core = c->core % kMaxCores;
    std::lock_guard<std::mutex> lk(g_sched[core].m);
    set_cpu_preempt(*c, g_core_preempt[core] || g_ppc_trace || (t && t->resuming) ||
                            (g_entry_parks.load(std::memory_order_relaxed) != 0 && !(t && t->below_runs)));
}
static void core_yield(Cpu* c, uint32_t fn);
extern "C" PPC_PRESERVE(preserve_most) uint32_t ppc_entry(Cpu* c, uint32_t fn, uint32_t size) {
    if (__builtin_expect(g_ppc_trace, 0)) ppc_trace_enter(fn);
    HostThread* t = (HostThread*)c->thread;
    if (__builtin_expect(t && t->resuming, 0)) {
        uint32_t r = resume_step(t, c, fn, size);
        refresh_cpu_preempt(c, t);
        return r;
    }
    core_yield(c, fn);
    refresh_cpu_preempt(c, t);
    return 0;
}

extern "C" void ppc_resume_failed(Cpu* c) {
    HostThread* t = (HostThread*)c->thread;
    std::string chain;
    if (t)
        for (uint32_t a : t->chain) {
            char b[12];
            snprintf(b, sizeof b, " %08X", a);
            chain += b;
        }
    fatal("save state: a thread's call chain doesn't fit the code (pc %08X, step %zu of%s)", c->pc, t ? t->chain_pos : 0,
          chain.c_str());
}

extern "C" void ppc_preempt(Cpu* c) { ppc_yield(c); }

extern "C" void ppc_yield(Cpu* c) { core_yield(c, 0); }

static void core_yield(Cpu* c, uint32_t fn) {
    HostThread* t = (HostThread*)c->thread;
    if (!t || t->irq_off) return;
    const bool park = fn && __builtin_expect(g_entry_parks.load(std::memory_order_relaxed) != 0, 0) && entry_can_park(t, fn);
    if (!t->holds_core) {
        if (park) park_here(t, fn);
        return;
    }
    CoreSched& k = g_sched[t->held_core];
    std::unique_lock<std::mutex> lk(k.m);
    g_core_preempt[t->held_core] = g_ppc_trace;
    set_cpu_preempt(t->cpu, g_ppc_trace || t->resuming);
    if (!park && !should_yield(k, t)) return;
    core_leave(k, t);
    const bool stays = t->core == t->held_core;
    HostThread* next = best_ready(k);
    if (stays) k.ready.push_back(t);
    lk.unlock();
    if (next) next->turn.notify_one();
    if (stays) lk.lock();
    else lk = core_queue(t);
    core_wait(t, lk, fn, false);
}

// scheduler tick: requests time-slice / starvation preemption on cores that need it
namespace threads { void report_sched(); }

static void mem_watch_thread() {
    platform::set_thread_name("mem watch");
    struct W { bool deref; uint32_t a, off; uint32_t last; bool init = false; };
    std::vector<W> ws;
    const char* e = getenv("PAINTSPLASH_WATCH_MEM");
    while (e && *e) {
        W w{};
        if (*e == '*') { w.deref = true; e++; }
        char* p;
        w.a = (uint32_t)strtoul(e, &p, 16);
        if (*p == '+') w.off = (uint32_t)strtoul(p + 1, &p, 16);
        ws.push_back(w);
        e = *p == ',' ? p + 1 : p;
        if (*p != ',') break;
    }
    for (;;) {
        std::this_thread::sleep_for(std::chrono::microseconds(100));
        for (auto& w : ws) {
            uint32_t addr = w.deref ? ld32(w.a) + w.off : w.a + w.off;
            if (!addr || (w.deref && ld32(w.a) == 0)) continue;
            uint32_t v = ld32(addr);
            if (w.init && v == w.last) continue;
            std::string who;
            {
                std::lock_guard<std::mutex> lk(g_threads_mutex);
                for (auto& [g, t] : g_threads) {
                    char b[96];
                    snprintf(b, sizeof b, " %s@%08X", mem::read_cstr(ld32(t->guest + osthread::kName)).c_str(), t->cpu.lr);
                    who += b;
                }
            }
            LOG("[memwatch] t=%.2fs %08X: %08X -> %08X |%s", timebase::now() / (double)timebase::kTicksPerSec, addr, w.last, v,
                who.c_str());
            w.last = v;
            w.init = true;
        }
    }
}
static void sched_tick_thread() {
    platform::set_thread_name("sched tick");
    static const bool timed_stats = getenv("PAINTSPLASH_SCHED_STATS") && atoi(getenv("PAINTSPLASH_SCHED_STATS")) == 2;
    auto next_report = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    for (;;) {
        if (!g_tick.wait_idle(timed_stats)) std::this_thread::sleep_for(kSlice);
        if (timed_stats && std::chrono::steady_clock::now() >= next_report) {
            next_report += std::chrono::seconds(5);
            threads::report_sched();
        }
        if (!g_tick.has_ready_contender()) continue;
        for (uint32_t core = 0; core < kMaxCores; core++) {
            CoreSched& k = g_sched[core];
            std::lock_guard<std::mutex> lk(k.m);
            if (k.owner && !k.ready.empty() && should_yield(k, k.owner)) {
                g_core_preempt[core] = 1;
                set_cpu_preempt(k.owner->cpu, true);
            }
        }
    }
}

static const bool g_log_longwait = getenv("PAINTSPLASH_LOG_LONGWAIT") != nullptr;
static thread_local std::chrono::steady_clock::time_point t_block_start;
static thread_local std::vector<threads::detail::FreezeClaim> legacy_freeze_attempts;

namespace threads {
// share of wall time each thread held / waited for its core since the last report
void report_sched() {
    static auto last = std::chrono::steady_clock::now();
    auto now = std::chrono::steady_clock::now();
    double span = std::chrono::duration<double, std::nano>(now - last).count();
    last = now;
    std::lock_guard<std::mutex> lk(g_threads_mutex);
    std::string out;
    for (auto& [g, t] : g_threads) {
        uint64_t h = t->held_ns.exchange(0), w = t->wait_ns.exchange(0);
        if (h < span * 0.02 && w < span * 0.02) continue;
        std::string name = mem::read_cstr(ld32(t->guest + osthread::kName));
        // actual CPU time the host gave this thread (vs. time it held its emulated core)
        double cpu = 0;
        if (t->has_self) {
            if (uint64_t us = platform::thread_cpu_us(t->self)) {
                cpu = 100.0 * (us - t->last_cpu_us) * 1000.0 / span;
                t->last_cpu_us = us;
            }
        }
        char buf[192];
        snprintf(buf, sizeof buf, " [%s c%u p%d run %.0f%% cpu %.0f%% wait %.0f%%]", name.empty() ? "main" : name.c_str(), t->core,
                 t->prio, 100.0 * h / span, cpu, 100.0 * w / span);
        out += buf;
    }
    LOG("[sched]%s", out.c_str());
}
void block_begin() {
    if (g_log_longwait) t_block_start = std::chrono::steady_clock::now();
    if (t_self) core_release(t_self);
}
void block_end() {
    if (g_log_longwait && t_self) {
        double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t_block_start).count();
        if (sec > 2.0)
            LOG("[longwait] \"%s\" blocked %.1f s (lr %08X)", mem::read_cstr(ld32(t_self->guest + osthread::kName)).c_str(), sec,
                t_self->cpu.lr);
    }
    if (t_self && !t_self->retire.load() && !(legacy_freeze_attempts.size() && legacy_freeze_attempts.front().epoch)) core_acquire(t_self);  // (not while leaving its stack: no core needed)
}
bool ensure_core() {
    if (!t_self || t_self->holds_core) return false;
    core_acquire(t_self);
    return true;
}
void release_core() { if (t_self) core_release(t_self); }
void set_service_core(uint32_t core) { if (t_self) t_self->core = t_self->cpu.core = core; }
int disable_interrupts() {
    int prev = t_self ? (t_self->irq_off ? 0 : 1) : 1;
    if (t_self) t_self->irq_off = 1;
    return prev;
}
void restore_interrupts(Cpu* c, int prev) {
    if (t_self && prev) {
        t_self->irq_off = 0;
        if (t_self->holds_core && g_core_preempt[t_self->held_core]) ppc_preempt(c);
    }
}
}  // namespace threads

static HostThread* host_thread(uint32_t t) {
    std::lock_guard<std::mutex> lk(g_threads_mutex);
    auto it = g_threads.find(t);
    return it == g_threads.end() ? nullptr : it->second;
}

struct ContextJump : HlePassThrough {
    uint32_t target;
};
// ---------------------------------------------------------------- save-state freeze
// A save state is taken (or restored) while every guest thread is parked: blocked in an HLE wait
// whose outcome is decided only by HLE objects (re-checked after waking), or idle (service threads).
// A parked thread that wakes while frozen stops at the gate before it consumes anything, so the HLE
// objects and guest memory fully describe where it will continue.
// never destroyed (no_destroy.h): a thread may wait at the gate when the process exits
static NoDestroy<std::mutex> g_frz_m_store;
static std::mutex& g_frz_m = g_frz_m_store.value;
static NoDestroy<std::condition_variable> g_frz_cv_store;
static std::condition_variable& g_frz_cv = g_frz_cv_store.value;
static std::atomic<bool> g_frozen{false};
static HostThread* g_frz_owner = nullptr;
static threads::detail::FreezeOwnership g_freeze_ownership;
static const void* freeze_owner_tag() { return t_self ? static_cast<const void*>(t_self) : static_cast<const void*>(&t_cpu); }

static void park_gate(HostThread* t) {
    if (!g_frozen.load(std::memory_order_acquire) && !t->retire.load(std::memory_order_acquire)) {
        t->unparking.store(true, std::memory_order_seq_cst);
        if (!g_frozen.load(std::memory_order_seq_cst) && !t->retire.load(std::memory_order_acquire)) {
            t->wst.store(kRunning, std::memory_order_release);
            t->unparking.store(false, std::memory_order_release);
            return;
        }
        t->unparking.store(false, std::memory_order_release);
    }
    std::unique_lock<std::mutex> l(g_frz_m);
    while (g_frozen.load(std::memory_order_acquire) && t != g_frz_owner && !t->retire.load(std::memory_order_acquire)) g_frz_cv.wait(l);
    if (t->retire.load(std::memory_order_acquire)) throw ThreadRetire{};  // a save state from elsewhere is loaded: leave this stack
    t->wst.store(kRunning, std::memory_order_release);
}

// wait on a host condition with the core given up; `lk` is held on entry and exit. The predicate is
// re-checked after every wakeup (also after a save state was loaded). False on timeout.
template <class Pred>
static bool park_wait(std::unique_lock<std::mutex>& lk, std::condition_variable& cv, Pred pred, uint8_t kind, uint32_t obj,
                      const std::chrono::steady_clock::time_point* deadline = nullptr, const uint64_t* simulation_deadline = nullptr) {
    HostThread* t = t_self;
    std::chrono::steady_clock::time_point until{};
    if (deadline) {
        until = *deadline;
        deadline = &until;
    }
    uint64_t still = timebase::g_still.load();
    while (!pred()) {
        const bool virtual_wait = simulation_deadline && game_clock::shifted();
        if (virtual_wait ? timebase::simulation_now() >= *simulation_deadline :
            deadline && std::chrono::steady_clock::now() >= *deadline) return false;
        lk.unlock();
        threads::block_begin();
        lk.lock();
        if (t) {
            t->wait_kind = kind;
            t->wait_obj = obj;
            t->park_m = lk.mutex();
            t->park_cv = &cv;
            t->rejoin = false;
            t->wst.store(kParked, std::memory_order_seq_cst);
        }
        auto woken = [&] { return pred() || (t && t->retire.load()); };
        if (deadline) {
            if (virtual_wait) {
                const auto now = timebase::simulation_now();
                const auto left = now < *simulation_deadline ? ticks_to_ns(*simulation_deadline - now) / game_clock::rate() : std::chrono::nanoseconds(0);
                cv.wait_for(lk, std::min(left, std::chrono::nanoseconds(1000000)), woken);
            } else if (simulation_deadline) {
                cv.wait_until(lk, *deadline, [&] { return woken() || game_clock::shifted(); });
            } else cv.wait_until(lk, *deadline, woken);
        } else cv.wait(lk, woken);
        if (t && t->retire.load()) throw ThreadRetire{};  // (lk unlocks as the wait's caller unwinds)
        lk.unlock();
        if (t) park_gate(t);
        if (deadline) add_still(until, still);
        threads::block_end();
        lk.lock();
    }
    return true;
}

static void park_here(HostThread* t, uint32_t fn) {
    if (fn) {
        t->wait_kind = W_ENTRY;
        t->wait_obj = fn;
    }
    t->park_m = nullptr;
    t->park_cv = nullptr;
    t->wst.store(kParked);
    park_gate(t);
}

// Park at the entry of the guest function being entered, if the thread could enter it again from its
// saved registers and guest stack alone: its whole state is then its Cpu, guest memory and the call
// chain.
static bool entry_can_resume(HostThread* t, const Cpu& c, uint32_t fn);
__attribute__((noinline)) static bool entry_can_park(HostThread* t, uint32_t fn) {
    const Cpu& c = t->cpu;
    t->below_runs = false;
    int mode = g_entry_parks.load();
    if (!mode || t->service || t->irq_off || t->wst.load() != kRunning) return false;
    {
        std::lock_guard<std::mutex> l(g_frz_m);
        if (!g_frozen || t == g_frz_owner) return false;
    }
    if (mode == 2 && (!t->has_target || c.r[1] != t->tgt_r1 || c.lr != t->tgt_lr || fn != t->tgt_fn)) return false;
    {
        std::lock_guard<std::mutex> lk(g_threads_mutex);
        for (auto& [g, u] : g_threads)
            if (u->core == t->core && u->prio > t->prio && u->started && !u->exited && u->wst.load() == kRunning) t->below_runs = true;
        if (t->below_runs) return false;
    }
    return entry_can_resume(t, c, fn);
}

namespace threads {
void park_sleep_until(std::chrono::steady_clock::time_point tp, bool precise,
                      void (*before_resume)()) {
    HostThread* t = t_self;
    if (t) {
        t->wait_kind = W_SLEEP;
        t->wait_obj = 0;
        t->park_m = &t->m;
        t->park_cv = &t->cv;
        t->wst.store(kParked);
    }
    block_begin();
    for (uint64_t still = timebase::g_still.load();;) {
        {
            if (!t) {
                std::this_thread::sleep_until(tp);
            } else if (precise) {
                using us = std::chrono::microseconds;
                static const long fixedUs = getenv("PAINTSPLASH_VSYNC_SPIN_US") ? atol(getenv("PAINTSPLASH_VSYNC_SPIN_US")) : -1;
                static thread_local us window{fixedUs >= 0 ? fixedUs : 2000}, peak{0};
                static thread_local int wakes = 0;
                const auto sleepDeadline = tp - window;
                {
                    std::unique_lock<std::mutex> l(t->m);
                    if (std::chrono::steady_clock::now() < sleepDeadline && !t->retire.load())
                        t->cv.wait_until(l, sleepDeadline, [&] { return t->retire.load(); });
                    if (t->retire.load()) throw ThreadRetire{};
                    const auto woke = std::chrono::steady_clock::now();
                    peak = std::max(peak, std::chrono::duration_cast<us>(woke - sleepDeadline));
                    if (fixedUs < 0 && (woke >= tp || ++wakes == 120)) {
                        window = woke >= tp ? us{2000} : std::clamp(peak + us{250}, us{500}, us{2000});
                        peak = us{0};
                        wakes = 0;
                    }
                }
                while (std::chrono::steady_clock::now() < tp && !t->retire.load(std::memory_order_relaxed)) threads::relax();
                if (t->retire.load()) throw ThreadRetire{};
            } else {
                std::unique_lock<std::mutex> l(t->m);
                t->cv.wait_until(l, tp, [&] { return t->retire.load(); });
                if (t->retire.load()) throw ThreadRetire{};
            }
        }
        if (t) park_gate(t);
        const uint64_t began = still;
        add_still(tp, still);
        if (still == began || std::chrono::steady_clock::now() >= tp) break;
        if (t) t->wst.store(kParked);
    }
    if (before_resume) before_resume();
    block_end();
}
bool park_wait_until(std::mutex& m, std::condition_variable& cv,
                     std::chrono::steady_clock::time_point deadline,
                     bool (*pred)(void*), void* ctx) {
    std::unique_lock<std::mutex> lk(m);
    return park_wait(lk, cv, [&] { return pred(ctx); }, W_SLEEP, 0, &deadline);
}
void service_begin() {
    if (!t_self) return;
    park_gate(t_self);  // waits while frozen; marks the thread busy
}
void service_end() {
    if (!t_self) return;
    t_self->wait_kind = W_SERVICE;
    t_self->wst.store(kParked);
}
}  // namespace threads

// the parked place of a rebuilt thread: just before the innermost call of its saved chain, without
// a core (the descent ran without one); the load waits for all of them to get here
static void park_rebuilt(HostThread* t) {
    if (t->holds_core) return park_here(t, 0);
    auto lk = core_queue(t);
    core_wait(t, lk, 0, true);
}

// a rebuilt thread: enters its saved call chain (see resume_step); returns when the thread ends
__attribute__((noinline)) static uint32_t rebuild_run(HostThread* ht) {
    Cpu* c = &ht->cpu;
    ht->chain_pos = 0;
    ht->resuming = true;
    ht->wst.store(kRunning);
    g_core_preempt[c->core] = 1;  // the entry checks take their slow path (the other threads are frozen)
    set_cpu_preempt(*c, true);
    c->pc = ht->chain_root;
    ppc_dispatch(c);
    return c->r[3];
}

template <typename LD>
static uint32_t chain_frame(uint32_t sp, uint32_t* ra, LD ld) {
    uint32_t prev = ld(sp);
    if (!prev || prev <= sp) return 0;
    *ra = ld(prev + 4);
    return prev;
}

static uint32_t dispatch_with_jumps(HostThread* ht) {
    Cpu* c = &ht->cpu;
    for (;;) {
        if (uint32_t fn = dispatch::containing(c->pc); fn && fn != c->pc) {
            std::vector<uint32_t> ras{c->pc};
            uint32_t a = c->r[1];
            for (int i = 0; a && i < 4096; i++) {
                uint32_t ra = 0;
                uint32_t prev = chain_frame(a, &ra, ld32);
                if (!prev || !ra || !dispatch::containing(ra)) break;
                ras.push_back(ra);
                a = prev;
            }
            ht->chain.assign(ras.rbegin(), ras.rend());
            ht->chain_pos = 0; ht->chain_final = c->lr; ht->resuming = true;
            ht->jump_ctr = c->ctr; ht->jump_valid = true;
            set_cpu_preempt(*c, true);
            c->pc = dispatch::containing(ras.back());
        }
        try {
            ppc_dispatch(c);
            return c->r[3];
        } catch (const ContextJump& j) {
            c->pc = j.target; ht->resuming = false; ht->chain_pos = 0;
        } catch (...) {
            ht->jump_valid = false;
            throw;
        }
    }
}

static void* thread_main(void* p) {
    HostThread* ht = (HostThread*)p;
    t_self = ht;
    t_cpu = &ht->cpu;
    std::string name = mem::read_cstr(ld32(ht->guest + osthread::kName));
    platform::set_thread_name(name.empty() ? "guest" : name.c_str());
    ht->self = pthread_self();
    ht->has_self = true;
    const int base_prio = (int)ld32(ht->guest + osthread::kBasePrio);
    if (ht->is_main) {
        platform::set_critical_priority();
        platform::prefer_big_cores();
    } else if (base_prio >= 24) {
        platform::set_normal_priority();
    } else {
        platform::set_thread_high_priority();
        if (extra_thread_enabled() && (name == kFirstWorkerName || name == kExtraWorkerName)) platform::prefer_big_cores();
    }
    LOG("[thread] %s \"%s\" core %d prio %d affinity %X", ht->fate == FateRebuild ? "rebuild" : "start", name.c_str(), ht->core,
        base_prio, ld32(ht->guest + osthread::kAffinity));
    uint32_t jump = 0;
    bool jump_set = false;
    bool gated = ht->fate == FateRebuild;
    int stage = ht->stage ? ht->stage - 1 : 0;
    while (stage < 5) {
        if (ht->fate != FateRebuild) ht->stage = stage + 1;
        try {
            uint32_t rv = 0;
            if (!gated) {
                ht->wst.store(kParked);
                park_gate(ht);
                core_acquire(ht);
                gated = true;
            }
            if (jump_set) {
                jump_set = false;
                ht->cpu.pc = jump;
                jump = 0;
                rv = dispatch_with_jumps(ht);
            } else if (ht->fate == FateRebuild) {
                ht->fate = FateNone;
                stage = ht->stage ? ht->stage - 1 : 1;
                rv = rebuild_run(ht);
            } else if (stage == 0) {
                ghs_cpp_exception_init_thread(&ht->cpu, ht->guest);
            } else if (stage == 1) {
                rv = guest_call(&ht->cpu, ht->entry, {ht->argc, ht->argv});
            } else if (stage == 2) {
                ghs_cpp_exception_cleanup_thread(&ht->cpu, ht->guest);
            } else if (stage == 3) {
                ghs_run_atexit_cleanup(&ht->cpu, (int)ht->exit_value);
            } else {
                ghs_run_stdio_cleanup(&ht->cpu);
            }
            if (stage == 1) ht->exit_value = rv;
            stage = stage == 2 ? 5 : stage + 1;
        } catch (const ContextJump& j) {
            ht->resuming = false;
            ht->chain_pos = 0;
            jump = j.target;
            jump_set = true;
        } catch (const GuestExit& e) {
            ht->exit_value = e.value;
            if (!ht->pending_exit) break;
            stage = stage >= 3 ? stage + 1 : 3;
        } catch (const ThreadRetire&) {
            // left its host stack for a save state saved elsewhere: the load says what comes next
            // (no core is held: it was parked)
            std::unique_lock<std::mutex> l(ht->m);
            ht->retire = false;
            ht->resuming = false;
            ht->fate = FateWait;
            ht->unwound = true;
            ht->cv.notify_all();
            ht->cv.wait(l, [&] { return ht->fate != FateWait; });
            ht->unwound = false;
            if (ht->fate == FateDrop) {  // not running in the save: this host thread ends quietly
                const bool detach = ht->pt_joinable;
                ht->pt_joinable = false;
                ht->fate = FateNone;
                ht->cv.notify_all();
                l.unlock();
                if (detach) pthread_detach(pthread_self());
                return nullptr;
            }
        }
    }
    core_release(ht);
    if (ht->pending_exit) end_process((int)ht->exit_value);
    bool detach = false;
    {
        std::lock_guard<std::mutex> lk(ht->m);
        st32(ht->guest + osthread::kExitValue, ht->exit_value);
        st8(ht->guest + osthread::kState, osthread::MORIBUND);
        if ((ld8(ht->guest + osthread::kAttr) & 8) && ht->pt_joinable) {
            ht->pt_joinable = false;
            detach = true;
        }
        ht->exited.store(true, std::memory_order_release);
    }
    ht->cv.notify_all();
    if (detach) pthread_detach(pthread_self());
    TRACE("[thread] %s exited with %08X", name.c_str(), ht->exit_value);
    return nullptr;
}

static void start_host_thread(HostThread* ht) {
    pthread_attr_t attr;
    pthread_attr_init(&attr);
#ifndef _WIN32
    pthread_attr_setstacksize(&attr, 64 << 20);  // deep guest call chains recurse on the host stack
#endif
    ht->pt_joinable = true;
    if (pthread_create(&ht->pt, &attr, thread_main, ht) != 0) ht->pt_joinable = false;
    pthread_attr_destroy(&attr);
}

static void init_cpu(Cpu& c, uint32_t stack_top) {
    memset(&c, 0, sizeof(c));
    c.r[1] = (stack_top - 0x20) & ~0xFu;
    c.r[2] = g_sda2_base;
    c.r[13] = g_sda_base;
    // coreinit defaults for new threads: GQR2-5 quantize as u8, u16, s8, s16; FPSCR.NI set
    c.gqr[2] = 0x40004;
    c.gqr[3] = 0x50005;
    c.gqr[4] = 0x60006;
    c.gqr[5] = 0x70007;
    c.fpscr = 4;
}

static HostThread* create_thread(uint32_t t, uint32_t entry, uint32_t argc, uint32_t argv, uint32_t stack_top,
                                 uint32_t stack_size, int prio, uint32_t attr, bool service = false) {
    auto* ht = new HostThread();
    ht->guest = t;
    ht->service = service;
    ht->entry = entry;
    ht->argc = argc;
    ht->argv = argv;
    ht->suspend = entry ? 1 : 0;
    memset(mem::ptr(t), 0, osthread::kSize);
    st32(t + 0, 0x4F53436F);  // "OSContxt" tag
    st32(t + 4, 0x6E747874);
    st32(t + 0xC, (stack_top & ~7u) - 8);
    st32(t + 0x320, 0x74487244);
    st8(t + osthread::kState, entry ? osthread::READY : osthread::NONE);
    st8(t + osthread::kAttr, attr);
    st16(t + osthread::kId, g_next_id++);
    st32(t + osthread::kSuspend, entry ? 1 : 0);
    st32(t + osthread::kEffPrio, prio);
    st32(t + osthread::kBasePrio, prio);
    st32(t + osthread::kStackBase, stack_top);
    st32(t + osthread::kStackEnd, stack_top - stack_size);
    st32(t + osthread::kEntry, entry);
    st32(t + osthread::kAffinity, attr & 7);
    init_cpu(ht->cpu, stack_top);
    st32(t + 0x10, ht->cpu.r[2]);
    st32(t + 0x2C, ht->cpu.r[13]);
    st32(t + 0xB4, ht->cpu.fpscr);
    for (int i = 0; i < 8; i++) st32(t + 0x1BC + 4 * i, ht->cpu.gqr[i]);
    st32((stack_top & ~7u) - 4, 0);
    st32((stack_top & ~7u) - 8, 0);
    st32(stack_top - stack_size, 0xDEADBABE);
    ht->cpu.thread = ht;
    ht->cpu.preempt = 1;  // the first entry check sets it right (refresh_cpu_preempt)
    ht->core = core_from_affinity(attr, t_self ? t_self->core : 1);
    ht->cpu.core = ht->core;
    ht->prio = prio;
    ht->initialized.store(!service, std::memory_order_release);
    std::lock_guard<std::mutex> lk(g_threads_mutex);
    g_threads[t] = ht;
    return ht;
}

static void thread_dump_loop(int secs);
static uint32_t g_defaults[3];
static std::mutex g_defaults_m;
namespace threads {
void init(const LoadedModule& m) {
    g_sda_base = m.sda_base;
    g_sda2_base = m.sda2_base;
    if (const char* e = getenv("PAINTSPLASH_THREAD_DUMP")) {
        int s = atoi(e);
        std::thread([s] { thread_dump_loop(s); }).detach();
    }
}

void run_main(const LoadedModule& m, int argc, uint32_t argv) {
    uint32_t stack_size = std::max<uint32_t>(m.stack_size, 0x100000);
    uint32_t stack = mem::runtime_alloc(stack_size, 0x100);
    uint32_t t = mem::runtime_alloc(osthread::kSize, 8);
    HostThread* ht = create_thread(t, m.entry, argc, argv, stack + stack_size, stack_size, 16, 0x2 /* core 1 */);
    ht->is_main = true;
    g_defaults[1] = t;
    st32(t + osthread::kName, mem::runtime_alloc(16)); mem::write_cstr(ld32(t + osthread::kName), "{ Main thread }", 16);
    ht->suspend = 0;
    ht->started = true;
    start_host_thread(ht);
    pthread_join(ht->pt, nullptr);
}

Cpu* make_service_cpu(const char* name, uint32_t stack_size) {
    // host-only memory: service threads start at different times in different sessions
    uint32_t stack = mem::host_alloc(stack_size, 0x100);
    uint32_t t = mem::host_alloc(osthread::kSize, 8);
    HostThread* ht = create_thread(t, 0, 0, 0, stack + stack_size, stack_size, 0, 0x7, true);
    ht->prio = -1;
    uint32_t nm = mem::host_alloc((uint32_t)strlen(name) + 1);
    mem::write_cstr(nm, name, (uint32_t)strlen(name) + 1);
    st32(t + osthread::kName, nm);
    t_self = ht;
    t_cpu = &ht->cpu;
    ht->started = true;
    ht->initialized.store(true, std::memory_order_release);
    ht->wait_kind = W_SERVICE;
    ht->wst.store(kParked);  // idle until service_begin
    platform::set_game_priority();
    return &ht->cpu;
}
}  // namespace threads

// ---------------------------------------------------------------- thread API
HLE(coreinit, OSCreateThread) {
    uint32_t t = arg(c, 0), entry = arg(c, 1), argc = arg(c, 2), argv = arg(c, 3), stack = arg(c, 4),
             stack_size = arg(c, 5), prio = arg(c, 6), attr = arg(c, 7);
    TRACE("[thread] OSCreateThread(%08X, entry=%08X, stack=%08X+%X, prio=%d, attr=%X)", t, entry, stack, stack_size,
          prio, attr);
    create_thread(t, entry, argc, argv, stack, stack_size, (int)prio, attr);
    ret(c, 1);
}

HLE(coreinit, OSResumeThread) {
    HostThread* ht = host_thread(arg(c, 0));
    if (!ht) { ret(c, 0); return; }
    int prev;
    bool start = false;
    {
        std::lock_guard<std::mutex> lk(ht->m);
        prev = ht->suspend;
        if (ht->suspend > 0 && --ht->suspend == 0 && !ht->started) {
            ht->started = true;
            start = true;
        }
        st32(ht->guest + osthread::kSuspend, ht->suspend);
    }
    if (start) start_host_thread(ht);
    ht->cv.notify_all();
    ret(c, prev);
}

[[noreturn]] void ghs_exit(Cpu* c, int status) {
    if (t_self && !t_self->service) {
        t_self->pending_exit = true;
        t_self->exit_value = (uint32_t)status;
        throw GuestExit{{}, (uint32_t)status};
    }
    ghs_run_exit_cleanup(c, status);
    end_process(status);
}

HLE(coreinit, OSExitThread) {
    uint32_t value = arg(c, 0);
    if (t_self) { t_self->exit_value = value; t_self->stage = 3; }
    ghs_cpp_exception_cleanup_thread(c, threads::current_thread());
    throw GuestExit{{}, value};
}

HLE(coreinit, OSJoinThread) {
    HostThread* ht = host_thread(arg(c, 0));
    if (!ht) { ret(c, 0); return; }
    pthread_t join_pt{};
    bool do_join = false;
    {
        std::unique_lock<std::mutex> lk(ht->m);
        park_wait(lk, ht->cv, [&] { return ht->exited.load(); }, W_JOIN, arg(c, 0));
        if (ht->pt_joinable) {
            join_pt = ht->pt;
            ht->pt_joinable = false;
            do_join = true;
        }
    }
    if (do_join) {
        BlockingScope b;
        pthread_join(join_pt, nullptr);
    }
    if (arg(c, 1)) st32(arg(c, 1), ht->exit_value);
    ret(c, 1);
}

HLE(coreinit, OSGetCurrentThread) { ret(c, threads::current_thread()); }
HLE(coreinit, OSGetCoreId) { ret(c, guest_core_id(t_self)); }
HLE(coreinit, OSYieldThread) {
    // let other ready threads of the same (or higher) priority on this core run
    BlockingScope b;
    sched_yield();
}
static NoDestroy<std::mutex> g_builder_m_store;
static std::mutex& g_builder_m = g_builder_m_store.value;
static NoDestroy<std::condition_variable> g_builder_cv_store;
static std::condition_variable& g_builder_cv = g_builder_cv_store.value;
constexpr uint32_t kBuilderSleeps = 0x0211A014, kBuilderStop = 0x130, kBuilderWork = 0x132;

HLE(builder, Asked) {
    { std::lock_guard<std::mutex> lk(g_builder_m); }
    g_builder_cv.notify_all();
}

HLE(coreinit, OSSleepTicks) {
    if (c->lr == kBuilderSleeps && !game_clock::shifted()) {
        const uint32_t builder = c->r[31];
        const auto asked = [&] { return ld8(builder + kBuilderWork) || ld8(builder + kBuilderStop); };
        std::unique_lock<std::mutex> lk(g_builder_m);
        if (!asked()) {
            const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(10);
            park_wait(lk, g_builder_cv, asked, W_SLEEP, 0, &until);
            return;
        }
    }
    if (!game_clock::shifted()) {
        threads::park_sleep_until(std::chrono::steady_clock::now() + ticks_to_ns(arg64(c, 3)));
        return;
    }
    const uint64_t end = timebase::simulation_now() + arg64(c, 3);
    for (;;) {
        const auto now = timebase::simulation_now();
        if (now >= end) break;
        const auto left = ticks_to_ns(end - now) / game_clock::rate();
        threads::park_sleep_until(std::chrono::steady_clock::now() + std::min(left, std::chrono::nanoseconds(1000000)));
    }
}
static bool sync_extra_worker_guest(HostThread* ht) {
    if (!ht || ht->argv < mem::kMem2Start + 0x78) return false;
    const uint32_t mgr = ht->argv - 0x78;
    if (mgr + 0xF0 > mem::kMem2End || (mgr & 3)) return false;
    if (ld32(mgr + 0x9C) != ht->guest) return false;
    const uint32_t w0 = ld32(mgr + 0x28);
    if (w0 < mem::kMem2Start || w0 + osthread::kSize > mem::kMem2End || (w0 & 3)) return false;
    const uint32_t w0_name = ld32(w0 + osthread::kName);
    if (w0_name < mem::kMem2Start || w0_name >= mem::kMem2End || mem::read_cstr(w0_name) != kFirstWorkerName) return false;
    if (ld8(mgr) > 1 || ld8(mgr + 1) > 1) return false;
    __atomic_store_n(mem::ptr(mgr + 1), (uint8_t)(extra_thread_enabled() ? 1 : 0), __ATOMIC_SEQ_CST);
    return true;
}

HLE(coreinit, OSSetThreadName) {
    const uint32_t th = arg(c, 0), nm = arg(c, 1);
    st32(th + osthread::kName, nm);
    HostThread* ht = nm ? host_thread(th) : nullptr;
    if (!ht || mem::read_cstr(nm) != kExtraWorkerName) return;
    const bool on = extra_thread_enabled();
    ht->extra_core = true;
    if (on) {
        ht->core = 3;
        if (!ht->holds_core) ht->cpu.core = 3;
    }
    const bool synced = sync_extra_worker_guest(ht);
    if (on) LOG("[thread] extra game thread: %s", synced ? "on" : "manager not found, stays off");
}
HLE(coreinit, OSSetThreadAffinity) {
    st32(arg(c, 0) + osthread::kAffinity, arg(c, 1));
    if (HostThread* ht = host_thread(arg(c, 0))) {
        ht->core = (ht->extra_core && extra_thread_enabled()) ? 3u : core_from_affinity(arg(c, 1), ht->core);  // applies at next schedule
    }
    ret(c, 1);
}
HLE(coreinit, OSGetThreadPriority) { ret(c, ld32(arg(c, 0) + osthread::kBasePrio)); }
HLE(coreinit, OSSetThreadPriority) {
    int32_t prio = (int32_t)arg(c, 1);
    if (prio < 0 || prio >= 32) { ret(c, 0); return; }
    uint32_t th = arg(c, 0);
    st32(th + osthread::kBasePrio, (uint32_t)prio);
    st32(th + osthread::kEffPrio, (uint32_t)prio);
    if (HostThread* ht = host_thread(th)) {
        ht->prio = prio;
        note_contention();
    }
    ret(c, 1);
}
HLE(coreinit, OSGetMainCoreId) { ret(c, 1); }
static void park_default(HostThread* ht) {
    ht->started = true;
    ht->service = true;
    ht->wait_kind = W_SERVICE;
    ht->wst.store(kParked);
}
static std::string default_name(uint32_t core) { return "Default Core " + std::to_string(core); }
HLE(coreinit, OSGetDefaultThread) {
    uint32_t core = arg(c, 0);
    if (core > 2) { ret(c, 0); return; }
    std::lock_guard<std::mutex> lk(g_defaults_m);
    if (!g_defaults[core]) {
        uint32_t stack = mem::runtime_alloc(0x100000, 0x100);
        uint32_t t = mem::runtime_alloc(osthread::kSize, 8);
        park_default(create_thread(t, 0, 0, 0, stack + 0x100000, 0x100000, 16, 1u << core));
        st32(t + 0x5BC, 2);
        const std::string name = default_name(core);
        uint32_t nm = mem::runtime_alloc((uint32_t)name.size() + 1);
        mem::write_cstr(nm, name, (uint32_t)name.size() + 1);
        st32(t + osthread::kName, nm);
        g_defaults[core] = t;
    }
    ret(c, g_defaults[core]);
}

static void default_threads_ss_load() {
    uint32_t found[3] = {};
    for (const mem::AllocRec& a : mem::runtime_alloc_log()) {
        if (a.size != osthread::kSize) continue;
        const uint32_t nm = ld32(a.addr + osthread::kName);
        if (nm < mem::kRuntimeStart || nm >= mem::kHostStart) continue;
        for (uint32_t core = 0; core < 3; core++)
            if (mem::read_cstr(nm) == default_name(core)) found[core] = a.addr;
    }
    std::lock_guard<std::mutex> lk(g_defaults_m);
    found[1] = g_defaults[1];
    for (uint32_t core = 0; core < 3; core++) {
        const uint32_t old = g_defaults[core];
        if (!old || old == found[core]) continue;
        std::lock_guard<std::mutex> tl(g_threads_mutex);
        auto it = g_threads.find(old);
        if (it != g_threads.end() && it->second->service) { delete it->second; g_threads.erase(it); }
    }
    for (uint32_t core = 0; core < 3; core++) {
        const uint32_t t = found[core];
        if (t && t != g_defaults[core] && !host_thread(t)) {
            uint8_t saved[osthread::kSize];
            memcpy(saved, mem::ptr(t), osthread::kSize);
            const uint32_t top = ld32(t + osthread::kStackBase), bot = ld32(t + osthread::kStackEnd);
            if (top >= 8 && top > bot) {
                const uint32_t words[3] = {ld32((top & ~7u) - 8), ld32((top & ~7u) - 4), ld32(bot)};
                park_default(create_thread(t, 0, 0, 0, top, top - bot, 16, ld8(t + osthread::kAttr)));
                memcpy(mem::ptr(t), saved, osthread::kSize);
                st32((top & ~7u) - 8, words[0]);
                st32((top & ~7u) - 4, words[1]);
                st32(bot, words[2]);
            }
        }
        g_defaults[core] = t;
    }
}
HLE(coreinit, OSRunThread) {
    uint32_t guest = arg(c, 0), fn = arg(c, 1);
    if (!guest || !fn) { ret(c, 0); return; }
    uint8_t gs = ld8(guest + osthread::kState);
    if (gs != osthread::NONE && gs != osthread::MORIBUND) { ret(c, 0); return; }
    HostThread* ht = host_thread(guest);
    if (!ht) {
        uint8_t saved[osthread::kSize];
        memcpy(saved, mem::ptr(guest), osthread::kSize);
        uint32_t top = ld32(guest + osthread::kStackBase), bot = ld32(guest + osthread::kStackEnd);
        if (!top || top <= bot) { top = mem::runtime_alloc(0x100000, 0x100) + 0x100000; bot = top - 0x100000; }
        ht = create_thread(guest, 0, 0, 0, top, top - bot, (int)ld32(guest + osthread::kBasePrio), ld32(guest + osthread::kAffinity));
        memcpy(mem::ptr(guest), saved, osthread::kSize);
        st32(guest + osthread::kStackBase, top);
        st32(guest + osthread::kStackEnd, bot);
    }
    pthread_t old_pt{};
    bool join_old = false;
    {
        std::lock_guard<std::mutex> lk(ht->m);
        if (ht->exited && ht->pt_joinable) {
            old_pt = ht->pt;
            join_old = true;
            ht->pt_joinable = false;
        }
        ht->service = false;
        ht->entry = fn;
        ht->argc = arg(c, 2);
        ht->argv = arg(c, 3);
        ht->suspend = 0;
        ht->started = true;
        ht->exited = false;
        ht->exit_value = 0; ht->fate = FateNone; ht->stage = 0;
        ht->chain_pos = 0; ht->resuming = false; ht->forward_to = 0;
        ht->irq_off = false; ht->rejoin = false; ht->woken = false; ht->jump_valid = false;
        ht->wst.store(kRunning);
        st8(guest + osthread::kState, osthread::READY);
        st32(guest + osthread::kSuspend, 0);
        st32(guest + 0x320, 0x74487244);
        st32(guest + osthread::kEntry, fn);
        st32(guest + 0x98, fn);
        st32(guest + 0x14, ht->argc);
        st32(guest + 0x18, ht->argv);
    }
    if (join_old) pthread_join(old_pt, nullptr);
    init_cpu(ht->cpu, ld32(ht->guest + osthread::kStackBase));
    ht->cpu.thread = ht;
    ht->cpu.core = ht->core;
    ht->cpu.preempt = 1;
    start_host_thread(ht);
    ret(c, 1);
}
HLE(coreinit, OSIsThreadTerminated) {
    uint8_t state = ld8(arg(c, 0) + osthread::kState);
    ret(c, state == osthread::MORIBUND || state == osthread::NONE);
}
HLE(coreinit, OSSaveContext) {
    uint32_t x = arg(c, 0);
    if (!x) { ret(c, 0); return; }
    if (t_self && t_self->jump_valid) { t_self->jump_valid = false; return; }
    memset(mem::ptr(x), 0, 0x320);
    st32(x + 0x00, 0x4F53436F);
    st32(x + 0x04, 0x6E747874);
    for (int i = 0; i < 32; i++) st32(x + 8 + 4 * i, i == 3 ? 1 : c->r[i]);
    uint32_t cr = 0;
    for (int i = 0; i < 32; i++) cr |= (uint32_t)(c->cr[i] & 1) << (31 - i);
    st32(x + 0x88, cr);
    st32(x + 0x8C, c->lr);
    st32(x + 0x90, c->ctr);
    st32(x + 0x94, ppc_mfxer(c));
    st32(x + 0x98, c->lr);
    st32(x + 0xB4, c->fpscr);
    for (int i = 0; i < 32; i++) {
        st64(x + 0xB8 + 8 * i, f64_as_u64(c->f[i].ps0));
        st64(x + 0x1E0 + 8 * i, f64_as_u64(c->f[i].ps1));
    }
    for (int i = 0; i < 8; i++) st32(x + 0x1BC + 4 * i, c->gqr[i]);
    const uint32_t guest_core = c->core >= 3u ? 2u : c->core;
    st32(x + 0x1DC, guest_core);
    st32(x + 0x304, t_self ? ld32(t_self->guest + osthread::kAffinity) : (1u << guest_core));
    ret(c, 0);
}
HLE(coreinit, OSLoadContext) {
    uint32_t x = arg(c, 0);
    if (!x) return;
    for (int i = 0; i < 32; i++) c->r[i] = ld32(x + 8 + 4 * i);
    uint32_t cr = ld32(x + 0x88);
    for (int i = 0; i < 32; i++) c->cr[i] = (cr >> (31 - i)) & 1;
    c->lr = ld32(x + 0x8C);
    c->ctr = ld32(x + 0x90);
    ppc_mtxer(c, ld32(x + 0x94));
    c->fpscr = ld32(x + 0xB4);
    for (int i = 0; i < 32; i++) {
        c->f[i].ps0 = u64_as_f64(ld64(x + 0xB8 + 8 * i));
        c->f[i].ps1 = u64_as_f64(ld64(x + 0x1E0 + 8 * i));
    }
    for (int i = 0; i < 8; i++) c->gqr[i] = ld32(x + 0x1BC + 4 * i);
    c->pc = ld32(x + 0x98);
    throw ContextJump{{}, c->pc};
}
HLE(coreinit, OSSwitchStack) {
    uint32_t stack = arg(c, 0);
    uint32_t old = c->r[1];
    c->r[1] = stack;
    ret(c, old);
}
HLE(coreinit, OSSetThreadSpecific) { if (arg(c, 0) < 16) st32(threads::current_thread() + osthread::kSpecific + 4 * arg(c, 0), arg(c, 1)); }
HLE(coreinit, OSGetThreadSpecific) { ret(c, arg(c, 0) < 16 ? ld32(threads::current_thread() + osthread::kSpecific + 4 * arg(c, 0)) : 0); }
HLE(coreinit, OSBlockThreadsOnExit) {}
HLE(coreinit, OSSetExceptionCallback) { ret(c, 0); }
// interrupts off = no rescheduling on this core
HLE(coreinit, OSDisableInterrupts) { ret(c, threads::disable_interrupts()); }
HLE(coreinit, OSRestoreInterrupts) {
    int prev = t_self ? (t_self->irq_off ? 0 : 1) : 1;
    threads::restore_interrupts(c, (int)arg(c, 0));
    ret(c, prev);
}
HLE(coreinit, OSMemoryBarrier) { __atomic_thread_fence(__ATOMIC_SEQ_CST); }
HLE(coreinit, OSSwapAtomic64) {
    uint32_t addr = arg(c, 0);
    if ((addr & 7) == 0) {
        uint64_t* p = (uint64_t*)mem::ptr(addr);
        uint64_t val = __builtin_bswap64(arg64(c, 5));
        uint64_t old = __atomic_exchange_n(p, val, __ATOMIC_SEQ_CST);
        ret64(c, __builtin_bswap64(old));
        return;
    }
    static std::mutex m;
    std::lock_guard<std::mutex> lk(m);
    uint64_t old = ld64(addr);
    st64(addr, arg64(c, 5));
    ret64(c, old);
}


// ---------------------------------------------------------------- host objects
// Host objects keyed by the guest address of the OS object, created on first use and never removed.
// Looked up on every OS call (the game polls message queues in tight loops), so lookups don't lock:
// an insert-only open-addressing table; a claimed slot publishes its object with a release store.
template <typename T>
struct ObjTable {
    static constexpr uint32_t kBits = 13;
    static constexpr uint32_t kSlots = 1u << kBits;
    static constexpr uint32_t kProbeLimit = 32;
    std::atomic<uint32_t> keys[kSlots]{};
    std::atomic<T*> vals[kSlots]{};
    std::mutex overflow_m;
    std::unordered_map<uint32_t, T*> overflow;

    T* get(uint32_t addr) {
        uint32_t i = (addr * 0x9E3779B1u) >> (32 - kBits);
        for (uint32_t n = 0; n < kProbeLimit; n++, i = (i + 1) & (kSlots - 1)) {
            uint32_t k = keys[i].load(std::memory_order_acquire);
            if (k == 0) {
                uint32_t expected = 0;
                if (keys[i].compare_exchange_strong(expected, addr, std::memory_order_acq_rel)) {
                    T* obj = new T();
                    vals[i].store(obj, std::memory_order_release);
                    return obj;
                }
                k = expected;  // another thread claimed the slot first
            }
            if (k == addr) {
                T* obj;
                while (!(obj = vals[i].load(std::memory_order_acquire))) std::this_thread::yield();  // being published
                return obj;
            }
        }
        std::lock_guard<std::mutex> lk(overflow_m);
        T*& p = overflow[addr];
        if (!p) p = new T();
        return p;
    }    // every object (save states); objects being created concurrently may be missed
    template <typename F> void for_each(F f) {
        for (uint32_t i = 0; i < kSlots; i++) {
            uint32_t k = keys[i].load(std::memory_order_acquire);
            T* obj = k ? vals[i].load(std::memory_order_acquire) : nullptr;
            if (obj) f(k, obj);
        }
        std::lock_guard<std::mutex> lk(overflow_m);
        for (auto& [a, p] : overflow)
            if (p) f(a, p);
    }
};

struct WaiterGuard {
    std::atomic<int>& n;
    explicit WaiterGuard(std::atomic<int>& n) : n(n) { n++; }
    ~WaiterGuard() { n--; }
};

struct HMutex {
    static constexpr uintptr_t kContended = 1;
    std::atomic<uintptr_t> state{0};
    std::atomic<int> count{0};
    std::mutex m;
    std::condition_variable cv;
    std::atomic<int> waiters{0};

    const void* owner_ptr() const { return (const void*)(state.load(std::memory_order_acquire) & ~kContended); }
};
static_assert(alignof(HostThread) >= 2 && alignof(Cpu) >= 2);
static ObjTable<HMutex> g_mutexes;
static ObjTable<HMutex> g_fastmutexes;

static inline HMutex* lookup_mutex(uint32_t addr) {
    if (HostThread* t = t_self) {
        auto& e = t->mx_cache[(addr * 0x9E3779B1u) >> 28];
        if (e.addr == addr && e.mx) return e.mx;
        HMutex* mx = g_mutexes.get(addr);
        e = {addr, mx};
        return mx;
    }
    return g_mutexes.get(addr);
}

static inline HMutex* lookup_fastmutex(uint32_t addr) {
    if (HostThread* t = t_self) {
        auto& e = t->fmx_cache[(addr * 0x9E3779B1u) >> 28];
        if (e.addr == addr && e.mx) return e.mx;
        HMutex* mx = g_fastmutexes.get(addr);
        e = {addr, mx};
        return mx;
    }
    return g_fastmutexes.get(addr);
}

static inline uintptr_t mutex_self_bits() {
    return (uintptr_t)(t_self ? (const void*)t_self : (const void*)&t_cpu);
}

static inline void fastmutex_mirror_owned(uint32_t addr, int count) {
    st32(addr + 0x1C, t_self ? t_self->guest : 0);
    st32(addr + 0x20, (uint32_t)count);
}
static inline void fastmutex_mirror_clear(uint32_t addr) {
    st32(addr + 0x1C, 0);
    st32(addr + 0x20, 0);
}

static void mutex_lock_slow(HMutex* mx, uint32_t addr, uintptr_t self_bits, bool fast) {
    std::unique_lock<std::mutex> lk(mx->m);
    for (;;) {
        uintptr_t cur = mx->state.load(std::memory_order_acquire);
        if ((cur & ~HMutex::kContended) == 0) {
            uintptr_t want = self_bits | (mx->waiters.load(std::memory_order_relaxed) > 0 ? HMutex::kContended : 0);
            if (mx->state.compare_exchange_strong(cur, want, std::memory_order_acq_rel, std::memory_order_acquire)) {
                mx->count.store(1, std::memory_order_release);
                if (fast) fastmutex_mirror_owned(addr, 1);
                return;
            }
            continue;
        }
        if ((cur & ~HMutex::kContended) == self_bits) {
            int n = mx->count.fetch_add(1, std::memory_order_acq_rel) + 1;
            if (fast) fastmutex_mirror_owned(addr, n);
            return;
        }
        if (!(cur & HMutex::kContended)) {
            if (!mx->state.compare_exchange_strong(cur, cur | HMutex::kContended, std::memory_order_acq_rel, std::memory_order_acquire))
                continue;
        }
        bool contended = fast && t_self != nullptr;
        if (contended) st32(t_self->guest + 0x66C, addr);
        WaiterGuard wg(mx->waiters);
        try {
            park_wait(lk, mx->cv, [&] {
                uintptr_t s = mx->state.load(std::memory_order_acquire);
                while ((s & ~HMutex::kContended) != 0 && !(s & HMutex::kContended)) {
                    if (mx->state.compare_exchange_weak(s, s | HMutex::kContended, std::memory_order_acq_rel, std::memory_order_acquire))
                        return false;
                }
                return (s & ~HMutex::kContended) == 0;
            }, W_MUTEX, addr);
        } catch (const ThreadRetire&) {
            if (contended) st32(t_self->guest + 0x66C, 0);
            throw;
        }
        if (contended) st32(t_self->guest + 0x66C, 0);
    }
}

static void mutex_unlock_slow(HMutex* mx) {
    bool notify = false;
    {
        std::lock_guard<std::mutex> lk(mx->m);
        mx->state.store(0, std::memory_order_release);
        notify = mx->waiters.load(std::memory_order_relaxed) > 0;
    }
    if (notify) mx->cv.notify_one();
}

static void mutex_lock(uint32_t addr) {
    HMutex* mx = lookup_mutex(addr);
    const uintptr_t self_bits = mutex_self_bits();
    uintptr_t cur = mx->state.load(std::memory_order_relaxed);
    if ((cur & ~HMutex::kContended) == self_bits) { mx->count.fetch_add(1, std::memory_order_relaxed); return; }
    uintptr_t expected = 0;
    if (mx->state.compare_exchange_strong(expected, self_bits, std::memory_order_acq_rel, std::memory_order_relaxed)) {
        mx->count.store(1, std::memory_order_release);
        return;
    }
    mutex_lock_slow(mx, addr, self_bits, false);
}
static bool mutex_trylock(uint32_t addr) {
    HMutex* mx = lookup_mutex(addr);
    const uintptr_t self_bits = mutex_self_bits();
    uintptr_t cur = mx->state.load(std::memory_order_relaxed);
    if ((cur & ~HMutex::kContended) == self_bits) { mx->count.fetch_add(1, std::memory_order_relaxed); return true; }
    if (cur != 0) return false;
    uintptr_t expected = 0;
    if (mx->state.compare_exchange_strong(expected, self_bits, std::memory_order_acq_rel, std::memory_order_relaxed)) {
        mx->count.store(1, std::memory_order_release);
        return true;
    }
    return false;
}
static void mutex_unlock(uint32_t addr) {
    HMutex* mx = lookup_mutex(addr);
    const uintptr_t self_bits = mutex_self_bits();
    uintptr_t cur = mx->state.load(std::memory_order_relaxed);
    if ((cur & ~HMutex::kContended) != self_bits) return;
    if (mx->count.fetch_sub(1, std::memory_order_acq_rel) > 1) return;
    uintptr_t expected = self_bits;
    if (mx->state.compare_exchange_strong(expected, 0, std::memory_order_release, std::memory_order_relaxed)) return;
    mutex_unlock_slow(mx);
}

void ghs_os_mutex_init(uint32_t addr) {
    HMutex* mx = lookup_mutex(addr);
    {
        std::lock_guard<std::mutex> lk(mx->m);
        mx->state.store(0, std::memory_order_release);
        mx->count.store(0, std::memory_order_release);
    }
    mx->cv.notify_all();
    st32(addr, 0x6D557458);
    memset(mem::ptr(addr + 4), 0, 0x20);
    st32(addr + 0x14, addr);
}
void ghs_os_mutex_lock(uint32_t addr) { mutex_lock(addr); }
void ghs_os_mutex_unlock(uint32_t addr) { mutex_unlock(addr); }

HLE(coreinit, OSInitMutex) { ghs_os_mutex_init(arg(c, 0)); }
HLE(coreinit, OSLockMutex) { mutex_lock(arg(c, 0)); }
HLE(coreinit, OSTryLockMutex) { ret(c, mutex_trylock(arg(c, 0))); }
HLE(coreinit, OSUnlockMutex) { mutex_unlock(arg(c, 0)); }
static void fastmutex_lock(uint32_t addr) {
    HMutex* mx = lookup_fastmutex(addr);
    const uintptr_t self_bits = mutex_self_bits();
    uintptr_t cur = mx->state.load(std::memory_order_relaxed);
    if ((cur & ~HMutex::kContended) == self_bits) {
        int n = mx->count.fetch_add(1, std::memory_order_relaxed) + 1;
        fastmutex_mirror_owned(addr, n);
        return;
    }
    uintptr_t expected = 0;
    if (mx->state.compare_exchange_strong(expected, self_bits, std::memory_order_acq_rel, std::memory_order_relaxed)) {
        mx->count.store(1, std::memory_order_release);
        fastmutex_mirror_owned(addr, 1);
        return;
    }
    mutex_lock_slow(mx, addr, self_bits, true);
}
static bool fastmutex_trylock(uint32_t addr) {
    HMutex* mx = lookup_fastmutex(addr);
    const uintptr_t self_bits = mutex_self_bits();
    uintptr_t cur = mx->state.load(std::memory_order_relaxed);
    if ((cur & ~HMutex::kContended) == self_bits) {
        int n = mx->count.fetch_add(1, std::memory_order_relaxed) + 1;
        fastmutex_mirror_owned(addr, n);
        return true;
    }
    if (cur != 0) return false;
    uintptr_t expected = 0;
    if (mx->state.compare_exchange_strong(expected, self_bits, std::memory_order_acq_rel, std::memory_order_relaxed)) {
        mx->count.store(1, std::memory_order_release);
        fastmutex_mirror_owned(addr, 1);
        return true;
    }
    return false;
}
static void fastmutex_unlock(uint32_t addr) {
    HMutex* mx = lookup_fastmutex(addr);
    const uintptr_t self_bits = mutex_self_bits();
    uintptr_t cur = mx->state.load(std::memory_order_relaxed);
    if ((cur & ~HMutex::kContended) != self_bits) return;
    int left = mx->count.fetch_sub(1, std::memory_order_acq_rel) - 1;
    if (left > 0) {
        fastmutex_mirror_owned(addr, left);
        return;
    }
    fastmutex_mirror_clear(addr);
    uintptr_t expected = self_bits;
    if (mx->state.compare_exchange_strong(expected, 0, std::memory_order_release, std::memory_order_relaxed)) return;
    mutex_unlock_slow(mx);
}
HLE(coreinit, OSFastMutex_Init) {
    uint32_t m = arg(c, 0);
    st32(m + 0x00, 0x664D7458);
    st32(m + 0x04, arg(c, 1));
    st32(m + 0x08, 0);
    st32(m + 0x0C, 0);
    st32(m + 0x10, 0);
    st32(m + 0x14, 0);
    st32(m + 0x18, 0);
    st32(m + 0x1C, 0);
    st32(m + 0x20, 0);
    st32(m + 0x24, 0);
    st32(m + 0x28, 0);
    HMutex* mx = lookup_fastmutex(m);
    {
        std::lock_guard<std::mutex> lk(mx->m);
        mx->state.store(0, std::memory_order_release);
        mx->count.store(0, std::memory_order_release);
    }
    mx->cv.notify_all();
}
HLE(coreinit, OSFastMutex_Lock) { fastmutex_lock(arg(c, 0)); }
HLE(coreinit, OSFastMutex_TryLock) { ret(c, fastmutex_trylock(arg(c, 0))); }
HLE(coreinit, OSFastMutex_Unlock) { fastmutex_unlock(arg(c, 0)); }

// The game's script builder keeps the list of scripts (+0x134) locked while it binds or drops one and then asks for the script engine (+0x23C).
// The main thread keeps the engine locked for the whole run of a script, which may ask for the list: with bad timing both waited for ever.
// The builder therefore takes both locks at once and holds neither while it waits. The main thread can drop a script too, with the list
// already its own: it keeps the list while it waits here, which is safe because the builder never asks for the list with only the engine.
constexpr uint32_t kScriptEngine = 0x23C - 0x134;

HLE(builder, LockBoth) {
    uint32_t wait = arg(c, 0), then = wait + kScriptEngine;
    for (;;) {
        fastmutex_lock(wait);
        if (fastmutex_trylock(then)) return;
        fastmutex_unlock(wait);
        std::swap(wait, then);
    }
}
HLE(builder, UnlockBoth) {
    fastmutex_unlock(arg(c, 0) + kScriptEngine);
    fastmutex_unlock(arg(c, 0));
}

struct HSemaphore {
    std::mutex m;
    std::condition_variable cv;
    int32_t count = 0;
    std::atomic<int> waiters{0};
};
static ObjTable<HSemaphore> g_semaphores;

static void sem_init(Cpu* c, uint32_t user_data) {
    HSemaphore* sm = g_semaphores.get(arg(c, 0));
    {
        std::lock_guard<std::mutex> lk(sm->m);
        sm->count = (int32_t)arg(c, 1);
        st32(arg(c, 0), 0x73506852);
        st32(arg(c, 0) + 4, user_data);
        st32(arg(c, 0) + 8, 0);
        st32(arg(c, 0) + 0xC, arg(c, 1));
        st32(arg(c, 0) + 0x10, 0);
        st32(arg(c, 0) + 0x14, 0);
        st32(arg(c, 0) + 0x18, arg(c, 0));
        st32(arg(c, 0) + 0x1C, 0);
    }
    sm->cv.notify_all();
}
HLE(coreinit, OSInitSemaphoreEx) { sem_init(c, arg(c, 2)); }
HLE(coreinit, OSInitSemaphore) { sem_init(c, 0); }
HLE(coreinit, OSWaitSemaphore) {
    HSemaphore* sm = g_semaphores.get(arg(c, 0));
    std::unique_lock<std::mutex> lk(sm->m);
    if (sm->count <= 0) {
        WaiterGuard wg(sm->waiters);
        while (sm->count <= 0) park_wait(lk, sm->cv, [&] { return sm->count > 0; }, W_SEMA, arg(c, 0));
    }
    int32_t prev = sm->count--;
    st32(arg(c, 0) + 0xC, (uint32_t)sm->count);
    ret(c, (uint32_t)prev);
}
HLE(coreinit, OSTryWaitSemaphore) {
    HSemaphore* sm = g_semaphores.get(arg(c, 0));
    std::lock_guard<std::mutex> lk(sm->m);
    int32_t prev = sm->count;
    if (prev > 0) {
        sm->count = prev - 1;
        st32(arg(c, 0) + 0xC, (uint32_t)sm->count);
    }
    ret(c, (uint32_t)prev);
}
HLE(coreinit, OSSignalSemaphore) {
    HSemaphore* sm = g_semaphores.get(arg(c, 0));
    int32_t prev;
    bool notify = false;
    {
        std::lock_guard<std::mutex> lk(sm->m);
        prev = sm->count++;
        st32(arg(c, 0) + 0xC, (uint32_t)sm->count);
        notify = sm->waiters.load(std::memory_order_relaxed) > 0;
    }
    if (notify) sm->cv.notify_one();
    ret(c, (uint32_t)prev);
}
HLE(coreinit, OSGetSemaphoreCount) {
    HSemaphore* sm = g_semaphores.get(arg(c, 0));
    std::lock_guard<std::mutex> lk(sm->m);
    ret(c, (uint32_t)sm->count);
}

// GHS C library locks
static uint32_t g_ghs_lock = 0xC0FFEE00;
HLE(coreinit, __ghsLock) { mutex_lock(g_ghs_lock); }
HLE(coreinit, __ghsUnlock) { mutex_unlock(g_ghs_lock); }

// OSEvent. Like Cafe OS, a signal wakes the threads waiting at that moment (a manual-reset event:
// all of them; an auto-reset event: one, without becoming signaled); they return even if the event
// is reset before they run (the game pulses events: signal, then reset at once).
struct HEvent {
    std::mutex m;
    std::condition_variable cv;
    bool signaled = false;
    bool auto_reset = false;
    std::deque<HostThread*> waiters;
    std::atomic<int> cv_waiters{0};
};
static ObjTable<HEvent> g_events;

static inline HEvent* lookup_event(uint32_t addr) {
    if (HostThread* t = t_self) {
        auto& e = t->ev_cache[(addr * 0x9E3779B1u) >> 28];
        if (e.addr == addr && e.ev) return e.ev;
        HEvent* ev = g_events.get(addr);
        e = {addr, ev};
        return ev;
    }
    return g_events.get(addr);
}

static void wake_timed_events() {
    g_events.for_each([](uint32_t, HEvent* event) {
        std::lock_guard<std::mutex> lock(event->m);
        event->cv.notify_all();
    });
}

static void event_wake(HostThread* w) {
    w->woken_from_own_core = t_self && t_self->core == w->core;
    w->woken = true;
}

static bool event_wait(uint32_t addr, const std::chrono::steady_clock::time_point* deadline, const uint64_t* simulation_deadline = nullptr) {
    HEvent* ev = lookup_event(addr);
    HostThread* t = t_self;
    std::unique_lock<std::mutex> lk(ev->m);
    if (t && t->rejoin) {
        t->rejoin = false;
        WaiterGuard wg(ev->cv_waiters);
        if (park_wait(lk, ev->cv, [&] { return t->woken.load(); }, W_EVENT, addr, deadline, simulation_deadline)) return true;
        std::erase(ev->waiters, t);
        return false;
    }
    if (ev->signaled) {
        if (ev->auto_reset) ev->signaled = false;
        return true;
    }
    if (!t) {  // not a guest thread
        WaiterGuard wg(ev->cv_waiters);
        bool ok = park_wait(lk, ev->cv, [&] { return ev->signaled; }, W_EVENT, addr, deadline, simulation_deadline);
        if (ok && ev->auto_reset) ev->signaled = false;
        return ok;
    }
    t->woken = false;
    ev->waiters.push_back(t);
    const uint32_t place = t->cpu.lr ^ addr;
    const auto limit = threads::ShortWaits::limit();
    const auto began = std::chrono::steady_clock::now();
    if (!deadline && t->holds_core && t->quick.likely(place)) {
        lk.unlock();
        bool woken;
        {
            woken = threads::spin_until(t->woken, began + limit,
                                        [&] { return __atomic_load_n(&t->cpu.preempt, __ATOMIC_RELAXED) != 0; });
        }
        if (woken) {
            if (platform::detailed_log()) frame_log::g_spins.fetch_add(1, std::memory_order_relaxed);
            t->quick.note(place, true);
            return true;
        }
        lk.lock();
    }
    if (platform::detailed_log()) frame_log::g_sleeps.fetch_add(1, std::memory_order_relaxed);
    {
        WaiterGuard wg(ev->cv_waiters);
        if (park_wait(lk, ev->cv, [&] { return t->woken.load(); }, W_EVENT, addr, deadline, simulation_deadline)) {
            if (!deadline) t->quick.note(place, !t->woken_from_own_core && std::chrono::steady_clock::now() - began < limit);
            return true;
        }
    }
    for (auto it = ev->waiters.begin(); it != ev->waiters.end(); ++it)  // timed out
        if (*it == t) { ev->waiters.erase(it); break; }
    return false;
}

HLE(coreinit, OSInitEvent) {
    uint32_t e = arg(c, 0);
    if (g_trace_msg) LOG("[evt] init %08X signaled=%u auto=%u lr=%08X", e, arg(c, 1), arg(c, 2), c->lr);
    HEvent* ev = lookup_event(e);
    {
        std::lock_guard<std::mutex> lk(ev->m);
        ev->signaled = arg(c, 1) != 0;
        ev->auto_reset = arg(c, 2) != 0;  // OS_EVENT_MODE_AUTO = 1
    }
    if (ev->signaled) ev->cv.notify_all();
    st32(e, 0x65566E54);              // "eVnT"
}
HLE(coreinit, OSSignalEvent) {
    if (g_trace_msg) LOG("[evt] signal %08X lr=%08X thread=%08X", arg(c, 0), c->lr, threads::current_thread());
    HEvent* ev = lookup_event(arg(c, 0));
    bool notify = false;
    {
        std::lock_guard<std::mutex> lk(ev->m);
        if (ev->auto_reset && !ev->waiters.empty()) {
            event_wake(ev->waiters.front());
            ev->waiters.pop_front();
        } else {
            ev->signaled = true;
            for (HostThread* w : ev->waiters) event_wake(w);
            ev->waiters.clear();
        }
        notify = ev->cv_waiters > 0;
    }
    if (notify) ev->cv.notify_all();
}
HLE(coreinit, OSResetEvent) {
    if (g_trace_msg) LOG("[evt] reset %08X lr=%08X", arg(c, 0), c->lr);
    HEvent* ev = lookup_event(arg(c, 0));
    std::lock_guard<std::mutex> lk(ev->m);
    ev->signaled = false;
}
HLE(coreinit, OSWaitEvent) {
    if (g_trace_msg) LOG("[evt] wait %08X lr=%08X thread=%08X", arg(c, 0), c->lr, threads::current_thread());
    event_wait(arg(c, 0), nullptr);
}
HLE(coreinit, OSWaitEventWithTimeout) {
    auto deadline = std::chrono::steady_clock::now() + ticks_to_ns(arg64(c, 5));
    const auto simulation_deadline = timebase::simulation_now() + arg64(c, 5);
    ret(c, event_wait(arg(c, 0), &deadline, &simulation_deadline));
}

// OSMessageQueue: messages are 16 bytes
struct HQueue {
    std::mutex m;
    std::condition_variable cv;
    std::deque<std::array<uint32_t, 4>> msgs;
    uint32_t capacity = 0;
    std::atomic<int> waiters{0};
};
static ObjTable<HQueue> g_queues;

static bool guest_queue(uint32_t q) { return ld32(q + 0x2C) && ld32(q + 0x30); }

HLE(coreinit, OSInitMessageQueue) {
    uint32_t q = arg(c, 0);
    if (g_trace_msg) LOG("[msg] init q=%08X count=%u", q, arg(c, 2));
    HQueue* hq = g_queues.get(q);
    {
        std::lock_guard<std::mutex> lk(hq->m);
        hq->msgs.clear();
        hq->capacity = arg(c, 2);
    }
    hq->cv.notify_all();
    st32(q, 0x6D536751); st32(q + 4, 0); st32(q + 8, 0); st32(q + 0x2C, arg(c, 1)); st32(q + 0x30, arg(c, 2)); st32(q + 0x34, 0); st32(q + 0x38, 0);
}
HLE(coreinit, OSSendMessage) {
    HQueue* q = g_queues.get(arg(c, 0));
    uint32_t m = arg(c, 1), flags = arg(c, 2);
    std::array<uint32_t, 4> msg{ld32(m), ld32(m + 4), ld32(m + 8), ld32(m + 12)};
    if (g_trace_msg)
        LOG("[msg] send q=%08X msg=%08X %08X flags=%X lr=%08X thread=%08X", arg(c, 0), msg[0], msg[1], flags, c->lr,
            threads::current_thread());
    bool notify = false;
    {
        std::unique_lock<std::mutex> lk(q->m);
        if (guest_queue(arg(c, 0))) {
            uint32_t qa = arg(c, 0), n = ld32(qa + 0x30);
            if (ld32(qa + 0x38) >= n) {
                if (!(flags & 1)) { ret(c, 0); return; }
                WaiterGuard wg(q->waiters);
                while (ld32(qa + 0x38) >= n) { auto dl = std::chrono::steady_clock::now() + std::chrono::milliseconds(1); park_wait(lk, q->cv, [&] { return ld32(qa + 0x38) < n; }, W_MSG_SEND, qa, &dl); }
            }
            uint32_t first = ld32(qa + 0x34), at = (first + ld32(qa + 0x38)) % n;
            if (flags & 2) { first = (first + n - 1) % n; st32(qa + 0x34, first); at = first; }
            for (int i = 0; i < 4; i++) st32(ld32(qa + 0x2C) + 16 * at + 4 * i, msg[i]);
            st32(qa + 0x38, ld32(qa + 0x38) + 1);
        } else {
            if (q->msgs.size() >= q->capacity) {
                if (!(flags & 1)) { ret(c, 0); return; }
                WaiterGuard wg(q->waiters);
                park_wait(lk, q->cv, [&] { return q->msgs.size() < q->capacity; }, W_MSG_SEND, arg(c, 0));
            }
            if (flags & 2) q->msgs.push_front(msg); else q->msgs.push_back(msg);
        }
        notify = q->waiters > 0;
    }
    if (notify) q->cv.notify_all();
    ret(c, 1);
}
HLE(coreinit, OSReceiveMessage) {
    HQueue* q = g_queues.get(arg(c, 0));
    uint32_t m = arg(c, 1), flags = arg(c, 2);
    std::array<uint32_t, 4> msg;
    if (g_trace_msg) LOG("[msg] recv q=%08X flags=%X lr=%08X thread=%08X", arg(c, 0), flags, c->lr, threads::current_thread());
    bool notify = false;
    {
        std::unique_lock<std::mutex> lk(q->m);
        if (guest_queue(arg(c, 0))) {
            uint32_t qa = arg(c, 0);
            if (!ld32(qa + 0x38)) {
                if (!(flags & 1)) { ret(c, 0); return; }
                WaiterGuard wg(q->waiters);
                park_wait(lk, q->cv, [&] { return ld32(qa + 0x38) != 0; }, W_MSG_RECV, qa);
            }
            uint32_t first = ld32(qa + 0x34);
            for (int i = 0; i < 4; i++) msg[i] = ld32(ld32(qa + 0x2C) + 16 * first + 4 * i);
            st32(qa + 0x34, (first + 1) % ld32(qa + 0x30));
            st32(qa + 0x38, ld32(qa + 0x38) - 1);
        } else {
        if (q->msgs.empty()) {
            if (!(flags & 1)) { ret(c, 0); return; }
            WaiterGuard wg(q->waiters);
            park_wait(lk, q->cv, [&] { return !q->msgs.empty(); }, W_MSG_RECV, arg(c, 0));
        }
        msg = q->msgs.front();
        q->msgs.pop_front();
        }
        notify = q->waiters > 0;
    }
    if (notify) q->cv.notify_all();
    m = arg(c, 1);
    for (int i = 0; i < 4; i++) st32(m + 4 * i, msg[i]);
    ret(c, 1);
}

// OSThreadQueue / OSSleepThread: sleepers wait on a condition keyed by the queue; a wakeup sets the
// token of every thread sleeping at that moment
struct HSleep {
    std::mutex m;
    std::condition_variable cv;
    std::vector<HostThread*> waiters;
    uint64_t gen = 0;  // for sleepers that are not guest threads
};
static ObjTable<HSleep> g_sleepq;
HLE(coreinit, OSInitThreadQueue) { g_sleepq.get(arg(c, 0)); }  // sleepers (if any) keep waiting for a wakeup
HLE(coreinit, OSSleepThread) {
    HSleep* q = g_sleepq.get(arg(c, 0));
    std::unique_lock<std::mutex> lk(q->m);
    HostThread* t = t_self;
    if (!t) {
        uint64_t g = q->gen;
        park_wait(lk, q->cv, [&] { return q->gen != g; }, W_SLEEPQ, arg(c, 0));
        return;
    }
    if (t->rejoin) t->rejoin = false;  // a rebuilt thread back in its saved wait: listed (or woken) already
    else {
        t->woken = false;
        q->waiters.push_back(t);
    }
    park_wait(lk, q->cv, [&] { return t->woken.load(); }, W_SLEEPQ, arg(c, 0));
}

struct HRendezvous {
    std::mutex m;
    std::condition_variable cv;
    threads::RendezvousCores cores;
};
static ObjTable<HRendezvous> g_rdv;
HLE(coreinit, OSInitRendezvous) {
    HRendezvous* r = g_rdv.get(arg(c, 0));
    std::lock_guard<std::mutex> lk(r->m);
    r->cores.reset();
}
static bool rendezvous_wait(Cpu* c, uint32_t addr, uint32_t mask, int64_t timeout_ns) {
    HRendezvous* r = g_rdv.get(addr);
    const uint32_t core = guest_core_id(t_self);
    const auto t0 = std::chrono::steady_clock::now();
    std::unique_lock<std::mutex> lk(r->m);
    if (t_self && t_self->rejoin) t_self->rejoin = false;
    else r->cores.arrive(core);
    r->cv.notify_all();
    auto done = [&] { return r->cores.complete(mask); };
    bool ok;
    if (timeout_ns < 0) ok = park_wait(lk, r->cv, done, W_RDV, addr);
    else {
        const auto deadline = t0 + std::chrono::nanoseconds(timeout_ns);
        const uint64_t simulation_deadline =
            timebase::simulation_now() + (uint64_t)((unsigned __int128)timeout_ns * timebase::kTicksPerSec / 1000000000ull);
        ok = park_wait(lk, r->cv, done, W_RDV, addr, &deadline, &simulation_deadline);
    }
    return ok;
}
HLE(coreinit, OSWaitRendezvous) {
    rendezvous_wait(c, arg(c, 0), arg(c, 1), -1);
    ret(c, 1);
}
HLE(coreinit, OSWaitRendezvousWithTimeout) {
    const int64_t timeout = (int64_t)arg64(c, 5);
    ret(c, rendezvous_wait(c, arg(c, 0), arg(c, 1), timeout == -1 ? -1 : std::max<int64_t>(timeout, 0)) ? 1 : 0);
}

// ---------------------------------------------------------------- alarms
// One host thread fires all alarms and runs their guest callbacks.
struct Alarm {
    uint32_t core;
    uint32_t guest;
    uint64_t when;
    uint64_t period;
    uint32_t callback;
    uint64_t serial;
};
// never destroyed (no_destroy.h): the detached alarm thread waits on g_alarm_cv (with no timeout while no alarm is set)
// and reads the queue until the process ends
static NoDestroy<std::mutex> g_alarm_mutex_store;
static std::mutex& g_alarm_mutex = g_alarm_mutex_store.value;
static NoDestroy<std::condition_variable> g_alarm_cv_store;
static std::condition_variable& g_alarm_cv = g_alarm_cv_store.value;
static NoDestroy<std::multimap<uint64_t, Alarm>> g_alarm_queue_store;
static std::multimap<uint64_t, Alarm>& g_alarm_queue = g_alarm_queue_store.value;
static NoDestroy<std::unordered_map<uint32_t, uint64_t>> g_alarm_serial_store;
static std::unordered_map<uint32_t, uint64_t>& g_alarm_serial = g_alarm_serial_store.value;  // alarm -> active serial (0 = cancelled)
static uint64_t g_next_serial = 1;
static bool g_alarm_thread_started = false;

static void alarm_thread() {
    Cpu* c = threads::make_service_cpu("alarm", 0x20000);
    platform::set_thread_name("alarm");
    std::unique_lock<std::mutex> lk(g_alarm_mutex);
    for (;;) {
        if (g_alarm_queue.empty()) { g_alarm_cv.wait(lk); continue; }
        auto it = g_alarm_queue.begin();
        if (g_alarm_serial[it->second.guest] != it->second.serial) {
            g_alarm_queue.erase(it);
            continue;
        }
        uint64_t now = timebase::simulation_now();
        if (it->first > now) {
            if (timebase::g_still_at.load()) {
                g_alarm_cv.wait(lk);
                continue;
            }
            g_alarm_cv.wait_for(lk, ticks_to_ns(it->first - now) / game_clock::rate());
            continue;
        }
        // busy from here: the alarm queue changes and the callback runs (a save state waits for it)
        lk.unlock();
        threads::service_begin();
        lk.lock();
        it = g_alarm_queue.begin();
        if (it == g_alarm_queue.end() || it->first > timebase::simulation_now()) {
            threads::service_end();
            continue;
        }
        Alarm a = it->second;
        g_alarm_queue.erase(it);
        if (g_alarm_serial[a.guest] != a.serial) { threads::service_end(); continue; }  // cancelled or re-armed
        if (a.period) {
            a.when += a.period;
            if (a.when < now) a.when = now + a.period;
            g_alarm_queue.emplace(a.when, a);
        }
        lk.unlock();
        threads::set_service_core(a.core);
        bool took = threads::ensure_core();
        lk.lock();
        const bool armed = g_alarm_serial[a.guest] == a.serial;
        if (armed && !a.period) g_alarm_serial[a.guest] = 0;
        lk.unlock();
        if (armed) guest_call(c, a.callback, {a.guest, 0});
        if (took) threads::release_core();
        threads::service_end();
        lk.lock();
    }
}

static void set_timed_still(bool on) {
    g_tick.set_still(on);
    std::lock_guard<std::mutex> lk(g_alarm_mutex);
    g_alarm_cv.notify_all();
}

static void arm_alarm(uint32_t alarm, uint64_t when, uint64_t period, uint32_t cb) {
    std::lock_guard<std::mutex> lk(g_alarm_mutex);
    if (!g_alarm_thread_started) {
        g_alarm_thread_started = true;
        std::thread(alarm_thread).detach();
    }
    uint64_t s = g_next_serial++;
    g_alarm_serial[alarm] = s;
    g_alarm_queue.emplace(when, Alarm{t_self ? t_self->core : 1u, alarm, when, period, cb, s});
    g_alarm_cv.notify_all();
    g_tick.notify();
}

// OSAlarm layout (Cemu): +0x04 name, +0x0C callback, +0x10 tag, +0x18 nextFire, +0x28 period, +0x30 tick, +0x38 userData
HLE(coreinit, OSCreateAlarm) {
    memset(mem::ptr(arg(c, 0)), 0, 0x58);
    st32(arg(c, 0), 0x614C724D);  // "aLrM"
}
HLE(coreinit, OSSetAlarm) {
    uint32_t alarm = arg(c, 0), cb = c->r[7];
    uint64_t delay = arg64(c, 5);
    st32(alarm + 0x0C, cb);
    arm_alarm(alarm, timebase::simulation_now() + delay, 0, cb);
    ret(c, 1);
}
HLE(coreinit, OSSetPeriodicAlarm) {
    uint32_t alarm = arg(c, 0), cb = c->r[9];
    // the start is an OSTime (the game passes OSGetTime() + ..., JUTXfb 028A22D8)
    uint64_t start = timebase::to_host(os_time::to_guest(arg64(c, 5))), period = arg64(c, 7);
    st32(alarm + 0x0C, cb);
    uint64_t now = timebase::simulation_now();
    uint64_t when = start;
    if (when < now && period) when += ((now - start) / period + 1) * period;
    arm_alarm(alarm, when, period, cb);
    ret(c, 1);
}
HLE(coreinit, OSCancelAlarm) {
    std::lock_guard<std::mutex> lk(g_alarm_mutex);
    g_alarm_serial[arg(c, 0)] = 0;
    g_alarm_cv.notify_all();
    g_tick.notify();
    ret(c, 1);
}
HLE(coreinit, OSSetAlarmUserData) { st32(arg(c, 0) + 0x38, arg(c, 1)); }
HLE(coreinit, OSGetAlarmUserData) { ret(c, ld32(arg(c, 0) + 0x38)); }

namespace os_time {
static std::atomic<int64_t> g_bias{0};
static std::atomic<bool> g_bias_ready{false};
static std::once_flag g_bias_once;
static void init_bias() {
    if (g_bias_ready.load(std::memory_order_acquire)) return;
    std::call_once(g_bias_once, [] {
        const char* why = nullptr;
        g_bias = start_bias(getenv("PAINTSPLASH_OS_TIME"), fixed_seed::enabled(), host_now(), timebase::guest_now(), &why);
        if (why) LOG("[time] %s", why);
        const Calendar t = to_calendar(g_bias.load() + (int64_t)timebase::guest_now());
        LOG("[time] calendar clock (OSGetTime): %04d-%02d-%02d %02d:%02d:%02d (%s)", t.year, t.mon + 1, t.mday, t.hour, t.min,
            t.sec, getenv("PAINTSPLASH_OS_TIME") && *getenv("PAINTSPLASH_OS_TIME") ? "PAINTSPLASH_OS_TIME" : fixed_seed::enabled() ? "fixed: PAINTSPLASH_TEST_FIXED_SEED" : "host clock");
        g_bias_ready.store(true, std::memory_order_release);
    });
}
int64_t bias() {
    init_bias();
    return g_bias.load(std::memory_order_relaxed);
}
void set_bias(int64_t b) {
    init_bias();
    const int64_t before = g_bias.exchange(b, std::memory_order_relaxed);
    if (b != before) LOG("[time] save state: the calendar clock continues %+.0f s from this run's", double(b - before) / kTicksPerSec);
}
uint64_t now() { return timebase::guest_now() + (uint64_t)bias(); }
uint64_t to_guest(uint64_t os_ticks) {
    // a time from OSGetSystemTime (far below the bias) is already guest time
    return os_ticks >= (uint64_t)bias() ? os_ticks - (uint64_t)bias() : os_ticks;
}
}  // namespace os_time

HLE(coreinit, OSGetTime) { ret64(c, os_time::now()); }
HLE(coreinit, OSGetSystemTime) { ret64(c, timebase::guest_now()); }
HLE(coreinit, OSGetTick) { ret(c, (uint32_t)timebase::guest_now()); }

HLE(coreinit, OSTicksToCalendarTime) {
    // OSCalendarTime: sec, min, hour, mday, mon, year, wday, yday, msec, usec (int32 each)
    const int64_t ticks = (int64_t)arg64(c, 3);
    const uint32_t out = arg(c, 2);
    const os_time::Calendar t = os_time::to_calendar(ticks);
    const int32_t v[10] = {t.sec, t.min, t.hour, t.mday, t.mon, t.year, t.wday, t.yday, t.msec, t.usec};
    for (int i = 0; i < 10; i++) st32(out + 4 * i, (uint32_t)v[i]);
}

// ---------------------------------------------------------------- save states

namespace threads {
static std::string thread_name(HostThread* t) {
    uint32_t n = ld32(t->guest + osthread::kName);
    std::string s = n >= 0x10000 ? mem::read_cstr(n) : "";
    char buf[32];
    snprintf(buf, sizeof buf, "%08X", t->guest);
    return (s.empty() ? std::string("?") : s) + "@" + buf;
}

bool quiesce(int timeout_ms, std::string& busy, int entry_mode, int entry_after_ms) {
    HostThread* me = t_self;
    legacy_freeze_attempts.emplace_back();
    {
        std::lock_guard<std::mutex> l(g_frz_m);
        auto& claim = legacy_freeze_attempts.back();
        if (g_frozen.load(std::memory_order_acquire) && me && g_frz_owner == me) return true;
        if (g_frozen.load(std::memory_order_acquire) || !g_freeze_ownership.claim(detail::FreezeKind::Legacy, freeze_owner_tag(), claim)) {
            busy = "another freeze already owns the requester";
            return false;
        }
        g_frozen.store(true, std::memory_order_seq_cst);
        g_frz_owner = me;
    }
    if (me) me->wst.store(kRequester);
    block_begin();  // the other threads on our core can run to their waits
    auto start = std::chrono::steady_clock::now();
    auto end = start + std::chrono::milliseconds(timeout_ms);
    for (;;) {
        if (entry_mode && std::chrono::steady_clock::now() - start >= std::chrono::milliseconds(entry_after_ms)) {
            g_entry_parks = entry_mode;
            for (uint32_t k = 0; k < kMaxCores; k++) g_core_preempt[k] = 1;  // running threads look at their next function entry
            for (CoreSched& k : g_sched) {
                std::lock_guard<std::mutex> lk(k.m);
                wake_ready(k);
            }
            std::lock_guard<std::mutex> lk(g_threads_mutex);
            for (auto& [g, t] : g_threads) set_cpu_preempt(t->cpu, true);
        }
        bool all_parked = true;
        {  // unparking first: the opposite order of the writes in park_gate
            std::lock_guard<std::mutex> lk(g_threads_mutex);
            for (auto& [g, t] : g_threads) {
                if (t == me || !t->started || t->exited) continue;
                if (t->unparking.load(std::memory_order_seq_cst) || t->wst.load(std::memory_order_seq_cst) != kParked) {
                    all_parked = false;
                    break;
                }
            }
        }
        if (all_parked) {
            busy.clear();
            g_entry_parks = 0;
            std::lock_guard lock(g_frz_m);
            return g_freeze_ownership.current(legacy_freeze_attempts.back());
        }
        if (std::chrono::steady_clock::now() > end) {
            busy.clear();
            {
                std::lock_guard<std::mutex> lk(g_threads_mutex);
                for (auto& [g, t] : g_threads) {
                    if (t == me || !t->started || t->exited) continue;
                    if (t->unparking.load(std::memory_order_seq_cst) || t->wst.load(std::memory_order_seq_cst) != kParked) {
                        char buf[64];
                        snprintf(buf, sizeof buf, "(lr %08X)", __atomic_load_n(&t->cpu.lr, __ATOMIC_RELAXED));
                        busy += " " + thread_name(t) + buf;
                    }
                }
            }
            g_entry_parks = 0;
            return false;
        }
        std::this_thread::sleep_for(std::chrono::microseconds(200));
    }
}

static void queue_by_core() {
    std::vector<HostThread*> moved;
    for (uint32_t core = 0; core < kMaxCores; core++) {
        CoreSched& k = g_sched[core];
        std::lock_guard<std::mutex> lk(k.m);
        std::erase_if(k.ready, [&](HostThread* t) {
            if (t->core == core || t->wst.load() != kParked) return false;
            moved.push_back(t);
            return true;
        });
        wake_ready(k);
    }
    for (HostThread* t : moved) core_queue(t);
    note_contention();
}

void thaw() {
    if (legacy_freeze_attempts.empty()) return;
    const auto claim = legacy_freeze_attempts.back();
    legacy_freeze_attempts.pop_back();
    if (!claim.epoch) return;
    {
        std::lock_guard<std::mutex> l(g_frz_m);
        if (!g_freeze_ownership.release(claim)) return;
        g_entry_parks = 0;
        queue_by_core();
        g_frozen.store(false, std::memory_order_release);
        g_frz_owner = nullptr;
    }
    g_frz_cv.notify_all();
    HostThread* me = t_self;
    block_end();
    if (me) me->wst.store(kRunning);
}

void dump_state() {
    static const char* kinds[] = {"running", "mutex", "event", "message send", "message receive", "sleep queue",
                                  "join", "rendezvous", "sleep", "service", "entry", "semaphore"};
    std::unique_lock<std::mutex> lk(g_threads_mutex, std::defer_lock);
    for (int i = 0; i < 50 && !lk.try_lock(); i++) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    LOG("[watchdog] guest threads%s", lk.owns_lock() ? ":" : ": thread list locked");
    auto guest_ok = [](uint32_t a) { return a >= 0x01000000u && a < 0xF0000000u && !(a & 3); };
    if (lk.owns_lock()) for (auto& [g, t] : g_threads) {
        if (!t->started || t->exited) continue;
        const Cpu& c = t->cpu;
        char buf[512];
        const int w = t->wst.load();
        int n = snprintf(buf, sizeof buf, "[watchdog]   \"%s\"%s core %u prio %d %s, %s", thread_name(t).c_str(),
                         t->is_main ? " (main)" : "", t->core, t->prio,
                         t->holds_core ? "holds its core" : "no core",
                         w == kParked ? (t->wait_kind < 12 ? kinds[t->wait_kind] : "parked") : w == kRunning ? "running" : "requesting");
        if (n >= (int)sizeof buf) n = (int)sizeof buf - 1;
        if (w == kParked && t->wait_obj) n += snprintf(buf + n, sizeof buf - n, " %08X", t->wait_obj);
        if (n >= (int)sizeof buf) n = (int)sizeof buf - 1;
        n += snprintf(buf + n, sizeof buf - n, "; lr %08X r1 %08X r3 %08X; stack", c.lr, c.r[1], c.r[3]);
        if (n >= (int)sizeof buf) n = (int)sizeof buf - 1;
        uint32_t sp = c.r[1];
        for (int f = 0; f < 10 && guest_ok(sp) && n < (int)sizeof buf - 12; f++) {
            uint32_t prev = ld32(sp);
            if (!guest_ok(prev) || prev <= sp) break;
            n += snprintf(buf + n, sizeof buf - n, " %08X", ld32(prev + 4));
            sp = prev;
        }
        LOG("%s", buf);
    }
    for (int core = 0; core < (extra_thread_enabled() ? (int)kMaxCores : 3); core++) {
        CoreSched& k = g_sched[core];
        std::unique_lock<std::mutex> kl(k.m, std::defer_lock);
        if (!kl.try_lock()) {
            LOG("[watchdog]   core %d: locked", core);
            continue;
        }
        std::string ready;
        for (HostThread* t : k.ready) ready += " \"" + thread_name(t) + "\"";
        LOG("[watchdog]   core %d: owner %s, waiting:%s", core, k.owner ? ("\"" + thread_name(k.owner) + "\"").c_str() : "none",
            ready.empty() ? " none" : ready.c_str());
    }
}
}  // namespace threads

namespace {
struct ThreadRec {
    uint32_t guest;
    uint8_t started, exited, wst, wait_kind, woken, stage, pending_exit, pad;
    int32_t suspend, prio, irq_off;
    uint32_t core, exit_value, entry, argc, argv, wait_obj;
    Cpu cpu;
};

thread_chain::Diff chain_diff(const Cpu& cur, const Cpu& saved) {
    return thread_chain::compare(cur.r[1], cur.lr, saved.r[1], saved.lr, [](uint32_t a) { return ld32(a); },
                                 [](uint32_t a) { return ss::snap_ld32(a); }, [](uint32_t, uint32_t) { return false; });
}
bool same_chain(const Cpu& cur, const Cpu& saved) { return chain_diff(cur, saved).same(); }

uint32_t owner_guest(const void* o, bool& ok) {
    if (!o) return 0;
    for (auto& [g, t] : g_threads)
        if (t == o) return g;
    ok = false;  // held by a host thread that is not a guest thread
    return 0;
}
HostThread* owner_host(uint32_t g) {
    if (!g) return nullptr;
    auto it = g_threads.find(g);
    return it == g_threads.end() ? nullptr : it->second;
}

template <class T>
std::vector<std::pair<uint32_t, T*>> sorted(ObjTable<T>& t) {
    std::vector<std::pair<uint32_t, T*>> v;
    t.for_each([&](uint32_t a, T* p) { v.push_back({a, p}); });
    std::sort(v.begin(), v.end(), [](auto& x, auto& y) { return x.first < y.first; });
    return v;
}
}  // namespace

// all threads are parked (or this is a check without side effects)
bool threads_ss_save(ss::Writer& w, std::string& why) {
    std::lock_guard<std::mutex> lk(g_threads_mutex);
    std::vector<ThreadRec> recs;
    for (auto& [g, t] : g_threads) {
        if (t->service) continue;
        ThreadRec r{};
        r.guest = g;
        r.started = t->started;
        r.exited = t->exited;
        r.wst = (uint8_t)t->wst.load();
        r.wait_kind = t->wait_kind;
        r.woken = t->woken;
        r.suspend = t->suspend;
        r.prio = t->prio;
        r.irq_off = t->irq_off;
        r.core = t->core;
        r.exit_value = t->exit_value;
        r.stage = t->stage;
        r.pending_exit = t->pending_exit;
        r.entry = t->entry;
        r.argc = t->argc;
        r.argv = t->argv;
        r.wait_obj = t->wait_obj;
        r.cpu = t->cpu;
        r.cpu.thread = nullptr;
        if (r.started && !r.exited && r.irq_off) {
            why = "thread " + threads::thread_name(t) + " has interrupts disabled";
            return false;
        }
        recs.push_back(r);
    }
    std::sort(recs.begin(), recs.end(), [](auto& a, auto& b) { return a.guest < b.guest; });
    w.u32((uint32_t)recs.size());
    for (auto& r : recs) w.pod(r);
    w.u32(g_next_id);

    bool ok = true;
    auto mx = sorted<HMutex>(g_mutexes);
    w.u32((uint32_t)mx.size());
    for (auto& [a, m] : mx) {
        std::lock_guard<std::mutex> l(m->m);
        w.u32(a);
        w.u32(owner_guest(m->owner_ptr(), ok));
        w.u32((uint32_t)m->count.load(std::memory_order_acquire));
        if (!ok) { why = "a guest mutex is held by a host thread"; return false; }
    }
    auto ev = sorted<HEvent>(g_events);
    w.u32((uint32_t)ev.size());
    for (auto& [a, e] : ev) {
        std::lock_guard<std::mutex> l(e->m);
        w.u32(a);
        w.u8(e->signaled);
        w.u8(e->auto_reset);
        w.u32((uint32_t)e->waiters.size());
        for (HostThread* t : e->waiters) w.u32(owner_guest(t, ok));
    }
    auto qs = sorted<HQueue>(g_queues);
    w.u32((uint32_t)qs.size());
    for (auto& [a, q] : qs) {
        std::lock_guard<std::mutex> l(q->m);
        w.u32(a);
        w.u32(q->capacity);
        w.u32((uint32_t)q->msgs.size());
        for (auto& m : q->msgs) w.pod(m);
    }
    auto sq = sorted<HSleep>(g_sleepq);
    w.u32((uint32_t)sq.size());
    for (auto& [a, q] : sq) {
        std::lock_guard<std::mutex> l(q->m);
        w.u32(a);
        w.u32((uint32_t)q->waiters.size());
        for (HostThread* t : q->waiters) w.u32(owner_guest(t, ok));
    }
    auto rv = sorted<HRendezvous>(g_rdv);
    w.u32((uint32_t)rv.size());
    for (auto& [a, r] : rv) {
        std::lock_guard<std::mutex> l(r->m);
        w.u32(a);
        w.u32(r->cores.arrived);  // core mask (bit n: core n arrived)
    }
    {
        std::lock_guard<std::mutex> l(g_alarm_mutex);
        w.u32((uint32_t)g_alarm_queue.size());
        for (auto& [when, a] : g_alarm_queue) {
            w.u32(a.core);
            w.u32(a.guest);
            w.u64(timebase::to_guest(a.when));
            w.u64(a.period);
            w.u32(a.callback);
            w.u64(a.serial);
        }
        w.u32((uint32_t)g_alarm_serial.size());
        for (auto& [g, s] : g_alarm_serial) {
            w.u32(g);
            w.u64(s);
        }
        w.u64(g_next_serial);
    }
    w.u64(timebase::guest_now());
    auto sms = sorted<HSemaphore>(g_semaphores);
    w.u32((uint32_t)sms.size());
    for (auto& [a, s] : sms) {
        std::lock_guard<std::mutex> l(s->m);
        w.u32(a);
        w.u32((uint32_t)s->count);
    }
    auto fm = sorted<HMutex>(g_fastmutexes);
    w.u32((uint32_t)fm.size());
    for (auto& [a, m] : fm) {
        std::lock_guard<std::mutex> l(m->m);
        w.u32(a);
        w.u32(owner_guest(m->owner_ptr(), ok));
        w.u32((uint32_t)m->count.load(std::memory_order_acquire));
        if (!ok) { why = "a guest fast mutex is held by a host thread"; return false; }
    }
    uint8_t flocks[100];
    ghs_ss_save(flocks);
    w.bytes(flocks, sizeof flocks);
    return true;
}

// ---- loading a save state: what happens to each thread. The fast way: every thread is parked where
// it was saved (same host call stack), nothing but the state changes. Otherwise (device-recompiled
// code only) a thread parked elsewhere leaves its host stack and enters its saved call chain again
// (rebuild), threads that run in the save but not now start into theirs, and threads that run now
// but not in the save end. threads_ss_check makes the plan; threads_ss_retire, threads_ss_load and
// threads_ss_rebuild carry it out.
enum Action { AKeep, ARebuild, AStart, ADrop, ARemove };
struct PlanItem {
    uint32_t guest = 0;
    Action act = AKeep;
    std::vector<uint32_t> chain;  // outermost first
    uint32_t root = 0, final = 0, forward = 0;
    bool rejoin = false;
};
static std::vector<PlanItem> g_plan;

static bool rebuild_allowed() {
    static const bool on = !getenv("PAINTSPLASH_STATE_REBUILD") || atoi(getenv("PAINTSPLASH_STATE_REBUILD")) != 0;
    return on;
}

static int32_t sext_bits(uint32_t v, int bits) { return (int32_t)(v << (32 - bits)) >> (32 - bits); }

static bool in_cave(uint32_t a) { return a >= packs::kCodeCave && a < packs::cave_end(); }

static uint32_t direct_target(uint32_t site) {
    if (!dispatch::containing(site)) return 0;
    const uint32_t w = ld32(site), op = w >> 26, base = w & 2 ? 0 : site;
    if (op == 18) return base + sext_bits(w & 0x03FFFFFC, 26);
    if (op == 16) return base + sext_bits(w & 0xFFFC, 16);
    return 0;
}

struct ReturnSlot {
    uint32_t link = 32;
    bool standard = false, elsewhere = false;
};
static ReturnSlot return_slot(uint32_t ra) {
    ReturnSlot s;
    uint32_t fn = dispatch::containing(ra - 4), frame = 0;
    if (!fn) return s;
    while (dispatch::containing(fn - 4) && ld32(fn - 4) == 0x48000005) fn = dispatch::containing(fn - 4);
    bool called = false;
    for (uint32_t a = fn; a < ra - 4; a += 4) {
        const uint32_t w = ld32(a), op = w >> 26, reg = (w >> 21) & 31, base = (w >> 16) & 31, d = w & 0xFFFF;
        if ((w & 0xFC1FFFFF) == 0x7C0802A6) {
            s.link = reg;
            called = false;
        } else if (w >> 16 == 0x9421 && d >= 0x8000) {
            frame = 0x10000 - d;
        } else if (op == 36 && reg == s.link && (base == 1 || base == 11)) {
            if (d == (base == 1 ? frame + 4 : 4)) return {32, true, false};
            if (!called) s.elsewhere = true;
        } else if ((op == 18 || op == 16) && (w & 1)) {
            called = true;
        }
    }
    return s;
}

// the saved call chain of a thread parked in the save, from the snapshot's memory
static bool saved_chain(const ThreadRec& s, PlanItem& p, std::string& why) {
    char buf[160];
    if (s.wst != kParked || s.wait_kind == W_NONE || s.wait_kind == W_SERVICE) { why = "not at a wait in the save"; return false; }
    std::vector<uint32_t> ras{s.cpu.lr};
    uint32_t callerLink = 32;
    bool frameless = false;
    if (in_cave(s.cpu.lr)) {
        if (const uint32_t link = return_slot(s.cpu.lr).link; link < 32) {
            frameless = true;
            ras.push_back(s.cpu.r[link]);
            callerLink = return_slot(ras[1]).link;
        }
    }
    uint32_t a = s.cpu.r[1];
    for (int i = 0;; i++) {
        uint32_t prev = ss::snap_ld32(a);
        if (i > 4096 || !prev || prev <= a || prev - a > 0x100000) { why = "its stack can't be followed"; return false; }
        uint32_t ra = i == 0 && callerLink < 32 ? s.cpu.r[callerLink] : ss::snap_ld32(prev + 4);
        if (!ra) {  // guest_call's frame: the thread's start, or a call from host code (a callback)
            uint32_t top = ss::snap_ld32(s.guest + osthread::kStackBase), up = ss::snap_ld32(prev);
            if (up > top || top - up > 0x100) { why = "it runs in a callback from host code"; return false; }
            break;
        }
        ras.push_back(ra);
        a = prev;
    }
    for (size_t i = 0; i < ras.size(); i++) {
        uint32_t ra = ras[i];
        const bool code = dispatch::containing(ra) && dispatch::containing(ra - 4) == dispatch::containing(ra);
        uint32_t w = code ? ld32(ra - 4) : 0, op = w >> 26, xo = (w >> 1) & 0x3FF;
        bool call = (w & 1) && (op == 18 || op == 16 || (op == 19 && (xo == 16 || xo == 528)));
        if (!call) {
            snprintf(buf, sizeof buf, "return address %08X is not after a call", ra);
            why = buf;
            return false;
        }
        if (return_slot(ra).elsewhere) {
            snprintf(buf, sizeof buf, "the function at %08X keeps its return address elsewhere", dispatch::containing(ra));
            why = buf;
            return false;
        }
        if (!in_cave(ra)) continue;
        const bool inner = i == 0 && frameless;
        bool known = i + 1 < ras.size() && direct_target(ras[i + 1] - 4) == dispatch::containing(ra) &&
                     (inner || (return_slot(ra).standard && return_slot(ras[i + 1]).standard));
        if (inner && callerLink < 32 && ras.size() > 2) known = known && direct_target(ras[2] - 4) == dispatch::containing(ras[1]);
        if (!known) {
            snprintf(buf, sizeof buf, "the caller of the mod pack code at %08X is not known", ra);
            why = buf;
            return false;
        }
    }
    p.chain.assign(ras.rbegin(), ras.rend());
    p.root = dispatch::containing(p.chain[0]);
    if (!p.root) { why = "its outermost return address is not in the game code"; return false; }
    p.final = s.wait_kind == W_ENTRY ? s.wait_obj : s.cpu.ctr;
    p.rejoin = s.wait_kind == W_EVENT || s.wait_kind == W_SLEEPQ || s.wait_kind == W_RDV;
    // the innermost call: a direct one must reach the place it was parked at without running other
    // game code again
    uint32_t site = s.cpu.lr - 4, w = ld32(site), op = w >> 26;
    if (op == 18 || op == 16) {
        uint32_t t = direct_target(site);
        bool game_fn = t != site && dispatch::containing(t) == t;
        if (s.wait_kind == W_ENTRY) {
            if (t != p.final) p.forward = p.final;  // reached through a branch of the function at t
        } else if (game_fn) {
            snprintf(buf, sizeof buf, "it waits in a call reached through game code at %08X", t);
            why = buf;
            return false;
        }
    }
    return true;
}

static bool entry_can_resume(HostThread* t, const Cpu& c, uint32_t fn) {
    if (!dispatch::containing(c.lr) || dispatch::containing(fn) != fn) return false;
    ThreadRec s{};
    s.guest = t->guest;
    s.wst = kParked;
    s.wait_kind = W_ENTRY;
    s.wait_obj = fn;
    s.cpu = c;
    PlanItem p;
    std::string why;
    const bool indirect = ld32(c.lr - 4) >> 26 == 19;
    if (!saved_chain(s, p, why) || p.root != t->entry || p.forward || (indirect && c.ctr != fn)) return false;
    return std::all_of(p.chain.begin(), p.chain.end(), [](uint32_t ra) { return return_slot(ra).standard; });
}

// can the threads of this snapshot be put back into the current process? (all threads parked)
bool threads_ss_validate(ss::Reader r, std::string& why) {
    if (!ss::metadata::threads<ThreadRec>(r)) { why = "corrupt threads section"; return false; }
    return true;
}

bool threads_ss_check(ss::Reader r, std::string& why) {
    if (!threads_ss_validate(r, why)) return false;
    uint32_t n = r.u32();
    std::vector<ThreadRec> recs(n);
    for (auto& t : recs) r.bytes(&t, sizeof t);
    if (!r.ok) { why = "corrupt thread section"; return false; }
    g_plan.clear();
    std::lock_guard<std::mutex> lk(g_threads_mutex);
    std::unordered_map<uint32_t, const ThreadRec*> by;
    for (auto& t : recs) by[t.guest] = &t;
    const bool rebuild = rebuild_allowed();
    char buf[240];
    std::string slow;  // why the fast way doesn't work (for the log)
    auto plan = [&](const ThreadRec& s, Action act, const char* reason, HostThread* t) {
        PlanItem p;
        p.guest = s.guest;
        p.act = act;
        std::string w;
        if ((act == ARebuild || act == AStart) && !saved_chain(s, p, w)) {
            snprintf(buf, sizeof buf, "thread %08X %s: %s", s.guest, reason, w.c_str());
            why = buf;
            return false;
        }
        if (slow.empty()) {
            snprintf(buf, sizeof buf, "thread %s %s", t ? threads::thread_name(t).c_str() : "(new)", reason);
            slow = buf;
        }
        g_plan.push_back(std::move(p));
        return true;
    };
    for (auto& s : recs) {
        auto it = g_threads.find(s.guest);
        HostThread* t = it == g_threads.end() ? nullptr : it->second;
        if (t && t->service) { snprintf(buf, sizeof buf, "thread %08X is a service thread here", s.guest); why = buf; return false; }
        bool live_s = s.started && !s.exited;
        bool live_t = t && t->started && !t->exited;
        if (!live_s) {
            if (!live_t) continue;  // (created but not started, or exited: set by threads_ss_load)
            if (!rebuild) {
                snprintf(buf, sizeof buf, "thread %s: %s in the save, running now", threads::thread_name(t).c_str(),
                         !s.started ? "not started" : "exited");
                why = buf;
                return false;
            }
            if (t->wst.load() != kParked) { why = "thread " + threads::thread_name(t) + " is not parked"; return false; }
            if (!plan(s, ADrop, "is not running in the save", t)) return false;
            continue;
        }
        if (!live_t) {
            if (!rebuild) {
                snprintf(buf, sizeof buf, "thread %08X (running in the save) is not running yet", s.guest);
                why = buf;
                return false;
            }
            if (!plan(s, AStart, "is not running yet", t)) return false;
            continue;
        }
        int wst = t->wst.load();
        if (s.wst == kRequester || wst == kRequester) {  // the main thread: always the fast way
            if (s.wst != wst || !same_chain(t->cpu, s.cpu)) {
                snprintf(buf, sizeof buf, "the main thread is at a different place (lr %08X, saved lr %08X)", t->cpu.lr, s.cpu.lr);
                why = buf;
                return false;
            }
            continue;
        }
        const bool same_wait = s.wst == wst && (s.wst != kParked || (s.wait_kind == t->wait_kind && s.wait_obj == t->wait_obj));
        const thread_chain::Diff d = chain_diff(t->cpu, s.cpu);
        if (same_wait && d.same()) continue;
        std::string reason;
        if (!same_wait) {
            snprintf(buf, sizeof buf, "is at a different place (lr %08X sp %08X, saved lr %08X sp %08X)", t->cpu.lr, t->cpu.r[1],
                     s.cpu.lr, s.cpu.r[1]);
            reason = buf;
        } else {
            // "thread NAME is at a different place (...)" naming the differing field; plan() adds the name itself
            const std::string name = threads::thread_name(t), full = thread_chain::describe(name, d);
            reason = full.substr(std::string("thread " + name + " ").size());
        }
        if (!rebuild) {
            why = "thread " + threads::thread_name(t) + " " + reason;
            return false;
        }
        if (!plan(s, ARebuild, reason.c_str(), t)) return false;
    }
    for (auto& [g, t] : g_threads) {
        if (t->service || !t->started || t->exited || by.count(g)) continue;
        if (!rebuild) {
            why = "thread " + threads::thread_name(t) + " was created after the save and is running";
            return false;
        }
        if (t->wst.load() != kParked) { why = "thread " + threads::thread_name(t) + " is not parked"; return false; }
        PlanItem p;
        p.guest = g;
        p.act = ARemove;
        if (slow.empty()) slow = "thread " + threads::thread_name(t) + " was created after the save";
        g_plan.push_back(p);
    }
    if (!g_plan.empty()) why = slow;  // (ok: the slow way)
    return true;
}

bool threads_ss_rebuild_needed() { return !g_plan.empty(); }

// the threads that leave their host stacks do so (before anything is restored)
void threads_ss_retire() {
    std::vector<HostThread*> ts;
    {
        std::lock_guard<std::mutex> lk(g_threads_mutex);
        for (auto& p : g_plan) {
            if (p.act != ARebuild && p.act != ADrop && p.act != ARemove) continue;
            auto it = g_threads.find(p.guest);
            if (it != g_threads.end()) ts.push_back(it->second);
        }
    }
    for (HostThread* t : ts) {
        t->retire = true;
        if (t->park_m) {  // (under the wait's mutex: it checks retire under it)
            std::lock_guard<std::mutex> l(*t->park_m);
        }
        if (t->park_cv) t->park_cv->notify_all();
        { std::lock_guard<std::mutex> l(t->m); }
        t->cv.notify_all();
    }
    { std::lock_guard<std::mutex> l(g_frz_m); }
    g_frz_cv.notify_all();
    for (HostThread* t : ts) {
        std::unique_lock<std::mutex> l(t->m);
        if (!t->cv.wait_for(l, std::chrono::seconds(3), [&] { return t->unwound; }))
            fatal("save state: thread %s did not leave its wait (lr %08X)", threads::thread_name(t).c_str(), t->cpu.lr);
    }
    LOG("[savestate] %zu threads left their stacks", ts.size());
}

// put the threads and HLE objects back (all threads parked, guest memory already restored)
void threads_ss_load(ss::Reader& r) {
    uint32_t n = r.u32();
    std::vector<ThreadRec> recs(n);
    for (auto& t : recs) r.bytes(&t, sizeof t);
    uint16_t next_id = (uint16_t)r.u32();
    {
        std::lock_guard<std::mutex> lk(g_threads_mutex);
        g_next_id = std::max(g_next_id, next_id);
        // threads that run now but don't exist in the save: gone (their host threads end)
        std::unordered_map<uint32_t, Action> act;
        for (auto& p : g_plan) {
            act[p.guest] = p.act;
            if (p.act != ARemove) continue;
            auto it = g_threads.find(p.guest);
            if (it == g_threads.end()) continue;
            HostThread* t = it->second;
            g_threads.erase(it);
            std::lock_guard<std::mutex> l(t->m);
            t->fate = FateDrop;
            t->cv.notify_all();
        }
        for (auto& s : recs) {
            auto it = g_threads.find(s.guest);
            HostThread* t;
            if (it == g_threads.end()) {  // created but not started in the save
                t = new HostThread();
                t->guest = s.guest;
                g_threads[s.guest] = t;
            } else {
                t = it->second;
            }
            std::lock_guard<std::mutex> l(t->m);
            const bool idle = !t->started || t->exited;
            t->entry = s.entry;
            t->argc = s.argc;
            t->argv = s.argv;
            t->irq_off = s.irq_off;
            void* self = t->cpu.thread;
            t->cpu = s.cpu;
            t->cpu.thread = t;
            t->cpu.preempt = 1;  // (saved by another build, or stale): the first entry check sets it right
            const uint32_t nm = ld32(s.guest + osthread::kName);
            const std::string nm_str = (nm >= mem::kMem2Start && nm < mem::kMem2End) ? mem::read_cstr(nm) : std::string{};
            const bool is_extra = nm_str == kExtraWorkerName;
            const bool extra_on = extra_thread_enabled();
            t->extra_core = is_extra;
            const uint32_t restored_core = is_extra ? (extra_on ? 3u : 2u) : (s.core < (extra_on ? kMaxCores : 3u) ? s.core : 2u);
            t->cpu.core = t->holds_core ? t->held_core : restored_core;
            t->suspend = s.suspend;
            t->prio = s.prio;
            t->core = restored_core;
            t->exit_value = s.exit_value;
            t->stage = s.stage;
            t->pending_exit = s.pending_exit;
            t->woken = s.woken;
            if (is_extra) sync_extra_worker_guest(t);
            t->initialized.store(true, std::memory_order_release);
            (void)self;
            auto a = act.find(s.guest);
            if (idle || (a != act.end() && (a->second == ADrop || a->second == AStart))) {
                if (!s.started && t->exited && t->pt_joinable) {
                    pthread_detach(t->pt);
                    t->pt_joinable = false;
                }
                t->started = s.started;  // AStart: set again when its host thread starts
                t->exited = s.exited;
            }
        }
    }
    uint32_t cnt = r.u32();
    std::unordered_map<uint32_t, std::pair<uint32_t, int>> mxs;
    for (uint32_t i = 0; i < cnt; i++) {
        uint32_t a = r.u32(), o = r.u32(), c = r.u32();
        mxs[a] = {o, (int)c};
    }
    for (auto& [a, m] : sorted<HMutex>(g_mutexes)) {
        std::lock_guard<std::mutex> l(m->m);
        m->state.store(0, std::memory_order_release);
        m->count = 0;
    }
    for (auto& [a, v] : mxs) {
        HMutex* m = g_mutexes.get(a);
        const void* o = nullptr;
        {
            std::lock_guard<std::mutex> lk(g_threads_mutex);
            o = owner_host(v.first);
        }
        std::lock_guard<std::mutex> l(m->m);
        m->state.store((uintptr_t)o, std::memory_order_release);
        m->count = o ? v.second : 0;
    }
    cnt = r.u32();
    for (auto& [a, e] : sorted<HEvent>(g_events)) {
        std::lock_guard<std::mutex> l(e->m);
        e->signaled = false;
        e->waiters.clear();
    }
    for (uint32_t i = 0; i < cnt; i++) {
        uint32_t a = r.u32();
        uint8_t sig = r.u8(), ar = r.u8();
        uint32_t nw = r.u32();
        std::deque<HostThread*> ws;
        {
            std::lock_guard<std::mutex> lk(g_threads_mutex);
            for (uint32_t k = 0; k < nw && r.ok; k++) {
                uint32_t g = r.u32();
                if (HostThread* t = owner_host(g)) ws.push_back(t);
            }
        }
        HEvent* e = g_events.get(a);
        std::lock_guard<std::mutex> l(e->m);
        e->signaled = sig;
        e->auto_reset = ar;
        e->waiters = std::move(ws);
    }
    cnt = r.u32();
    for (auto& [a, q] : sorted<HQueue>(g_queues)) {
        std::lock_guard<std::mutex> l(q->m);
        q->msgs.clear();
    }
    for (uint32_t i = 0; i < cnt; i++) {
        uint32_t a = r.u32(), cap = r.u32(), nm = r.u32();
        HQueue* q = g_queues.get(a);
        std::lock_guard<std::mutex> l(q->m);
        q->capacity = cap;
        for (uint32_t k = 0; k < nm && r.ok; k++) q->msgs.push_back(r.pod<std::array<uint32_t, 4>>());
    }
    cnt = r.u32();
    for (auto& [a, q] : sorted<HSleep>(g_sleepq)) {
        std::lock_guard<std::mutex> l(q->m);
        q->waiters.clear();
    }
    for (uint32_t i = 0; i < cnt; i++) {
        uint32_t a = r.u32(), nw = r.u32();
        std::vector<HostThread*> ws;
        {
            std::lock_guard<std::mutex> lk(g_threads_mutex);
            for (uint32_t k = 0; k < nw && r.ok; k++) {
                uint32_t g = r.u32();
                if (HostThread* t = owner_host(g)) ws.push_back(t);
            }
        }
        HSleep* q = g_sleepq.get(a);
        std::lock_guard<std::mutex> l(q->m);
        q->waiters = std::move(ws);
    }
    cnt = r.u32();
    for (auto& [a, x] : sorted<HRendezvous>(g_rdv)) {
        std::lock_guard<std::mutex> l(x->m);
        x->cores.reset();
    }
    for (uint32_t i = 0; i < cnt; i++) {
        uint32_t a = r.u32(), arrived = r.u32();
        HRendezvous* x = g_rdv.get(a);
        std::lock_guard<std::mutex> l(x->m);
        x->cores.arrived = arrived;
    }
    // alarms; the guest clock continues from the saved time
    uint64_t saved_now;
    {
        std::lock_guard<std::mutex> l(g_alarm_mutex);
        std::vector<Alarm> alarms(r.u32());
        const uint32_t max_alarm_cores = extra_thread_enabled() ? kMaxCores : 3u;
        for (auto& a : alarms) {
            const uint32_t ac = r.u32();
            a.core = ac < max_alarm_cores ? ac : 2u;
            a.guest = r.u32();
            a.when = r.u64();  // guest time (converted below)
            a.period = r.u64();
            a.callback = r.u32();
            a.serial = r.u64();
        }
        g_alarm_serial.clear();
        uint32_t ns = r.u32();
        for (uint32_t i = 0; i < ns && r.ok; i++) {
            uint32_t g = r.u32();
            g_alarm_serial[g] = r.u64();
        }
        g_next_serial = std::max(g_next_serial, r.u64());
        saved_now = r.u64();
        timebase::set_guest_now(saved_now);
        g_alarm_queue.clear();
        for (auto& a : alarms) {
            a.when = timebase::to_host(a.when);
            g_alarm_queue.emplace(a.when, a);
        }
        if (!g_alarm_queue.empty() && !g_alarm_thread_started) {
            g_alarm_thread_started = true;
            std::thread(alarm_thread).detach();
        }
    }
    g_alarm_cv.notify_all();
    if (!r.at_end()) {
        cnt = r.u32();
        for (auto& [a, s] : sorted<HSemaphore>(g_semaphores)) {
            std::lock_guard<std::mutex> l(s->m);
            s->count = 0;
        }
        for (uint32_t i = 0; i < cnt && r.ok; i++) {
            uint32_t a = r.u32();
            int32_t v = (int32_t)r.u32();
            HSemaphore* s = g_semaphores.get(a);
            std::lock_guard<std::mutex> l(s->m);
            s->count = v;
            st32(a + 0xC, (uint32_t)v);
        }
    }
    if (!r.at_end()) {
        cnt = r.u32();
        std::unordered_map<uint32_t, std::pair<uint32_t, int>> fxs;
        for (uint32_t i = 0; i < cnt; i++) {
            uint32_t a = r.u32(), o = r.u32(), n = r.u32();
            fxs[a] = {o, (int)n};
        }
        for (auto& [a, m] : sorted<HMutex>(g_fastmutexes)) {
            std::lock_guard<std::mutex> l(m->m);
            m->state.store(0, std::memory_order_release);
            m->count = 0;
        }
        for (auto& [a, v] : fxs) {
            HMutex* m = g_fastmutexes.get(a);
            const void* o = nullptr;
            {
                std::lock_guard<std::mutex> lk(g_threads_mutex);
                o = owner_host(v.first);
            }
            std::lock_guard<std::mutex> l(m->m);
            m->state.store((uintptr_t)o, std::memory_order_release);
            m->count = o ? v.second : 0;
        }
    }
    uint8_t flocks[100];
    if (r.at_end()) ghs_ss_load(nullptr);
    else { r.bytes(flocks, sizeof flocks); ghs_ss_load(flocks); }
    default_threads_ss_load();
    // parked threads re-check their conditions against the restored objects
    auto wake = [](auto& table) {
        table.for_each([](uint32_t, auto* o) {
            { std::lock_guard<std::mutex> l(o->m); }
            o->cv.notify_all();
        });
    };
    wake(g_mutexes);
    wake(g_fastmutexes);
    wake(g_events);
    wake(g_queues);
    wake(g_sleepq);
    wake(g_rdv);
    wake(g_semaphores);
    std::lock_guard<std::mutex> lk(g_threads_mutex);
    for (auto& [g, t] : g_threads) {
        if (t->park_m && t->park_cv && t->park_m != &t->m) {
            { std::lock_guard<std::mutex> l(*t->park_m); }
            t->park_cv->notify_all();
        }
        { std::lock_guard<std::mutex> l(t->m); }
        t->cv.notify_all();
    }
}

// the retired threads end or enter their saved call chains, and threads that run in the save but not
// now start into theirs; returns once each has parked again (just before its innermost call)
void threads_ss_rebuild() {
    if (g_plan.empty()) return;
    auto t0 = std::chrono::steady_clock::now();
    std::vector<HostThread*> wait;
    for (auto& p : g_plan) {
        if (p.act == ARemove) continue;  // (ended in threads_ss_load)
        HostThread* t = host_thread(p.guest);
        if (!t) continue;
        if (p.act == ADrop) {
            bool join;
            {
                std::lock_guard<std::mutex> l(t->m);
                join = t->pt_joinable;
                t->pt_joinable = false;
                t->fate = FateDrop;
            }
            t->cv.notify_all();
            if (join) pthread_join(t->pt, nullptr);
            continue;
        }
        t->chain = p.chain;
        t->chain_root = p.root;
        t->chain_final = p.final;
        t->forward_to = p.forward;
        t->rejoin = p.rejoin;
        t->has_target = false;
        t->wst.store(kRunning);
        std::string chain;
        for (uint32_t a : p.chain) {
            char b[12];
            snprintf(b, sizeof b, " %08X", a);
            chain += b;
        }
        LOG("[savestate] thread %s: %s into%s%s", threads::thread_name(t).c_str(), p.act == AStart ? "started" : "rebuilt", chain.c_str(),
            p.forward ? " (then its entry)" : "");
        if (p.act == ARebuild) {
            std::lock_guard<std::mutex> l(t->m);
            t->fate = FateRebuild;
            t->cv.notify_all();
        } else {
            pthread_t join_pt{};
            bool join = false;
            {
                std::lock_guard<std::mutex> l(t->m);
                join = t->pt_joinable;
                join_pt = t->pt;
                t->pt_joinable = false;
            }
            if (join) pthread_join(join_pt, nullptr);
            t->started = true;
            t->exited = false;
            t->fate = FateRebuild;
            start_host_thread(t);
        }
        wait.push_back(t);
    }
    for (HostThread* t : wait)
        while (t->wst.load() != kParked) {
            if (std::chrono::steady_clock::now() - t0 > std::chrono::seconds(3))
                fatal("save state: thread %s did not get back to its wait (step %zu of %zu)", threads::thread_name(t).c_str(), t->chain_pos,
                      t->chain.size());
            std::this_thread::sleep_for(std::chrono::microseconds(200));
        }
    LOG("[savestate] %zu threads entered their saved call chains in %.1f ms", wait.size(),
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
    g_plan.clear();
}

static void thread_dump_loop(int secs) {
    platform::set_thread_name("thread dump");
    static const char* kinds[] = {"-", "mutex", "event", "msg-send", "msg-recv", "sleepq", "join", "rdv", "sleep", "service", "entry", "semaphore"};
    for (;;) {
        std::this_thread::sleep_for(std::chrono::seconds(secs));
        std::lock_guard<std::mutex> lk(g_threads_mutex);
        std::string out;
        for (auto& [g, t] : g_threads) {
            if (!t->started || t->exited) continue;
            char buf[200];
            int w = t->wst.load();
            snprintf(buf, sizeof buf, "\n   %-32s %s %s %08X lr %08X sp %08X core %u%s", threads::thread_name(t).c_str(),
                     w == kRunning ? "RUN " : w == kParked ? "park" : "REQ ", t->wait_kind < 12 ? kinds[t->wait_kind] : "?", t->wait_obj,
                     t->cpu.lr, t->cpu.r[1], t->core, t->holds_core ? " (holds core)" : "");
            out += buf;
        }
        LOG("[threads]%s", out.c_str());
    }
}

// loading: threads saved at a function entry park when they get there again
void threads_ss_targets(ss::Reader r) {
    uint32_t n = r.u32();
    std::lock_guard<std::mutex> lk(g_threads_mutex);
    for (auto& [g, t] : g_threads) t->has_target = false;
    for (uint32_t i = 0; i < n && r.ok; i++) {
        ThreadRec s = r.pod<ThreadRec>();
        if (s.wst != kParked || s.wait_kind != W_ENTRY) continue;
        auto it = g_threads.find(s.guest);
        if (it == g_threads.end()) continue;
        HostThread* t = it->second;
        t->tgt_fn = s.wait_obj;
        t->tgt_r1 = s.cpu.r[1];
        t->tgt_lr = s.cpu.lr;
        t->has_target = true;
    }
}
