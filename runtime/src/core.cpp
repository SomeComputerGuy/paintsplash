// Guest memory, RPX loading, function dispatch, logging and HLE registry.
#ifdef __APPLE__
#include <mach-o/ldsyms.h>  // _mh_execute_header
#endif
#include <sys/mman.h>
#include <unistd.h>
#include <zlib.h>

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <mutex>
#include <shared_mutex>
#include <unordered_map>
#include <vector>

#include "platform.h"
#include "rpx_inflate.h"
#include "recomp_table.h"
#include "runtime.h"
#include "log_queue.h"
#include "native_text_startup_seal.h"
#ifdef __ANDROID__
#include <android/log.h>
#endif

bool g_trace_hle = getenv("WWHD_TRACE_HLE") != nullptr;  // log HLE calls and file accesses (macOS: --trace)
namespace config {
std::string game_dir = "game";
std::string save_dir = "save";
std::string cache_dir;
std::string code_dir;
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
    logq::Queue::each(rec, [](const char* s, size_t n) {
        if (n == strlen(s)) platform::log_line(s);
        else platform::log_line(std::string(s, n).c_str());
    });
}
static bool log_sync() {
    static const bool on = [] {
        const char* e = getenv("WWHD_LOG_SYNC");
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
void log_crash_flush() {
    if (log_sync()) return;
    std::string rec;
    if (!log_queue().try_take(rec) || rec.empty()) return;
    logq::Queue::each(rec, [&](const char* s, size_t n) {
#ifdef __ANDROID__
        __android_log_write(ANDROID_LOG_INFO, "wwhd", s);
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
    abort();
}

// ---------------------------------------------------------------- memory
namespace mem {
static std::atomic<uint32_t> g_runtime_top{kRuntimeStart};

void init() {
    if (!platform::map_fixed(PPC_MEM_BASE, 0x100000000ull)) fatal("cannot reserve guest address space at %p", PPC_MEM_BASE);
    // null page guard: catches guest null-pointer accesses
    mprotect(PPC_MEM_BASE, 0x10000, PROT_NONE);
    // guard ranges around the window: the recompiled code's D-form accesses add their offset (+-32 KiB)
    // in 64 bits (recomp/ops.c), so one that wraps on the console lands here and faults
#ifndef MAP_FIXED_NOREPLACE
#define MAP_FIXED_NOREPLACE 0x100000
#endif
    for (uint8_t* g : {PPC_MEM_BASE - 0x10000, PPC_MEM_BASE + 0x100000000ull}) {
        void* p = mmap(g, 0x10000, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED_NOREPLACE, -1, 0);
        if (p != (void*)g) {
            if (p != MAP_FAILED) munmap(p, 0x10000);
            LOG("[mem] no guard range at %p (taken): an access wrapping past the guest window isn't caught", g);
        }
    }
}

// start of the loaded executable (macOS) or shared library (Android)
#ifdef __APPLE__
static const void* image_base() { return &_mh_execute_header; }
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
void raise_runtime_top(uint32_t top) {
    uint32_t cur = g_runtime_top.load();
    while (cur < top && !g_runtime_top.compare_exchange_weak(cur, top)) {}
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

// ---------------------------------------------------------------- loader
static uint32_t be32(const uint8_t* p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static uint16_t be16(const uint8_t* p) { return (uint16_t)(p[0] << 8 | p[1]); }

bool load_rpx(const std::string& path, LoadedModule& out) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) return false;
    if (f.tellg() < 0 || f.tellg() > (std::streampos)(32u << 20)) return false;
    f.seekg(0);
    std::vector<uint8_t> d((std::istreambuf_iterator<char>(f)), {});
    if (d.size() < 0x34) return false;
    uint32_t shoff = be32(&d[0x20]);
    uint16_t shentsize = be16(&d[0x2E]), shnum = be16(&d[0x30]);
    if (shentsize < 40 || (uint64_t)shoff + (uint64_t)shnum * shentsize > d.size()) return false;
    out.entry = be32(&d[0x18]);
    out.data_end = 0;
    for (int i = 0; i < shnum; i++) {
        const uint8_t* sh = &d[shoff + i * shentsize];
        uint32_t type = be32(sh + 4), flags = be32(sh + 8), addr = be32(sh + 12), off = be32(sh + 16), size = be32(sh + 20);
        std::vector<uint8_t> data;
        if (type != 8 && size) {
            if ((uint64_t)off + size > d.size()) return false;
            if (flags & 0x08000000) {
                if (size < 4) return false;
                uLongf dlen = be32(&d[off]);
                if (dlen > (32u << 20)) return false;
                data.resize(dlen);
                if (!inflate_exact(&d[off + 4], size - 4, data.data(), dlen)) return false;
            } else {
                data.assign(d.begin() + off, d.begin() + off + size);
            }
        }
        if (type == 0x80000004 && data.size() >= 0x30) {  // RPL file info
            out.sda_base = be32(&data[0x24]);
            out.sda2_base = be32(&data[0x28]);
            out.stack_size = be32(&data[0x2C]);
        }
        // allocated sections in the text/data regions
        if ((flags & 2) && addr >= 0x02000000 && addr < 0xC0000000) {
            if (type == 8) {
                if (size > (32u << 20) || (uint64_t)addr + size > 0x100000000ull) return false;
                memset(mem::ptr(addr), 0, size);
                out.data_end = std::max(out.data_end, addr + size);
            } else {
                memcpy(mem::ptr(addr), data.data(), data.size());
                if (addr >= mem::kMem2Start) out.data_end = std::max(out.data_end, addr + (uint32_t)data.size());
            }
        }
    }
    return true;
}

// ---------------------------------------------------------------- dispatch
extern "C" PpcFunc* g_ppc_text_table = nullptr;

namespace dispatch {
static detail::StartupSeal native_text_seal;
static PpcFunc* sealed_text_table = nullptr;
static constexpr uint32_t kTextBase = 0x02000000;
static constexpr uint32_t kTextSize = 0x01000000;  // 16 MiB covers cking.rpx .text
static PpcFunc* g_text_table;                        // indexed by (addr - kTextBase) / 4
// lock-free direct tables for import slots and host functions (called through pointers a lot)
static constexpr uint32_t kSlotBase = 0xC0000000, kSlotSize = 0x40000;     // import stubs, 4-byte steps
static constexpr uint32_t kHostSize = 0x80000;                              // host functions, 8-byte steps
static std::atomic<PpcFunc> g_slot_table[kSlotSize / 4];
static std::atomic<PpcFunc> g_host_table[kHostSize / 8];
static std::unordered_map<uint32_t, PpcFunc> g_other;
static std::shared_mutex g_other_mutex;
static std::atomic<uint32_t> g_next_host{mem::kHleFuncBase};
static std::unordered_map<uint32_t, std::string> g_host_names;

void init() {
    auto mutation = native_text_seal.lock();
    if (!native_text_seal.begin_initialize()) return;
    g_text_table = (PpcFunc*)calloc(kTextSize / 4, sizeof(PpcFunc));
    g_ppc_text_table = g_text_table;  // for the recompiled code's inline lookup (ppc.h)
    for (unsigned i = 0; i < g_recomp_func_count; i++) set(g_recomp_funcs[i].addr, g_recomp_funcs[i].fn);
    // imported functions are reachable through their import slot addresses
    for (unsigned i = 0; i < g_recomp_import_count; i++)
        if (g_recomp_imports[i].is_func) set(g_recomp_imports[i].slot, g_recomp_imports[i].fn);
}

void set(uint32_t addr, PpcFunc fn) {
    if (addr - kTextBase < kTextSize) {
        auto mutation = native_text_seal.lock();
        if (!native_text_seal.writable()) return;
        g_text_table[(addr - kTextBase) >> 2] = fn;
        return;
    }
    if (addr - kSlotBase < kSlotSize && !(addr & 3)) { g_slot_table[(addr - kSlotBase) >> 2] = fn; return; }
    if (addr - mem::kHleFuncBase < kHostSize && !(addr & 7)) { g_host_table[(addr - mem::kHleFuncBase) >> 3] = fn; return; }
    std::unique_lock lk(g_other_mutex);
    g_other[addr] = fn;
}

bool seal_native_text() noexcept { try {
    auto mutation = native_text_seal.lock();
    if (!g_text_table || !native_text_seal.seal()) return false;
    if (!sealed_text_table) sealed_text_table = g_text_table;
    return sealed_text_table == g_text_table;
} catch (...) { return false; } }
bool native_text_sealed() noexcept { try {
    auto mutation = native_text_seal.lock();
    return native_text_seal.current() && sealed_text_table && sealed_text_table == g_text_table;
} catch (...) { return false; } }
PpcFunc lookup(uint32_t addr) {
    if (addr - kTextBase < kTextSize) return g_text_table[(addr - kTextBase) >> 2];
    if (addr - kSlotBase < kSlotSize && !(addr & 3)) return g_slot_table[(addr - kSlotBase) >> 2].load(std::memory_order_relaxed);
    if (addr - mem::kHleFuncBase < kHostSize && !(addr & 7))
        return g_host_table[(addr - mem::kHleFuncBase) >> 3].load(std::memory_order_relaxed);
    std::shared_lock lk(g_other_mutex);
    auto it = g_other.find(addr);
    return it == g_other.end() ? nullptr : it->second;
}

uint32_t containing(uint32_t addr) {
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

uint32_t register_host(PpcFunc fn, const char* name) {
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
    return it == g_host_by_name.end() ? nullptr : it->second;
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
    if (mainprof::on(c)) mainprof::bump(mainprof::g_dispatches);
    PpcFunc f = dispatch::lookup(c->pc);
    if (!f) fatal("indirect branch to unknown address %08X (lr=%08X ctr=%08X)", c->pc, c->lr, c->ctr);
    if (c->pc - dispatch::kSlotBase < dispatch::kSlotSize || c->pc - mem::kHleFuncBase < dispatch::kHostSize) {
        ppc_host_call(c, f);
        return;
    }
    MUSTTAIL return f(c);
}

uint32_t guest_call(Cpu* c, uint32_t fn, std::initializer_list<uint32_t> args) {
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

extern "C" void ppc_cr_poisoned(Cpu* c, int bit, uint32_t addr) {
    fatal("CR liveness: bit %d read at %08X without a live store (lr=%08X)", bit, addr, c->lr);
}

extern "C" void ppc_unimplemented(Cpu* c, uint32_t addr, uint32_t insn) {
    fatal("unimplemented instruction %08X at %08X (lr=%08X)", insn, addr, c->lr);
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
    for (HleReg* r : hle_registry())
        if (l == r->lib && strcmp(name, r->name) == 0) return r->fn;
    return nullptr;
}

PpcFunc hle_find_any(const char* name) {
    for (HleReg* r : hle_registry())
        if (strcmp(name, r->name) == 0) return r->fn;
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

namespace mem {
namespace { std::atomic<bool> g_game_loaded{false}; }
bool game_loaded() { return g_game_loaded.load(std::memory_order_acquire); }
void set_game_loaded() { g_game_loaded.store(true, std::memory_order_release); }
}
