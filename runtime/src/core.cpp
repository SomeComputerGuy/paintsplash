// Guest memory, RPX loading, function dispatch, logging and HLE registry.
#ifdef __APPLE__
#include <mach-o/ldsyms.h>  // _mh_execute_header
#endif
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <mutex>
#include <shared_mutex>
#include <thread>
#include <unordered_map>
#include <vector>

#include "platform.h"
#include "recomp_table.h"
#include "runtime.h"
#include "log_queue.h"
#include "packs.h"
#ifdef __ANDROID__
#include <android/log.h>
#include <android/set_abort_message.h>
#endif

bool g_trace_hle = getenv("PAINTSPLASH_TRACE_HLE") != nullptr;
namespace config {
std::string game_dir = "game";
std::string save_dir = "save";
std::string cache_dir;
std::string code_dir;
std::string packs_dir;
}  // namespace config

static std::mutex g_log_mutex;
static constexpr int kLogRing = 200, kLogLine = 240;
static char g_log_ring[kLogRing][kLogLine];
static std::atomic<uint32_t> g_log_next{0};
static void ring_put(const char* s, size_t n) {
    char* line = g_log_ring[g_log_next.load() % kLogRing];
    const size_t k = std::min(n, (size_t)kLogLine - 1);
    memcpy(line, s, k);
    line[k] = 0;
    g_log_next++;
}
static void log_write_records(const std::string& rec) {
    platform::LowPriority low;
    logq::Queue::each(rec, [](const char* s, size_t n) {
        if (n == strlen(s)) platform::log_line(s);
        else platform::log_line(std::string(s, n).c_str());
    });
}
static bool log_sync() {
    static const bool on = [] {
        const char* e = getenv("PAINTSPLASH_LOG_SYNC");
        return e && *e && strcmp(e, "0") != 0;
    }();
    return on;
}
static logq::Queue& log_queue() {
    static auto* q = [] {
        auto* made = new logq::Queue(log_write_records);
        atexit([] { log_flush(); });
        return made;
    }();
    return *q;
}
void log_msg(const char* fmt, ...) {
    char buf[4096];
    va_list ap, ap2;
    va_start(ap, fmt);
    va_copy(ap2, ap);
    const int n = vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    const char* full = buf;
    std::string big;
    if (n >= (int)sizeof buf) {
        big.resize((size_t)n);
        vsnprintf(big.data(), (size_t)n + 1, fmt, ap2);
        full = big.data();
    }
    va_end(ap2);
    const size_t len = n > 0 ? (size_t)n : 0;
    if (log_sync()) {
        std::lock_guard<std::mutex> lk(g_log_mutex);
        ring_put(full, len);
        std::string rec;
        logq::Queue::append(rec, full, len);
        log_write_records(rec);
        return;
    }
    log_queue().push(full, len, [&] { ring_put(full, len); });
}
bool log_flush() {
    if (log_sync()) return true;
    return log_queue().flush();
}

void (*g_before_end)() = nullptr;

void end_process(int status) {
    static std::atomic<bool> ending{false};
    if (ending.exchange(true))
        for (;;) std::this_thread::sleep_for(std::chrono::hours(1));
    if (g_before_end) g_before_end();
    log_flush();
    _exit(status);
}
void log_crash_flush() {
    if (log_sync()) return;
    std::string rec;
    if (!log_queue().try_take(rec) || rec.empty()) return;
    logq::Queue::each(rec, [&](const char* s, size_t n) {
#ifdef __ANDROID__
        __android_log_write(ANDROID_LOG_INFO, "paintsplash", s);
#else
        if (write(2, s, n) < 0 || write(2, "\n", 1) < 0) {}
#endif
    });
}
void log_ring_write(int fd, void (*out)(int, const char*, size_t)) {
    uint32_t n = g_log_next.load();
    uint32_t first = n > (uint32_t)kLogRing ? n - kLogRing : 0;
    for (uint32_t i = first; i < n; i++) {
        const char* l = g_log_ring[i % kLogRing];
        out(fd, l, strnlen(l, kLogLine));
        out(fd, "\n", 1);
    }
}
[[noreturn]] void fatal(const char* fmt, ...) {
    char buf[4096];
    va_list ap, ap2;
    va_start(ap, fmt);
    va_copy(ap2, ap);
    const int n = vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    std::string big;
    const char* message = buf;
    if (n >= (int)sizeof buf) {
        big.resize((size_t)n);
        vsnprintf(big.data(), (size_t)n + 1, fmt, ap2);
        message = big.data();
    }
    va_end(ap2);
    exception_report::record(message);
    LOG("FATAL: %s", message);
    log_flush();
#ifdef __ANDROID__
    android_set_abort_message(message);
#endif
    abort();
}

// ---------------------------------------------------------------- memory
namespace mem {
static std::atomic<uint32_t> g_runtime_top{kRuntimeStart};

void init() {
    if (!platform::map_fixed(PPC_MEM_BASE, 0x100000000ull)) fatal("cannot reserve guest address space at %p", PPC_MEM_BASE);
    // null page guard: catches guest null-pointer accesses
    platform::no_access(PPC_MEM_BASE, 0x10000);
    // guard ranges around the window: an access that runs past either end faults
    for (uint8_t* g : {PPC_MEM_BASE - 0x10000, PPC_MEM_BASE + 0x100000000ull}) {
        if (!platform::guard(g, 0x10000))
            fatal("cannot reserve guest guard range at %p", g);
    }
}

// start of the loaded executable (macOS) or shared library (Android)
#ifdef __APPLE__
static const void* image_base() { return &_mh_execute_header; }
#elif defined(_WIN32)
extern "C" char __ImageBase;
static const void* image_base() { return &__ImageBase; }
#else
extern "C" char __ehdr_start;  // ELF header of this image, provided by the linker
static const void* image_base() { return &__ehdr_start; }
#endif

static std::mutex g_alloc_log_m;
static std::vector<AllocRec> g_alloc_log;

static uint32_t bump(std::atomic<uint32_t>& top, uint32_t size, uint32_t align, uint32_t end) {
    uint32_t cur = top.load();
    uint32_t start;
    do {
        start = (cur + align - 1) & ~(align - 1);
        if (start + size > end) fatal("runtime guest region exhausted");
    } while (!top.compare_exchange_weak(cur, start + size));
    memset(ptr(start), 0, size);
    return start;
}

__attribute__((noinline)) uint32_t runtime_alloc(uint32_t size, uint32_t align) {
    uint32_t a = bump(g_runtime_top, size, align, kHostStart);
    // who allocated (relative to the executable, stable across runs of one build): a loaded save
    // state requires the same guest-visible allocations at the same addresses
    uint64_t tag = (uint64_t)((uintptr_t)__builtin_return_address(0) - (uintptr_t)image_base());
    std::lock_guard<std::mutex> lk(g_alloc_log_m);
    g_alloc_log.push_back({a, size, tag});
    return a;
}

static std::atomic<uint32_t> g_host_top{kHostStart};
uint32_t host_alloc(uint32_t size, uint32_t align) { return bump(g_host_top, size, align, kFixedStart); }

uint32_t runtime_top() { return g_runtime_top.load(); }
void adopt_runtime_objects(uint32_t top, const std::vector<AllocRec>& recs) {
    uint32_t cur = g_runtime_top.load();
    while (cur < top && !g_runtime_top.compare_exchange_weak(cur, top)) {}
    std::lock_guard<std::mutex> lk(g_alloc_log_m);
    for (const AllocRec& r : recs)
        if (std::none_of(g_alloc_log.begin(), g_alloc_log.end(), [&](const AllocRec& a) { return a.addr == r.addr; }))
            g_alloc_log.push_back(r);
}
std::vector<AllocRec> runtime_alloc_log() {
    std::vector<AllocRec> v;
    {
        std::lock_guard<std::mutex> lk(g_alloc_log_m);
        v = g_alloc_log;
    }
    std::sort(v.begin(), v.end(), [](const AllocRec& a, const AllocRec& b) { return a.addr < b.addr; });
    return v;
}

std::string read_cstr(uint32_t ea) {
    if (!ea) return {};
    return std::string((const char*)ptr(ea));
}

void write_cstr(uint32_t ea, const std::string& s, uint32_t max) {
    uint32_t n = (uint32_t)std::min<size_t>(s.size(), max - 1);
    memcpy(ptr(ea), s.data(), n);
    ptr(ea)[n] = 0;
}
}  // namespace mem

std::string guest_backtrace(const Cpu* c, int max_frames) {
    char buf[16];
    snprintf(buf, sizeof buf, "lr=%08X", c->lr);
    std::string out = buf;
    for (uint32_t sp = c->r[1], i = 0; i < (uint32_t)max_frames && sp; i++) {
        uint32_t prev = ld32(sp);
        if (!prev || prev <= sp) break;
        snprintf(buf, sizeof buf, " <- %08X", ld32(prev + 4));
        out += buf;
        sp = prev;
    }
    return out;
}

// ---------------------------------------------------------------- loader
bool load_rpx(const std::string& path, LoadedModule& out) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) return false;
    if (f.tellg() < 0 || f.tellg() > (std::streampos)(32u << 20)) return false;
    std::vector<uint8_t> d((size_t)f.tellg());
    f.seekg(0).read((char*)d.data(), (std::streamsize)d.size());
    std::string err; guestmap::Layout layout;
    if (!guestmap::parseRpx(d, layout, err)) {
        LOG("[boot] %s: %s", path.c_str(), err.c_str());
        return false;
    }
    if (!guestmap::loadCosBeside(path, layout, err))
        LOG("[boot] cos.xml beside %s: %s (using defaults)", path.c_str(), err.c_str());
    if (!guestmap::validate(layout, err)) {
        LOG("[boot] %s: %s", path.c_str(), err.c_str());
        return false;
    }
    guestmap::apply(layout, PPC_MEM_BASE);
    out.entry = layout.entry;
    out.sda_base = layout.sdaBase;
    out.sda2_base = layout.sda2Base;
    out.stack_size = layout.stackSize;
    out.data_end = layout.dataEnd;
    out.mem2_end = layout.mem2Hi;
    LOG("[boot] guest map: text %08X-%08X data_end %08X mem2_end %08X",
        layout.textLo, layout.textHi, layout.dataEnd, layout.mem2Hi);
    return true;
}

// ---------------------------------------------------------------- dispatch
extern "C" PpcFunc* g_ppc_text_table = nullptr;

namespace dispatch {
static constexpr uint32_t kTextBase = guestmap::kTextTableBase;
static constexpr uint32_t kTextSize = 0x01000000;
static PpcFunc* g_text_table;                        // indexed by (addr - kTextBase) / 4
// lock-free direct tables for import slots and host functions (called through pointers a lot)
static constexpr uint32_t kHostSize = 0x80000;                              // host functions, 8-byte steps
static std::atomic<PpcFunc> g_slot_table[guestmap::kSlotSize / 4];
static std::atomic<PpcFunc> g_host_table[kHostSize / 8];
static std::unordered_map<uint32_t, PpcFunc> g_other;
static std::shared_mutex g_other_mutex;
static std::atomic<uint32_t> g_next_host{mem::kHleFuncBase};
static std::unordered_map<uint32_t, std::string> g_host_names;

void init() {
    g_text_table = (PpcFunc*)calloc(kTextSize / 4, sizeof(PpcFunc));
    g_ppc_text_table = g_text_table;  // for the recompiled code's inline lookup (ppc.h)
    for (unsigned i = 0; i < g_recomp_func_count; i++) set(g_recomp_funcs[i].addr, g_recomp_funcs[i].fn);
    // imported functions are reachable through their import slot addresses
    for (unsigned i = 0; i < g_recomp_import_count; i++)
        if (g_recomp_imports[i].is_func) set(g_recomp_imports[i].slot, g_recomp_imports[i].fn);
}

void set(uint32_t addr, PpcFunc fn) {
    if (addr - kTextBase < kTextSize) {
        g_text_table[(addr - kTextBase) >> 2] = fn;
        return;
    }
    if (addr - guestmap::kSlotBase < guestmap::kSlotSize && !(addr & 3)) { g_slot_table[(addr - guestmap::kSlotBase) >> 2] = fn; return; }
    if (addr - mem::kHleFuncBase < kHostSize && !(addr & 7)) { g_host_table[(addr - mem::kHleFuncBase) >> 3] = fn; return; }
    std::unique_lock lk(g_other_mutex);
    g_other[addr] = fn;
}

PpcFunc lookup(uint32_t addr) {
    if (addr - kTextBase < kTextSize) return g_text_table[(addr - kTextBase) >> 2];
    if (addr - guestmap::kSlotBase < guestmap::kSlotSize && !(addr & 3)) return g_slot_table[(addr - guestmap::kSlotBase) >> 2].load(std::memory_order_relaxed);
    if (addr - mem::kHleFuncBase < kHostSize && !(addr & 7))
        return g_host_table[(addr - mem::kHleFuncBase) >> 3].load(std::memory_order_relaxed);
    std::shared_lock lk(g_other_mutex);
    auto it = g_other.find(addr);
    return it == g_other.end() ? nullptr : it->second;
}

uint32_t containing(uint32_t addr) {
    if (addr >= packs::kCodeCave && addr < packs::cave_end()) {
        std::shared_lock lk(g_other_mutex);
        uint32_t fn = 0;
        for (auto& [a, f] : g_other)
            if (a >= packs::kCodeCave && a <= addr && a > fn) fn = a;
        return fn;
    }
    if (addr - kTextBase >= kTextSize) return 0;
    uint32_t i = (addr - kTextBase) >> 2;
    for (uint32_t n = 0; n < 0x10000; n++, i--) {  // functions are far shorter than 256 KiB
        if (g_text_table[i]) return kTextBase + (i << 2);
        if (!i) break;
    }
    return 0;
}

std::vector<std::pair<uint32_t, std::string>> host_functions() {
    std::shared_lock lk(g_other_mutex);
    std::vector<std::pair<uint32_t, std::string>> v(g_host_names.begin(), g_host_names.end());
    std::sort(v.begin(), v.end());
    return v;
}

static std::unordered_map<std::string, PpcFunc> g_host_by_name;
static std::unordered_map<std::string, PpcFunc>& static_host_names() {
    static std::unordered_map<std::string, PpcFunc> m;
    return m;
}
HostName::HostName(const char* n, PpcFunc fn) : name(n) { static_host_names()[n] = fn; }

uint32_t register_host(PpcFunc fn, const char* name) {
    uint32_t placed = 0;
    {
        std::shared_lock lk(g_other_mutex);
        for (auto& [a, n] : g_host_names)
            if (n == name) placed = a;
    }
    if (placed && lookup(placed) == fn) return placed;
    uint32_t a = g_next_host.fetch_add(8);
    set(a, fn);
    std::unique_lock lk(g_other_mutex);
    g_host_names[a] = name;
    g_host_by_name[name] = fn;
    return a;
}

PpcFunc host_by_name(const std::string& name) {
    std::shared_lock lk(g_other_mutex);
    auto it = g_host_by_name.find(name);
    if (it != g_host_by_name.end()) return it->second;
    auto st = static_host_names().find(name);
    return st == static_host_names().end() ? nullptr : st->second;
}

void place_host(uint32_t addr, PpcFunc fn, const std::string& name) {
    set(addr, fn);
    {
        std::unique_lock lk(g_other_mutex);
        g_host_names[addr] = name;
        g_host_by_name[name] = fn;
    }
    uint32_t next = g_next_host.load();
    while (next < addr + 8 && !g_next_host.compare_exchange_weak(next, addr + 8)) {}
}
}  // namespace dispatch

extern "C" void ppc_host_call(Cpu* c, PpcFunc fn) {
    exception_report::boundary<HlePassThrough>("native game callback", [&] { fn(c); });
}

extern "C" void ppc_dispatch(Cpu* c) {
    PpcFunc f = dispatch::lookup(c->pc);
    if (!f) fatal("indirect branch to unknown address %08X (lr=%08X ctr=%08X)", c->pc, c->lr, c->ctr);
    if (c->pc - guestmap::kSlotBase < guestmap::kSlotSize || c->pc - mem::kHleFuncBase < dispatch::kHostSize) {
        ppc_host_call(c, f);
        return;
    }
    MUSTTAIL return f(c);
}

static uint32_t guest_call_raw(Cpu* c, uint32_t fn, std::initializer_list<uint32_t> args) {
    uint32_t save_lr = c->lr, save_ctr = c->ctr, save_sp = c->r[1];
    // open a minimal frame so the callee's LR save slot doesn't clobber our caller's frame
    c->r[1] -= 0x40;
    st32(c->r[1], save_sp);
    int i = 3;
    for (uint32_t a : args) c->r[i++] = a;
    c->lr = 0;
    c->pc = fn;
    ppc_dispatch(c);
    c->r[1] = save_sp;
    c->lr = save_lr;
    c->ctr = save_ctr;
    return c->r[3];
}

GuestVolatileGuard::GuestVolatileGuard(Cpu* cpu) : c(cpu), r0(cpu->r[0]), xer_so(cpu->xer_so), xer_ov(cpu->xer_ov), xer_ca(cpu->xer_ca), xer_bc(cpu->xer_bc), fpscr(cpu->fpscr), res_addr(cpu->res_addr), res_val(cpu->res_val) {
    for (int i = 0; i < 10; ++i) r[i] = cpu->r[3 + i];
    for (int i = 0; i < 14; ++i) {
        f_ps0[i] = cpu->f[i].ps0;
        f_ps1[i] = cpu->f[i].ps1;
    }
    memcpy(cr, cpu->cr, sizeof(cr));
    memcpy(gqr, cpu->gqr, sizeof(gqr));
}

GuestVolatileGuard::~GuestVolatileGuard() {
    c->r[0] = r0;
    for (int i = 0; i < 10; ++i) c->r[3 + i] = r[i];
    for (int i = 0; i < 14; ++i) {
        c->f[i].ps0 = f_ps0[i];
        c->f[i].ps1 = f_ps1[i];
    }
    memcpy(c->cr, cr, sizeof(cr));
    c->xer_so = xer_so;
    c->xer_ov = xer_ov;
    c->xer_ca = xer_ca;
    c->xer_bc = xer_bc;
    c->fpscr = fpscr;
    memcpy(c->gqr, gqr, sizeof(gqr));
    c->res_addr = res_addr;
    c->res_val = res_val;
}

uint32_t guest_call(Cpu* c, uint32_t fn, std::initializer_list<uint32_t> args) {
    GuestVolatileGuard guard(c);
    return guest_call_raw(c, fn, args);
}

float guest_call_f32(Cpu* c, uint32_t fn, std::initializer_list<uint32_t> args) {
    GuestVolatileGuard guard(c);
    guest_call_raw(c, fn, args);
    return (float)c->f[1].ps0;
}

uint32_t guest_call_preserving(Cpu* c, uint32_t fn, std::initializer_list<uint32_t> args) {
    return guest_call(c, fn, args);
}

extern "C" void ppc_cr_poisoned(Cpu* c, int bit, uint32_t addr) {
    fatal("CR liveness: bit %d read at %08X without a live store (lr=%08X)", bit, addr, c->lr);
}

extern "C" void ppc_unimplemented(Cpu* c, uint32_t addr, uint32_t insn) {
    fatal("unimplemented instruction %08X at %08X (lr=%08X)", insn, addr, c->lr);
}

extern "C" void ppc_undef_call(Cpu*, uint32_t addr) {
    log_msg("call to undefined symbol at %08X: treated as no-op return", addr);
}

extern "C" void ppc_trap(Cpu* c, uint32_t addr) {
    fatal("guest trap at %08X (lr=%08X r3=%08X)", addr, c->lr, c->r[3]);
}

// ---------------------------------------------------------------- HLE registry
static std::vector<HleReg*>& hle_registry() {
    static std::vector<HleReg*> r;
    return r;
}
HleReg::HleReg(const char* l, const char* n, PpcFunc f) : lib(l), name(n), fn(f) { hle_registry().push_back(this); }

PpcFunc hle_find(const char* lib, const char* name) {
    std::string l = lib;
    if (l.size() > 4 && l.substr(l.size() - 4) == ".rpl") l.resize(l.size() - 4);
    if (l == "sndcore2") l = "snd_core";
    for (HleReg* r : hle_registry())
        if (l == r->lib && strcmp(name, r->name) == 0) return r->fn;
    return nullptr;
}

extern "C" void hle_unimplemented(Cpu* c, const char* lib, const char* name) {
    static std::mutex m;
    static std::unordered_map<std::string, int> seen;
    {
        std::lock_guard<std::mutex> lk(m);
        int& n = seen[std::string(lib) + "." + name];
        if (n++ < 3)
            log_msg("[hle] unimplemented %s.%s(%08X, %08X, %08X, %08X) lr=%08X", lib, name, c->r[3], c->r[4], c->r[5],
                    c->r[6], c->lr);
    }
    c->r[3] = 0;
}
