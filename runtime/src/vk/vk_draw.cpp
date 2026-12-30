#include <algorithm>
#include <bitset>
#include <chrono>
#include <glslang/build_info.h>
extern "C" uint64_t g_shader_state_gen;  // gx2_core.cpp: bumped by shader-relevant register changes
extern "C" uint64_t g_draw_state_gen;
extern "C" uint32_t g_draw_dirty_mask;
extern "C" uint64_t g_target_state_gen;
extern "C" uint64_t g_fb_state_gen;
extern "C" uint64_t g_dyn_state_gen;
extern "C" uint64_t g_alu_const_gen[2];
constexpr uint32_t kSgPsTex = 1u << 1, kSgVsTex = 1u << 2, kSgScissor = 1u << 3;
// Draw calls on Vulkan: shader translation (Cemu decompiler, GLSL -> SPIR-V), pipelines, resource
// binding and primitive submission. Binding conventions are those of
// the Vulkan GLSL the decompiler emits (one descriptor set per stage, as in Cemu's Vulkan renderer).
#include "../on_cores.h"
#include "../packs.h"
#include "../title_texts.h"
#include "area_sample.h"
#include "game_effects.h"
#include "shadow_blocks.h"
#include "texture_swizzle.h"
#include "hud_coverage.h"
#include "between.h"
#include "between_draws.h"
#include "moving.h"
#include "moving_draws.h"
#include "real60.h"
#include "reproj.h"
#include "../../third_party/paintsplash_vk/sampler_filtering.h"
#include "Cafe/HW/Latte/Core/FetchShader.h"
#include "Cafe/HW/Latte/Core/LatteCachedFBO.h"
#include "Cafe/HW/Latte/Core/LatteShader.h"
#include "Cafe/HW/Latte/ISA/LatteReg.h"
#include "Cafe/HW/Latte/ISA/RegDefines.h"
#include "Cafe/HW/Latte/LegacyShaderDecompiler/LatteDecompiler.h"
#include "gx2/gx2.h"
#include "gx2/gx2_cmd.h"
#include "platform.h"
#include "runtime.h"
#include "util/helpers/StringBuf.h"
#include "vk.h"
#include "vk_window.h"
#include "vk_record.h"
#include "vk_compile_journal.h"
#include "vk_compile_workers.h"
#include "vk_pipeline_failure.h"
#include "vk_slow_pipelines.h"
#include "vk_spirv_cache.h"
#include "vk_spirv_precision.h"
#include "../mem_writes.h"
#include "flat_table.h"
#include "full_cover.h"
#include "set_pools.h"
#include <glslang/Public/ShaderLang.h>

#include <climits>
#include <fcntl.h>
#ifndef __APPLE__
#include <malloc.h>
#endif
#include <condition_variable>
#include <cstdarg>
#include <ctime>
#include <deque>
#include <map>
#include <set>
#include <sys/stat.h>
#include <thread>
#include <unordered_set>
#include <unistd.h>
#include <zlib.h>
#if defined(__aarch64__)
#include <arm_neon.h>
#elif defined(__SSSE3__)
#include <tmmintrin.h>
#endif
#if defined(__aarch64__) && defined(__linux__)
#include <arm_acle.h>
#include <sys/auxv.h>
#define HAS_CRC32 (getauxval(AT_HWCAP) & (1UL << 7))
#elif defined(__aarch64__) && defined(_WIN32)
#include <arm_acle.h>
#include <windows.h>
#define HAS_CRC32 IsProcessorFeaturePresent(PF_ARM_V8_CRC32_INSTRUCTIONS_AVAILABLE)
#elif defined(__aarch64__) && defined(__APPLE__)
#include <arm_acle.h>
#define HAS_CRC32 1
#elif defined(__x86_64__) && defined(__SSE4_2__)
#include <nmmintrin.h>
#define HAS_X86_CRC32 1
#endif

LatteDecompilerShader* FinishDecompiledShader(LatteDecompilerOutput_t& decompilerOutput);
LatteFetchShader* LatteShaderRecompiler_createFetchShader(LatteFetchShader::CacheHash fsHash, uint32* contextRegister,
                                                           uint32* fsProgramCode, uint32 fsProgramSize);
void LatteShader_calculateFSKey(LatteFetchShader* fetchShader);

using namespace Latte;


namespace gfx {
bool compile_glsl_stage(const char* src, EShLanguage stage, std::vector<uint32_t>& spirv, std::string& log, bool relaxedPrecision = false);
static float bitsf_(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }

static uint64_t g_log_frame = ~0ull, g_log_frame_end = 0;
static bool g_log_init = [] {
    if (const char* e = getenv("PAINTSPLASH_LOG_FRAME")) {
        g_log_frame = strtoull(e, (char**)&e, 10);
        g_log_frame_end = *e == '-' ? strtoull(e + 1, nullptr, 10) : g_log_frame;
    }
    return true;
}();
// capture: the next frame's draw log goes to captures/<time>/draws.log and every full-screen pass
// (post-processing / deferred lighting) has its target dumped there
static std::atomic<bool> g_capture_requested{false};
static uint64_t g_capture_frame = ~0ull;
static std::string g_capture_dir;
static FILE* g_capture_log = nullptr;
void request_capture() { g_capture_requested = true; }
static bool capturing() { return R.frame == g_capture_frame; }
bool log_this_frame() { return capturing() || (R.frame >= g_log_frame && R.frame <= g_log_frame_end); }
static void dlog(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
static void dlog(const char* fmt, ...) {
    char line[4096];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    if (capturing() && g_capture_log) fprintf(g_capture_log, "%s\n", line);
    else LOG("%s", line);
}
#define DLOG(...) do { if (log_this_frame()) dlog(__VA_ARGS__); } while (0)

// called from swap() after R.frame advanced; returns the capture directory when this frame is captured
const char* capture_begin_frame() {
    if (g_capture_log) { fclose(g_capture_log); g_capture_log = nullptr; }
    static uint64_t envFrame = getenv("PAINTSPLASH_CAPTURE") ? strtoull(getenv("PAINTSPLASH_CAPTURE"), nullptr, 10) : ~0ull;
    if (!g_capture_requested.exchange(false) && R.frame != envFrame) return nullptr;
    char dir[64];
    time_t t = time(nullptr);
    strftime(dir, sizeof dir, "captures/%Y%m%d-%H%M%S", localtime(&t));
    mkdir("captures", 0755);
    mkdir(dir, 0755);
    g_capture_dir = dir;
    g_capture_frame = R.frame;
    g_capture_log = fopen((g_capture_dir + "/draws.log").c_str(), "w");
    LOG("[gfx] capturing frame %llu to %s", (unsigned long long)R.frame, dir);
    return g_capture_dir.c_str();
}

// fast 64-bit hash over 8-byte words (tail handled bytewise)
static uint64_t hash_bytes(const void* data, size_t n, uint64_t h = 0x9E3779B97F4A7C15ull) {
    const uint8_t* p = (const uint8_t*)data;
    size_t i = 0;
    for (; i + 8 <= n; i += 8) {
        uint64_t v;
        memcpy(&v, p + i, 8);
        h = (h ^ v) * 0xFF51AFD7ED558CCDull;
        h ^= h >> 32;
    }
    for (; i < n; i++) h = (h ^ p[i]) * 0x100000001B3ull;
    return h ^ (h >> 29);
}

#ifdef HAS_CRC32
static const bool g_draw_has_crc = HAS_CRC32 != 0;

__attribute__((target("crc"))) static uint64_t fast_hash_crc(const void* data, size_t n, uint64_t h) {
    const uint8_t* p = (const uint8_t*)data;
    uint32_t a = (uint32_t)h, b = (uint32_t)(h >> 32);
    size_t i = 0;
    for (; i + 16 <= n; i += 16) {
        uint64_t w0, w1;
        memcpy(&w0, p + i, 8);
        memcpy(&w1, p + i + 8, 8);
        a = __crc32cd(a, w0);
        b = __crc32cd(b, w1);
    }
    for (; i + 8 <= n; i += 8) {
        uint64_t w;
        memcpy(&w, p + i, 8);
        a = __crc32cd(a, w);
    }
    for (; i < n; i++) a = __crc32cb(a, p[i]);
    uint64_t r = ((uint64_t)a << 32) | b;
    return r * 0x9E3779B97F4A7C15ull ^ (r >> 31);
}
#elif defined(HAS_X86_CRC32)
static uint64_t fast_hash_crc_x86(const void* data, size_t n, uint64_t h) {
    const uint8_t* p = (const uint8_t*)data;
    uint64_t a = (uint32_t)h, b = (uint32_t)(h >> 32);
    size_t i = 0;
    for (; i + 16 <= n; i += 16) {
        uint64_t w0, w1;
        memcpy(&w0, p + i, 8);
        memcpy(&w1, p + i + 8, 8);
        a = _mm_crc32_u64(a, w0);
        b = _mm_crc32_u64(b, w1);
    }
    for (; i + 8 <= n; i += 8) {
        uint64_t w;
        memcpy(&w, p + i, 8);
        a = _mm_crc32_u64(a, w);
    }
    for (; i < n; i++) a = _mm_crc32_u8((uint32_t)a, p[i]);
    uint64_t r = (a << 32) | (b & 0xFFFFFFFFull);
    return r * 0x9E3779B97F4A7C15ull ^ (r >> 31);
}
#endif

static uint64_t fast_hash_bytes(const void* data, size_t n, uint64_t h = 0x9E3779B97F4A7C15ull) {
#ifdef HAS_CRC32
    if (g_draw_has_crc) return fast_hash_crc(data, n, h);
#elif defined(HAS_X86_CRC32)
    return fast_hash_crc_x86(data, n, h);
#endif
    return hash_bytes(data, n, h);
}

struct DrawProf {
    uint64_t slowSh = 0, slowTgt = 0, indices = 0, recState = 0, recVars = 0, recUbo = 0, recDesc = 0, recCmd = 0;
    uint64_t psHit = 0, psNoPass = 0, psCond = 0, psMissKey = 0, psMissTgt = 0, psTexFail = 0;
    uint64_t vmHit = 0, vmMiss = 0, vmNoMemo = 0, tcHit = 0, tcMiss = 0, tcSkip = 0;
};
static bool g_draw_prof = false;
static DrawProf g_dprof;
static inline uint64_t dprof_ns() {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

// bytes copied to the GPU per category since the last report (vertex data, uniform blocks, uniform variables)
static uint64_t g_bytes_vtx, g_bytes_vtx_shared, g_bytes_ubo, g_bytes_vars, g_bytes_vtx_reused, g_bytes_ubo_reused;
static uint64_t g_stale_reuses;  // tracked reuses a comparison found outdated (copy_tracked)
static uint64_t g_keep_bytes = 0, g_keep_count = 0, g_keep_reused = 0;  // kept vertex copies (kept_vertex_buffer)
static uint64_t g_fast_draws, g_slow_draws;  // draws through the fast path (state reused) and the full one

// Guest data copied for draws, per submission by address and size: a draw whose data is
// byte-identical to an earlier copy in the same submission reuses it (the same mesh or uniform block
// drawn many times). The comparison reads cached upload memory, much cheaper than another copy.
struct SubmissionCopies {
    struct Copy { Upload u; uint64_t gen; size_t shadowOff = 0; bool verified = false; };
    FlatTable<Copy> map;
    std::vector<uint8_t> shadow;
    uint64_t serial = ~0ull;
};
static Upload copy_deduped(SubmissionCopies& c, const void* src, uint32_t addr, uint32_t size, VkDeviceSize align,
                           uint64_t& copied, uint64_t& reused) {
    command_buffer();
    if (R.cmdSerial != c.serial) {  // transient memory is only valid within one submission
        c.map.clear();
        c.shadow.clear();
        c.serial = R.cmdSerial;
    }
    uint64_t key = (uint64_t)addr << 32 | size;
    if (R.uploadCached) {
        SubmissionCopies::Copy* it = c.map.find(key);
        if (it && memcmp(it->u.ptr, src, size) == 0) {
            reused += size;
            return it->u;
        }
        Upload u = upload_alloc(size, align);
        memcpy(u.ptr, src, size);
        copied += size;
        c.map[key] = {u, 0, 0, false};
        return u;
    }
    constexpr size_t kMaxShadowBytes = 8u << 20;
    if (SubmissionCopies::Copy* it = c.map.find(key)) {
        if (it->shadowOff + size <= c.shadow.size() && memcmp(c.shadow.data() + it->shadowOff, src, size) == 0) {
            reused += size;
            return it->u;
        }
        Upload u = upload_alloc(size, align);
        memcpy(u.ptr, src, size);
        copied += size;
        if (it->shadowOff + size <= c.shadow.size()) {
            memcpy(c.shadow.data() + it->shadowOff, src, size);
            it->u = u;
        }
        return u;
    }
    Upload u = upload_alloc(size, align);
    memcpy(u.ptr, src, size);
    copied += size;
    if (c.shadow.size() + size <= kMaxShadowBytes) {
        size_t off = c.shadow.size();
        c.shadow.resize(off + size);
        memcpy(c.shadow.data() + off, src, size);
        c.map[key] = {u, 0, off, false};
    }
    return u;
}

static const bool g_track_writes = [] { const char* e = getenv("PAINTSPLASH_TRACK_WRITES"); return !e || atoi(e) != 0; }();
static Upload copy_tracked(SubmissionCopies& c, uint32_t addr, uint32_t size, VkDeviceSize align, uint64_t& copied, uint64_t& reused) {
    command_buffer();
    if (R.cmdSerial != c.serial) {  // transient memory is only valid within one submission
        c.map.clear();
        c.serial = R.cmdSerial;
    }
    const uint8_t* src = mem::ptr(addr);
    uint64_t key = (uint64_t)addr << 32 | size;
    SubmissionCopies::Copy* it = c.map.find(key);
    if (it && memw::unchanged_since(addr, size, it->gen)) {
        // the check reads the copy back: only from cached upload memory (uncached reads are ~100x
        // slower; original project 3563e7f)
        bool verify = R.uploadCached && !it->verified && ((addr >> 6) + R.frame) % 16 == 0;
        const uint64_t gen = memw::now();
        if (!verify || memcmp(it->u.ptr, src, size) == 0) {
            if (verify) {
                it->verified = true;
                it->gen = gen;
            }
            reused += size;
            return it->u;
        }
        g_stale_reuses++;
        static int logged = 0;
        if (logged < 40) {
            logged++;
            uint32_t at = 0;
            while (at < size && ((const uint8_t*)it->u.ptr)[at] == src[at]) at++;
            LOG("[gfx] write tracking: %s %08X+%X outdated (first difference at +%X, frame %llu)", &copied == &g_bytes_ubo ? "uniform block" : "vertices",
                addr, size, at, (unsigned long long)R.frame);
        }
    }
    uint64_t gen = memw::now();  // before the copy: a write during it makes the next use copy again
    Upload u = upload_alloc(size, align);
    memcpy(u.ptr, src, size);
    copied += size;
    c.map[key] = {u, gen};
    return u;
}

// shader programs rarely change in place: cache their hash per address, revalidated once per frame
// with a sample of the program (its start, middle and end), fully every 32 frames or when the
// sample changed (as textures are checked)
struct ProgramHash {
    uint32_t size;
    uint64_t hash, sample;
    uint64_t frame, fullFrame;
};
static std::unordered_map<uint32_t, ProgramHash> g_program_hashes;
static uint64_t program_sample(const uint8_t* p, uint32_t size) {
    if (size <= 192) return hash_bytes(p, size);
    uint64_t h = hash_bytes(p, 64);
    h = hash_bytes(p + (size / 2 & ~7u), 64, h);
    return hash_bytes(p + size - 64, 64, h);
}
// The game uses ~1600 programs a frame: revalidating each through the map every frame cost ~7% of
// the render thread (lookups that miss the CPU caches). A hash stays valid here while the game hasn't
// written the program's pages since (mem_writes.h, as vertex buffers); each program still goes
// through the map's check on one frame in 16 (spread by address), counting what the tracking missed.
struct ProgramHot { uint32_t addr = 0, size = 0; uint64_t gen = 0, frame = ~0ull, hash = 0; };
static ProgramHot g_program_hot[4096];
// two slots per address (~1600 programs a frame collide often in one): its own, else the less recently used
static ProgramHot& program_hot(uint32_t addr) {
    ProgramHot* p = &g_program_hot[((addr >> 8) * 0x9E3779B1u >> 20) & ~1u];
    if (p[0].addr == addr) return p[0];
    if (p[1].addr == addr) return p[1];
    return p[0].frame + 1 < p[1].frame + 1 ? p[0] : p[1];  // (never used: ~0 + 1 = 0)
}
static uint64_t g_program_map_lookups = 0, g_program_lookups = 0, g_program_stale = 0;
static uint64_t program_hash(uint32_t addr, uint32_t size) {
    ProgramHot& hot = program_hot(addr);
    g_program_lookups++;
    const bool same = hot.addr == addr && hot.size == size;
    if (same && hot.frame == R.frame) return hot.hash;
    const bool verify = ((addr >> 8) + R.frame) % 16 == 0;
    if (same && g_track_writes && !verify && memw::unchanged_since(addr, size, hot.gen)) {
        hot.frame = R.frame;
        return hot.hash;
    }
    g_program_map_lookups++;
    const uint64_t gen = memw::now();  // before reading: a write during it makes the next use check again
    auto& e = g_program_hashes[addr];
    if (!(e.size == size && e.frame == R.frame)) {
        const uint8_t* p = (const uint8_t*)mem::ptr(addr);
        uint64_t sample = program_sample(p, size);
        if (e.size != size || sample != e.sample || R.frame - e.fullFrame >= 32) {
            e.size = size;
            e.hash = hash_bytes(p, size);
            e.sample = sample;
            e.fullFrame = R.frame;
        }
        e.frame = R.frame;
    }
    if (same && e.hash != hot.hash && memw::unchanged_since(addr, size, hot.gen)) g_program_stale++;
    hot = {addr, size, gen, R.frame, e.hash};
    return e.hash;
}

// ---------------------------------------------------------------- compile completion
// Compiles publish their result and signal this; wait_compiled sleeps on it instead of polling
// (from the original project): it wakes as soon as the compile finishes.
static std::mutex g_compile_m;
static std::condition_variable g_compile_cv;
enum CompileState { CS_PENDING, CS_READY, CS_FAILED, CS_DEFERRED };  // deferred: translated from the cache, not compiled yet
struct WaitingBuild {
    const std::atomic<int>* parts[2];
    std::function<void()> fn;
    const void* what;
    bool ready() const {
        return (!parts[0] || parts[0]->load(std::memory_order_acquire) != CS_PENDING) &&
               (!parts[1] || parts[1]->load(std::memory_order_acquire) != CS_PENDING);
    }
};
static std::vector<WaitingBuild> g_waiting_builds;
static void push_ready_build(WaitingBuild&& build);
static void compile_done() {
    std::vector<WaitingBuild> ready;
    {
        std::lock_guard<std::mutex> lk(g_compile_m);
        for (size_t i = 0; i < g_waiting_builds.size();) {
            if (!g_waiting_builds[i].ready()) { i++; continue; }
            ready.push_back(std::move(g_waiting_builds[i]));
            g_waiting_builds.erase(g_waiting_builds.begin() + i);
        }
    }
    g_compile_cv.notify_all();
    for (auto build = ready.rbegin(); build != ready.rend(); ++build) push_ready_build(std::move(*build));
}

static std::atomic<bool> g_making_changed{false};
static bool g_cache_replaying = false;  // translating cache or head-start records, not the game's draws
static unsigned compile_threads() {
    static const unsigned n = [] {
        unsigned v = std::clamp(std::thread::hardware_concurrency() / 2, 2u, 4u);
        if (const char* e = getenv("PAINTSPLASH_COMPILE_THREADS")) v = std::clamp(atoi(e), 1, 8);
        return v;
    }();
    return n;
}
// the game's compiles over the report window (report_stats): count, time in the queue, time compiling
static std::atomic<int> g_game_waiting{0};
static std::atomic<uint64_t> g_game_jobs{0}, g_game_wait_us{0}, g_game_wait_max_us{0}, g_game_run_us{0}, g_game_run_max_us{0};
static void atomic_max(std::atomic<uint64_t>& a, uint64_t v) {
    for (uint64_t cur = a.load(std::memory_order_relaxed); v > cur && !a.compare_exchange_weak(cur, v);) {}
}
namespace {
CompileWorkers g_workers;
void more_workers() {
    const unsigned cores = std::max(std::thread::hardware_concurrency(), 1u), want = cores <= 4 ? 2u : std::min(cores - 2, 6u);
    static std::once_flag once;
    if (want > compile_threads()) std::call_once(once, [&] { g_workers.more(want - compile_threads()); });
}
void push_job(std::function<void()> fn, const void* what, bool urgent, bool inOrder) {
    static std::once_flag once;
    std::call_once(once, [] {
        g_workers.start(compile_threads());
        if (g_slow_pipelines.on()) more_workers();
    });
    // make_changed_pipelines: the game waits for all of these jobs alike, so both groups of workers get
    // them: every fourth job goes to the background workers, the others to the ones at normal priority.
    constexpr unsigned kEveryNthToBackground = 4;
    static std::atomic<unsigned> made{0};
    if (g_making_changed) urgent = made++ % kEveryNthToBackground != 0;
    else if (urgent) {
        auto queued = std::chrono::steady_clock::now();
        g_game_waiting++;
        fn = [fn = std::move(fn), queued] {
            using namespace std::chrono;
            auto t0 = steady_clock::now();
            fn();
            g_game_waiting--;
            uint64_t wait = (uint64_t)duration_cast<microseconds>(t0 - queued).count();
            uint64_t run = (uint64_t)duration_cast<microseconds>(steady_clock::now() - t0).count();
            g_game_jobs++;
            g_game_wait_us += wait;
            g_game_run_us += run;
            atomic_max(g_game_wait_max_us, wait);
            atomic_max(g_game_run_max_us, run);
        };
    }
    g_workers.push(std::move(fn), what, urgent, inOrder);
}
}  // namespace
bool waited_for_shaders() {
    static uint64_t before = 0;
    const uint64_t jobs = g_game_jobs;
    return std::exchange(before, jobs) != jobs || g_game_waiting > 0;
}
static void push_ready_build(WaitingBuild&& build) { push_job(std::move(build.fn), build.what, true, false); }

// ---------------------------------------------------------------- fetch shaders
static std::unordered_map<uint64_t, LatteFetchShader*> g_fetch;
static HotCache<LatteFetchShader*, 256> g_fetch_hot;

struct SwapVertices {
    uint32_t stride = 0;
    uint64_t sig = 0;
    bool all32 = false;
    bool hasPerm = false;
    uint8_t perm[64] = {};
    std::vector<uint32_t> swap32;
    std::vector<uint32_t> swap16;

    void init_fast_paths() {
        all32 = false;
        hasPerm = false;
        if (!stride) return;
        if ((stride & 3u) == 0 && swap16.empty() && swap32.size() * 4 == stride) {
            std::vector<uint8_t> covered(stride / 4, 0);
            bool ok = true;
            for (uint32_t o : swap32) {
                if ((o & 3u) != 0 || o >= stride || covered[o / 4]) { ok = false; break; }
                covered[o / 4] = 1;
            }
            if (ok) all32 = true;
        }
        if (!all32 && (stride == 16 || stride == 32 || stride == 48 || stride == 64)) {
            bool ok = true;
            for (uint32_t i = 0; i < stride; i++) perm[i] = (uint8_t)(i & 15u);
            for (uint32_t o : swap32) {
                if (o + 4 > stride || (o >> 4) != ((o + 3) >> 4)) { ok = false; break; }
                std::swap(perm[o], perm[o + 3]);
                std::swap(perm[o + 1], perm[o + 2]);
            }
            for (uint32_t o : swap16) {
                if (!ok || o + 2 > stride || (o >> 4) != ((o + 1) >> 4)) { ok = false; break; }
                std::swap(perm[o], perm[o + 1]);
            }
            hasPerm = ok;
        }
    }

    void copy_and_apply(const uint8_t* src, uint32_t size, uint8_t* dst) const {
        if (!stride) {
            memcpy(dst, src, size);
            return;
        }
        if (all32) {
            uint32_t at = 0;
#if defined(__aarch64__)
            for (; at + 64 <= size; at += 64) {
                vst1q_u8(dst + at, vrev32q_u8(vld1q_u8(src + at)));
                vst1q_u8(dst + at + 16, vrev32q_u8(vld1q_u8(src + at + 16)));
                vst1q_u8(dst + at + 32, vrev32q_u8(vld1q_u8(src + at + 32)));
                vst1q_u8(dst + at + 48, vrev32q_u8(vld1q_u8(src + at + 48)));
            }
            for (; at + 16 <= size; at += 16)
                vst1q_u8(dst + at, vrev32q_u8(vld1q_u8(src + at)));
#elif defined(__SSSE3__)
            const __m128i shuf = _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
            for (; at + 16 <= size; at += 16)
                _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + at),
                                 _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(src + at)), shuf));
#endif
            for (; at + 4 <= size; at += 4) {
                uint32_t v;
                memcpy(&v, src + at, 4);
                v = __builtin_bswap32(v);
                memcpy(dst + at, &v, 4);
            }
            if (at < size) memcpy(dst + at, src + at, size - at);
            return;
        }
        uint32_t at = 0;
        if (hasPerm) {
#if defined(__aarch64__)
            if (stride == 16) {
                const uint8x16_t p0 = vld1q_u8(perm);
                for (; at + 16 <= size; at += 16)
                    vst1q_u8(dst + at, vqtbl1q_u8(vld1q_u8(src + at), p0));
            } else if (stride == 32) {
                const uint8x16_t p0 = vld1q_u8(perm), p1 = vld1q_u8(perm + 16);
                for (; at + 32 <= size; at += 32) {
                    vst1q_u8(dst + at, vqtbl1q_u8(vld1q_u8(src + at), p0));
                    vst1q_u8(dst + at + 16, vqtbl1q_u8(vld1q_u8(src + at + 16), p1));
                }
            } else if (stride == 48) {
                const uint8x16_t p0 = vld1q_u8(perm), p1 = vld1q_u8(perm + 16), p2 = vld1q_u8(perm + 32);
                for (; at + 48 <= size; at += 48) {
                    vst1q_u8(dst + at, vqtbl1q_u8(vld1q_u8(src + at), p0));
                    vst1q_u8(dst + at + 16, vqtbl1q_u8(vld1q_u8(src + at + 16), p1));
                    vst1q_u8(dst + at + 32, vqtbl1q_u8(vld1q_u8(src + at + 32), p2));
                }
            } else if (stride == 64) {
                const uint8x16_t p0 = vld1q_u8(perm), p1 = vld1q_u8(perm + 16), p2 = vld1q_u8(perm + 32), p3 = vld1q_u8(perm + 48);
                for (; at + 64 <= size; at += 64) {
                    vst1q_u8(dst + at, vqtbl1q_u8(vld1q_u8(src + at), p0));
                    vst1q_u8(dst + at + 16, vqtbl1q_u8(vld1q_u8(src + at + 16), p1));
                    vst1q_u8(dst + at + 32, vqtbl1q_u8(vld1q_u8(src + at + 32), p2));
                    vst1q_u8(dst + at + 48, vqtbl1q_u8(vld1q_u8(src + at + 48), p3));
                }
            }
            if (at == size) return;
#elif defined(__SSSE3__)
            if (stride == 16) {
                const __m128i p0 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(perm));
                for (; at + 16 <= size; at += 16)
                    _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + at),
                                     _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(src + at)), p0));
            } else if (stride == 32) {
                const __m128i p0 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(perm));
                const __m128i p1 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(perm + 16));
                for (; at + 32 <= size; at += 32) {
                    _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + at),
                                     _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(src + at)), p0));
                    _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + at + 16),
                                     _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(src + at + 16)), p1));
                }
            } else if (stride == 48) {
                const __m128i p0 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(perm));
                const __m128i p1 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(perm + 16));
                const __m128i p2 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(perm + 32));
                for (; at + 48 <= size; at += 48) {
                    _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + at),
                                     _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(src + at)), p0));
                    _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + at + 16),
                                     _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(src + at + 16)), p1));
                    _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + at + 32),
                                     _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(src + at + 32)), p2));
                }
            } else if (stride == 64) {
                const __m128i p0 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(perm));
                const __m128i p1 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(perm + 16));
                const __m128i p2 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(perm + 32));
                const __m128i p3 = _mm_loadu_si128(reinterpret_cast<const __m128i*>(perm + 48));
                for (; at + 64 <= size; at += 64) {
                    _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + at),
                                     _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(src + at)), p0));
                    _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + at + 16),
                                     _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(src + at + 16)), p1));
                    _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + at + 32),
                                     _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(src + at + 32)), p2));
                    _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + at + 48),
                                     _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(src + at + 48)), p3));
                }
            }
            if (at == size) return;
#endif
        }
        uint8_t stackBuf[512];
        std::vector<uint8_t> heapBuf;
        uint8_t* tmp = stride <= sizeof(stackBuf) ? stackBuf : (heapBuf.resize(stride), heapBuf.data());
        for (; at + stride <= size; at += stride) {
            memcpy(tmp, src + at, stride);
            for (uint32_t o : swap32) {
                uint32_t v;
                memcpy(&v, tmp + o, 4);
                v = __builtin_bswap32(v);
                memcpy(tmp + o, &v, 4);
            }
            for (uint32_t o : swap16) {
                uint16_t v;
                memcpy(&v, tmp + o, 2);
                v = __builtin_bswap16(v);
                memcpy(tmp + o, &v, 2);
            }
            memcpy(dst + at, tmp, stride);
        }
        if (at < size) {
            const uint32_t rem = size - at;
            memcpy(tmp, src + at, rem);
            for (uint32_t o : swap32) {
                if (o + 4 > rem) continue;
                uint32_t v;
                memcpy(&v, tmp + o, 4);
                v = __builtin_bswap32(v);
                memcpy(tmp + o, &v, 4);
            }
            for (uint32_t o : swap16) {
                if (o + 2 > rem) continue;
                uint16_t v;
                memcpy(&v, tmp + o, 2);
                v = __builtin_bswap16(v);
                memcpy(tmp + o, &v, 2);
            }
            memcpy(dst + at, tmp, rem);
        }
    }
};

struct WideVertices {
    struct Byte { uint32_t from; uint8_t from_byte[4], fixed[4]; };
    uint32_t stride = 0, wideStride = 0;
    std::vector<Byte> bytes;
    std::vector<uint32_t> pairs;
    std::vector<uint32_t> words32;
    std::vector<uint8_t> srcIdx;
    std::vector<uint8_t> fixedVal[2];
    bool hasLut = false;
    SubmissionCopies copies[2];

    void init_lut() {
        hasLut = false;
        if (!stride || !wideStride || stride > 254) return;
        const uint32_t padded = (wideStride + 15u) & ~15u;
        srcIdx.assign(padded, 0xFFu);
        fixedVal[0].assign(padded, 0);
        fixedVal[1].assign(padded, 0);
        for (uint32_t i = 0; i < stride; i++) srcIdx[i] = (uint8_t)i;
        const uint32_t added = wideStride - (uint32_t)bytes.size() * 4;
        for (size_t i = 0; i < bytes.size(); i++) {
            for (int k = 0; k < 4; k++) {
                const uint32_t pos = added + (uint32_t)i * 4 + (uint32_t)k;
                if (bytes[i].from_byte[k]) {
                    srcIdx[pos] = (uint8_t)bytes[i].from;
                } else {
                    srcIdx[pos] = 0xFFu;
                    fixedVal[0][pos] = bytes[i].fixed[k];
                    fixedVal[1][pos] = 0;
                }
            }
        }
        auto swap_pos = [&](uint32_t a, uint32_t b) {
            std::swap(srcIdx[a], srcIdx[b]);
            std::swap(fixedVal[0][a], fixedVal[0][b]);
            std::swap(fixedVal[1][a], fixedVal[1][b]);
        };
        for (uint32_t p : pairs) {
            swap_pos(p, p + 1);
            swap_pos(p + 2, p + 3);
        }
        for (uint32_t o : words32) {
            swap_pos(o, o + 3);
            swap_pos(o + 1, o + 2);
        }
        hasLut = true;
    }

    void convert(const uint8_t* in, uint32_t size, uint8_t* out, bool spare) const {
        uint32_t at = 0;
        if (hasLut) {
            const uint8_t* idx = srcIdx.data();
            const uint8_t* fix = fixedVal[spare ? 1 : 0].data();
#if defined(__aarch64__) || defined(_M_ARM64)
            if (stride <= 64u && wideStride >= 16u) {
                const uint32_t tail = wideStride - 16u;
                const bool hasTail = (wideStride & 15u) != 0;
                for (; at + 64u <= size; at += stride, out += wideStride) {
                    const uint8_t* src = in + at;
                    uint8x16x4_t tab = {{
                        vld1q_u8(src),
                        stride > 16u ? vld1q_u8(src + 16u) : vdupq_n_u8(0),
                        stride > 32u ? vld1q_u8(src + 32u) : vdupq_n_u8(0),
                        stride > 48u ? vld1q_u8(src + 48u) : vdupq_n_u8(0),
                    }};
                    for (uint32_t j = 0; j + 16u <= wideStride; j += 16u) {
                        uint8x16_t v = vorrq_u8(vqtbl4q_u8(tab, vld1q_u8(idx + j)), vld1q_u8(fix + j));
                        vst1q_u8(out + j, v);
                    }
                    if (hasTail) {
                        uint8x16_t v = vorrq_u8(vqtbl4q_u8(tab, vld1q_u8(idx + tail)), vld1q_u8(fix + tail));
                        vst1q_u8(out + tail, v);
                    }
                }
            }
#endif
            for (; at + stride <= size; at += stride, out += wideStride) {
                const uint8_t* src = in + at;
                for (uint32_t j = 0; j < wideStride; j++) {
                    const uint8_t s = idx[j];
                    out[j] = s != 0xFFu ? src[s] : fix[j];
                }
            }
            if (at >= size) return;
        }
        uint8_t stackBuf[256];
        std::vector<uint8_t> heapBuf;
        uint8_t* vertex = wideStride <= sizeof(stackBuf) ? stackBuf : (heapBuf.resize(wideStride), heapBuf.data());
        const uint32_t added = wideStride - (uint32_t)bytes.size() * 4;
        for (; at < size; at += stride, out += wideStride) {
            memset(vertex, 0, wideStride);
            memcpy(vertex, in + at, std::min(stride, size - at));
            for (size_t i = 0; i < bytes.size(); i++)
                for (int k = 0; k < 4; k++) vertex[added + i * 4 + k] = bytes[i].from_byte[k] ? vertex[bytes[i].from] : spare ? 0 : bytes[i].fixed[k];
            for (uint32_t p : pairs) std::swap(vertex[p], vertex[p + 1]), std::swap(vertex[p + 2], vertex[p + 3]);
            for (uint32_t o : words32) {
                uint32_t v;
                memcpy(&v, vertex + o, 4);
                v = __builtin_bswap32(v);
                memcpy(vertex + o, &v, 4);
            }
            memcpy(out, vertex, wideStride);
        }
    }
};

static bool swaps_bytes() {
    static const bool on = [] {
        const char* e = getenv("PAINTSPLASH_VTX_SWAP32");
        g_latteSwap32Bytes = e ? strcmp(e, "0") != 0 : R.props.vendorID == 0x1010;  // Imagination
        LOG("[gfx] vertex byte swap: %s", g_latteSwap32Bytes ? "bytes (PowerVR)" : "shifts");
        return g_latteSwap32Bytes;
    }();
    return on;
}

static uint32_t attrib_byte_size(Latte::E_HWFMT fmt) {
    using enum Latte::E_HWFMT;
    switch (fmt) {
    case HWFMT_8: return 1;
    case HWFMT_8_8:
    case HWFMT_16:
    case HWFMT_16_FLOAT: return 2;
    case HWFMT_8_8_8_8:
    case HWFMT_16_16:
    case HWFMT_16_16_FLOAT:
    case HWFMT_32:
    case HWFMT_32_FLOAT:
    case HWFMT_2_10_10_10:
    case HWFMT_10_10_10_2: return 4;
    case HWFMT_16_16_16_16:
    case HWFMT_16_16_16_16_FLOAT:
    case HWFMT_32_32:
    case HWFMT_32_32_FLOAT: return 8;
    case HWFMT_32_32_32:
    case HWFMT_32_32_32_FLOAT: return 12;
    case HWFMT_32_32_32_32:
    case HWFMT_32_32_32_32_FLOAT: return 16;
    default: return 16;
    }
}

static uint32_t swappable_u32_count(const LatteParsedFetchShaderAttribute& a) {
    using enum Latte::E_HWFMT;
    if (a.endianSwap != LatteConst::VertexFetchEndianMode::SWAP_U32 || a.cpuSwapped) return 0;
    if (a.nfa == 2) {
        if (a.format == HWFMT_32_32_32_32_FLOAT) return 4;
        if (a.format == HWFMT_32_32_32_FLOAT) return 3;
        if (a.format == HWFMT_32_32_FLOAT) return 2;
        if (a.format == HWFMT_32_FLOAT) return 1;
    } else if (a.nfa == 1) {
        if (a.format == HWFMT_32_32_32_32 && !a.isSigned) return 4;
        if (a.format == HWFMT_32_32_32 && !a.isSigned) return 3;
        if (a.format == HWFMT_32_32 && !a.isSigned) return 2;
        if (a.format == HWFMT_32) return 1;
    } else if (a.nfa == 0 && a.format == HWFMT_2_10_10_10) {
        return 1;
    }
    return 0;
}

static uint32_t swappable_u16_count(const LatteParsedFetchShaderAttribute& a) {
    using enum Latte::E_HWFMT;
    if (a.endianSwap != LatteConst::VertexFetchEndianMode::SWAP_U16 || a.cpuSwapped) return 0;
    if (a.format == HWFMT_16_16_16_16_FLOAT && a.nfa == 2) return 4;
    if (a.format == HWFMT_16_16_FLOAT && a.nfa == 2) return 2;
    if (a.format == HWFMT_16_16_16_16 && (a.nfa == 0 || a.nfa == 1 || (a.nfa == 2 && a.isSigned))) return 4;
    if (a.format == HWFMT_16_16 && (a.nfa == 0 || a.nfa == 1 || a.nfa == 2)) return 2;
    return 0;
}

static void swap_vertices(LatteFetchShader* fs, const uint32_t* strides) {
    static const bool on = !getenv("PAINTSPLASH_NO_CPU_VTX_SWAP");
    if (!on) return;
    for (auto& g : fs->bufferGroups) {
        const uint32_t stride = strides[g.attributeBufferIndex];
        if (!stride) continue;
        LatteParsedFetchShaderAttribute* const end = g.attrib + g.attribCount;
        auto overlaps_other = [&](const LatteParsedFetchShaderAttribute* a, uint32_t bytes) {
            for (const auto* b = g.attrib; b != end; b++) {
                if (b == a) continue;
                const uint32_t bbytes = attrib_byte_size(b->format);
                if (a->offset < b->offset + bbytes && b->offset < a->offset + bytes) return true;
            }
            return false;
        };
        if (g.wide) {
            for (auto* a = g.attrib; a != end; a++) {
                const uint32_t n32 = swappable_u32_count(*a);
                if (!n32 || a->offset + n32 * 4 > stride || overlaps_other(a, n32 * 4)) continue;
                for (uint32_t k = 0; k < n32; k++) g.wide->words32.push_back(a->offset + k * 4);
                a->cpuSwapped = true;
            }
            g.wide->init_lut();
            continue;
        }
        std::vector<uint32_t> s32, s16;
        for (auto* a = g.attrib; a != end; a++) {
            if (const uint32_t n32 = swappable_u32_count(*a)) {
                if (a->offset + n32 * 4 <= stride && !overlaps_other(a, n32 * 4)) {
                    for (uint32_t k = 0; k < n32; k++) s32.push_back(a->offset + k * 4);
                    a->cpuSwapped = true;
                }
            } else if (!swaps_bytes()) if (const uint32_t n16 = swappable_u16_count(*a)) {
                if (a->offset + n16 * 2 <= stride && !overlaps_other(a, n16 * 2)) {
                    for (uint32_t k = 0; k < n16; k++) s16.push_back(a->offset + k * 2);
                    a->cpuSwapped = true;
                }
            }
        }
        if (s32.empty() && s16.empty()) continue;
        auto* sw = new SwapVertices;
        sw->stride = stride;
        sw->swap32 = std::move(s32);
        sw->swap16 = std::move(s16);
        uint64_t sig = 0x5357415056545831ull ^ ((uint64_t)stride << 32);
        if (!sw->swap32.empty()) sig = hash_bytes(sw->swap32.data(), sw->swap32.size() * 4, sig);
        sig ^= 0x9E3779B97F4A7C15ull;
        if (!sw->swap16.empty()) sig = hash_bytes(sw->swap16.data(), sw->swap16.size() * 4, sig);
        sw->sig = sig ? sig : 1;
        sw->init_fast_paths();
        g.swapped = sw;
    }
}

static void fetch_words(LatteFetchShader* fs, const uint32_t* strides) {
    for (auto& g : fs->bufferGroups)
        for (int i = 0; i < g.attribCount; i++) {
            auto& a = g.attrib[i];
            const bool half = a.nfa == 2 && (a.format == Latte::E_HWFMT::HWFMT_16_16_16_16_FLOAT || a.format == Latte::E_HWFMT::HWFMT_16_16_FLOAT);
            const bool unorm = a.nfa == 0 && !a.isSigned && a.format == Latte::E_HWFMT::HWFMT_16_16;
            const uint32_t stride = g.wide ? g.wide->wideStride : strides[g.attributeBufferIndex];
            a.words = !a.cpuSwapped && swaps_bytes() && a.endianSwap == LatteConst::VertexFetchEndianMode::SWAP_U16 && (half || unorm) && a.offset % 4 == 0 && stride % 4 == 0;
        }
}

static void widen_vertices(LatteFetchShader* fs, const uint32_t* strides) {
    auto lone = [](const LatteParsedFetchShaderAttribute& a) {
        return a.format == Latte::E_HWFMT::HWFMT_8 && a.nfa <= 1 && !a.isSigned &&
               std::all_of(a.ds, a.ds + 4, [](uint8 d) { return d == 0 || d == 4 || d == 5; });
    };
    auto pair = [](const LatteParsedFetchShaderAttribute& a) {
        return a.format == Latte::E_HWFMT::HWFMT_16_16 && a.nfa == 0 && !a.isSigned && a.endianSwap == LatteConst::VertexFetchEndianMode::SWAP_U16;
    };
    for (auto& g : fs->bufferGroups) {
        const uint32_t stride = strides[g.attributeBufferIndex];
        LatteParsedFetchShaderAttribute* const end = g.attrib + g.attribCount;
        if (!stride || !std::any_of(g.attrib, end, lone)) continue;
        if (std::any_of(g.attrib, end, [&](auto& a) { return a.fetchType != LatteConst::VertexFetchType2::VERTEX_DATA || a.offset >= stride; })) continue;
        auto* w = new WideVertices;
        w->stride = stride;
        w->wideStride = (stride + 3) & ~3u;
        for (auto* a = g.attrib; a != end; a++)
            if (pair(*a) && a->offset + 4 <= stride && std::none_of(g.attrib, end, [&](auto& b) { return &b != a && b.offset >= a->offset && b.offset < a->offset + 4; }))
                w->pairs.push_back(a->offset);
        for (auto* a = g.attrib; a != end; a++) {
            if (pair(*a) && std::count(w->pairs.begin(), w->pairs.end(), a->offset)) {
                a->endianSwap = LatteConst::VertexFetchEndianMode::SWAP_NONE;
                continue;
            }
            if (!lone(*a)) continue;
            WideVertices::Byte b{a->offset, {}, {}};
            for (int k = 0; k < 4; k++) {
                b.from_byte[k] = a->ds[k] == 0;
                b.fixed[k] = a->ds[k] == 5 ? (a->nfa ? 1 : 255) : 0;
                a->ds[k] = (uint8)k;
            }
            a->format = Latte::E_HWFMT::HWFMT_8_8_8_8;
            a->endianSwap = LatteConst::VertexFetchEndianMode::SWAP_NONE;
            a->offset = w->wideStride;
            w->wideStride += 4;
            w->bytes.push_back(b);
        }
        w->init_lut();
        g.wide = w;
    }
}

constexpr uint32_t kFetchOurs = 0x57574653;

// the previous draw's fetch shader (draws in a row mostly share it): within a frame, for the same
// program address, size word and strides (the cache replay's scratch programs reset it)
struct FetchLast {
    uint64_t frame = ~0ull, key = 0, gen = 0;
    uint32_t prog = 0, sizeWord = 0, byteSize = 0, strides[16] = {};
    LatteFetchShader* fs = nullptr;
};
static FetchLast g_fetch_last;

struct FetchAddrEntry {
    uint64_t frame = ~0ull, key = 0, gen = 0;
    uint32_t prog = 0, sizeWord = 0, byteSize = 0;
    uint16_t strides[16] = {};
    LatteFetchShader* fs = nullptr;
};
static FetchAddrEntry g_fetch_addr[512];

static LatteFetchShader* get_fetch_shader(const uint32_t* regs, uint64_t* keyOut) {
    uint32_t prog = regs[mmSQ_PGM_START_FS] << 8;
    if (!prog) return nullptr;
    const uint32_t sizeWord = regs[mmSQ_PGM_START_FS + 1];
    FetchAddrEntry& ae = g_fetch_addr[(prog >> 6) & 511u];
    uint32_t strides[16];
    for (uint32_t b = 0; b < 16; b++) strides[b] = (regs[mmSQ_VTX_ATTRIBUTE_BLOCK_START + b * 7 + 2] >> 11) & 0xFFFF;
    if (ae.frame == R.frame && ae.prog == prog && ae.sizeWord == sizeWord && ae.fs &&
        (!g_track_writes || memw::unchanged_since(prog, ae.byteSize, ae.gen))) {
        bool ok = true;
        for (uint32_t b = 0; b < 16; b++)
            if (ae.strides[b] != (uint16_t)strides[b]) { ok = false; break; }
        if (ok) {
            *keyOut = ae.key;
            return ae.fs;
        }
    }
    FetchLast& L = g_fetch_last;
    if (L.frame == R.frame && L.prog == prog && L.sizeWord == sizeWord && !memcmp(L.strides, strides, sizeof strides) &&
        (!g_track_writes || memw::unchanged_since(prog, L.byteSize, L.gen))) {
        *keyOut = L.key;
        return L.fs;
    }
    const uint64_t gen = memw::now();
    const bool ours = ld32(prog) == kFetchOurs;
    uint32_t size = ours ? 16 + ld32(prog + 4) * 16 : sizeWord << 3;
    if (size > 0x1000) return nullptr;
    uint64_t h = program_hash(prog, size);
    // strides are part of the pipeline's vertex input state
    for (uint32_t b = 0; b < 16; b++) h = (h ^ strides[b]) * 1099511628211ull;
    *keyOut = h;
    LatteFetchShader* fs;
    if (LatteFetchShader** hot = g_fetch_hot.find(h)) {
        fs = *hot;
    } else if (auto it = g_fetch.find(h); it != g_fetch.end()) {
        fs = it->second;
        g_fetch_hot.put(h, fs);
    } else {
        fs = ours ? gx2::build_fetch_shader(prog)
                  : LatteShaderRecompiler_createFetchShader(h, (uint32*)regs, (uint32*)mem::ptr(prog), size);
        if (fs) {
            widen_vertices(fs, strides);
            swap_vertices(fs, strides);
            fetch_words(fs, strides);
        }
        g_fetch[h] = fs;
    }
    L.frame = R.frame;
    L.key = h;
    L.gen = gen;
    L.prog = prog;
    L.sizeWord = sizeWord;
    L.byteSize = size;
    memcpy(L.strides, strides, sizeof strides);
    L.fs = fs;
    if (fs) {
        ae.frame = R.frame;
        ae.key = h;
        ae.gen = gen;
        ae.prog = prog;
        ae.sizeWord = sizeWord;
        ae.byteSize = size;
        for (uint32_t b = 0; b < 16; b++) ae.strides[b] = (uint16_t)strides[b];
        ae.fs = fs;
    }
    return fs;
}

// ---------------------------------------------------------------- shaders
static const bool g_sync_shaders = getenv("PAINTSPLASH_SYNC_SHADERS") != nullptr;

// A compiled shader module, shared by every shader variant whose translation came out identical.
// Shader keys include cross-stage state (a vertex shader is keyed by the pixel shader inputs it
// feeds and vice versa), so one program has many keys but few distinct translations.
struct Module {
    VkShaderModule module = VK_NULL_HANDLE;   // valid once state == CS_READY
    std::atomic<int> state{CS_PENDING};       // CS_DEFERRED: from the cache replay, compiled later (start_module)
    std::string pending;                      // ... with its source (the only copy kept)
    uint64_t hash = 0, key = 0;
    bool vertex = false;
    bool ahead = true;
    bool built = false;
    bool relaxed = false;
};

struct Shader {
    uint64_t key = 0;
    bool vertex = false;
    LatteDecompilerShader* dec = nullptr;
    Module* mod = nullptr;                    // set when compiling is requested
    VkDescriptorSetLayout dsl = VK_NULL_HANDLE;
    std::vector<VkDescriptorSetLayoutBinding> bindings;
    // uniform buffers are dynamic (offset given at bind time), so descriptor sets can be cached;
    // false when the shader has more of them than the device allows
    bool dynamicUbos = false;
    bool used = false;                            // a draw asked for it this session (mark_used)
    uint32_t varsRange = 0;                       // size of the uniform-variable block
    uint32_t gatherUnits = 0;
    game_effects::Effect effect = game_effects::NONE;
    uint32_t blockRange[LATTE_NUM_MAX_UNIFORM_BUFFERS] = {};  // size bound for each uniform block
    struct ActiveUbo { uint8_t slot; uint8_t binding; };
    ActiveUbo activeUbos[LATTE_NUM_MAX_UNIFORM_BUFFERS + 1] = {};
    uint8_t activeUboCount = 0;
    std::atomic<int> state{CS_PENDING};       // translation: CS_FAILED, CS_DEFERRED, else see mod
    // depth clamp emulated (devices without the feature, compile_shader): translated for a draw that
    // wants depth clamp, the shader also gets this variant
    bool clampWanted = false;
    Module* clampMod = nullptr;
    Module* lateMod = nullptr;                // stencil after discard on Arm's driver (late_stencil_variant)
    uint64_t srcHash = 0;
    struct SplitAttr {
        uint32_t semantic;
        int32_t location;
        uint32_t tailLocation;
    };
    std::vector<SplitAttr> splitAttrs;
    bool spareBones = false;
    bool discards = true;
    bool writesDepth = true;
    bool fromPack = false;
    struct VarsMemo {
        uint64_t serial = ~0ull;
        uint64_t aluGen = 0;
        uint64_t rescaleHash = 0;
        uint32_t alphaRef = 0, pointSize = 0, vport0 = 0, vport1 = 0;
        float scaleX = 0.0f, scaleY = 0.0f;
        uint32_t addr[8] = {};
        uint64_t gen[8] = {};
        Upload upload{};
    };
    struct RemapRun {
        uint16_t dstOff;
        uint16_t srcOff;
        uint16_t bytes;
    };
    struct RemapGroup {
        uint16_t regOff;
        uint16_t camEnd;
        uint8_t slot;
        std::vector<RemapRun> runs;
    };
    bool varsMemoOk = false;
    bool varsUsesAlu = false;
    bool varsHasTexRescale = false;
    bool varsNeedZero = true;
    uint8_t varsBufCount = 0;
    uint8_t varsMemoNext = 0;
    uint32_t varsBufRegOff[8] = {};
    uint32_t varsBufEnd[8] = {};
    std::vector<RemapGroup> varsRemapGroups;
    VarsMemo varsMemo[2];
    Shader* anyInputs = nullptr;
    bool takesAnyInputs = false;
    bool positionTraced = false;
    ShaderPosition position{};
};
// compile state of a shader (translation failure, or its module's compile)
static const std::atomic<int>& shader_state(const Shader* s) { return s->mod ? s->mod->state : s->state; }
static std::unordered_map<uint64_t, Module*> g_modules;  // by hash of the translated source; render thread
static size_t g_module_cache_hits;
static std::unordered_map<uint64_t, Shader*> g_shaders_map[2];
static inline std::unordered_map<uint64_t, Shader*>& active_shaders() { return g_shaders_map[fast_shaders() ? 1 : 0]; }
// The shader cache fills active_shaders() with ~200k keys: a lookup there misses the CPU caches two or three
// times (~8% of the render thread with ~2000 lookups a frame). The frame's keys are found here
// first, one cache line each. Shaders are never freed, so an entry stays valid.
// Two slots per key: its own, else the one not used last (alternating).
struct ShaderHot { uint64_t key = 0; Shader* s = nullptr; bool fast = false; };
static ShaderHot g_shader_hot[4096];
static uint8_t g_shader_hot_last[2048];  // per pair: the slot used last
static uint64_t g_shader_lookups = 0, g_shader_map_lookups = 0;
static ShaderHot& shader_hot(uint64_t key, bool fast) {
    uint32_t set = key >> 53;
    ShaderHot* p = &g_shader_hot[set * 2];
    uint32_t i = p[0].s && p[0].key == key && p[0].fast == fast ? 0 : p[1].s && p[1].key == key && p[1].fast == fast ? 1 : g_shader_hot_last[set] ^ 1;
    g_shader_hot_last[set] = i;
    return p[i];
}
// compiles (shaders and pipelines) started and not finished yet; background work holds back while it's high
static std::atomic<int> g_compiles_in_flight{0};
static std::atomic<size_t> g_pipelines_created{0};
size_t pipelines_created() { return g_pipelines_created; }
// time spent per stage, reported with the skip statistics
static double g_t_decompile;
static double g_t_warm;  // the render thread's background warm-up steps (cache_warm_step)
static std::atomic<uint64_t> g_t_spirv_us{0}, g_t_pipeline_us{0};
uint64_t compile_ms() { return (g_t_spirv_us + g_t_pipeline_us) / 1000; }
static double now_ms() { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

static void report_compile_error(const std::string& src, uint64_t key, const std::string& log) {
    LOG("[gfx] shader %016llx failed to compile: %s", (unsigned long long)key, log.c_str());
    static std::atomic<int> dumped{0};
    if (dumped++ < 3) {
        char name[64];
        snprintf(name, sizeof name, "failed_shader_%016llx.glsl", (unsigned long long)key);
        if (FILE* f = fopen(name, "w")) { fputs(src.c_str(), f); fclose(f); }
    }
}

static std::atomic<size_t> g_spv_disk_hits{0};
static void journal_open(const std::string& dir) {
    char jkey[160];
    snprintf(jkey, sizeof jkey, "%08X %08X %08X %s ps-runtime1", R.props.vendorID, R.props.deviceID, R.props.driverVersion,
             getenv("PAINTSPLASH_APP_VERSION") ? getenv("PAINTSPLASH_APP_VERSION") : "");
    compile_journal::open(dir, jkey);
}
static void spirv_cache_open_local(const std::string& dir) {
    journal_open(dir);
    uint64_t fp = hash_bytes("ps-spirv4", 9) ^ (uint64_t(GLSLANG_VERSION_MAJOR) << 48) ^
                  (uint64_t(GLSLANG_VERSION_MINOR) << 32) ^ (uint64_t(GLSLANG_VERSION_PATCH) << 16);
    if (vk_full_precision()) fp ^= 0x465550525243ull;
    spirv_cache_open(dir, fp);
}
}  // namespace gfx

namespace gfx {

static void compile_now(Module* m, uint64_t hash, uint64_t key, bool vertex, const std::string& src) {
    double t0 = now_ms();
    m->hash = hash;
    if (compile_journal::left_out(compile_journal::kModule, hash)) {
        m->state.store(CS_FAILED, std::memory_order_release);
        compile_done();
        return;
    }
    std::vector<uint32_t> spirv;
    if (spirv_cache_read(hash, spirv)) g_spv_disk_hits++;
    else spirv.clear();
    if (spirv.empty()) {
        std::string log;
        const bool compiled = compile_glsl(src.c_str(), vertex, spirv, log, m->relaxed);
        if (!compiled) {
            report_compile_error(src, key, log);
            m->state.store(CS_FAILED, std::memory_order_release);
            compile_done();
            return;
        }
        spirv_cache_store(hash, vertex, spirv);
    }
    VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    ci.codeSize = spirv.size() * 4;
    ci.pCode = spirv.data();
    VkResult made;
    {
        compile_journal::Scope journal(compile_journal::kModule, hash);
        made = vkCreateShaderModule(R.device, &ci, nullptr, &m->module);
    }
    if (made != VK_SUCCESS) {
        LOG("[gfx] shader %016llx: vkCreateShaderModule failed", (unsigned long long)key);
        m->state.store(CS_FAILED, std::memory_order_release);
        compile_done();
        return;
    }
    g_t_spirv_us += (uint64_t)((now_ms() - t0) * 1000);
    m->state.store(CS_READY, std::memory_order_release);
    compile_done();
}

static void free_source(Shader* sh) {
    delete sh->dec->strBuf_shaderSource;
    sh->dec->strBuf_shaderSource = nullptr;
}

static std::vector<Module*> g_deferred_modules;  // the cache replay's new modules, compiled later
static void compile_module(Module* m, uint64_t hash, uint64_t key, bool vertex, std::string src);

// a deferred module's compile, now (first use, or gradually in the background)
static void start_module(Module* m) {
    if (m->state != CS_DEFERRED) return;
    m->state = CS_PENDING;
    compile_module(m, m->hash, m->key, m->vertex, std::move(m->pending));
    m->pending = std::string();
}

static Module* module_for(std::string src, uint64_t key, bool vertex, bool defer, bool optional = false, bool relaxed = false);
static bool depth_clamp_variant(const std::string& src, bool vertex, std::string& out);
static bool late_stencil_variant(const std::string& src, std::string& out);

static bool split_attributes(const Shader* sh, std::string& src) {
    for (auto& sa : sh->splitAttrs) {
        std::string name = "attrDataSem" + std::to_string(sa.semantic);
        if (rewrite_vertex_split(src, name.c_str(), sa.location, sa.tailLocation)) continue;
        LOG("[gfx] vertex shader: split attribute %s not rewritten", name.c_str());
        return false;
    }
    return true;
}

// attach the shader to the module for its translation, compiling that module if it is new; with
// defer (the cache replay) a new module is only created, keeping the source, and compiled later
static void compile_shader(Shader* sh, bool defer = false) {
    std::string src = sh->dec->strBuf_shaderSource->c_str();
    if (sh->vertex && !split_attributes(sh, src)) {
        sh->state = CS_FAILED;
        free_source(sh);
        return;
    }
    // Depth-only and shaded variants of the same geometry must rasterize identical positions:
    // later passes depth-test EQUAL/LEQUAL against the first, and without invariance the driver
    // may compute gl_Position differently per shader (camera-dependent z-fighting: shadow flicker,
    // moire on the ground). As the original project's Vulkan renderer (and Metal's [[invariant]]).
    if (sh->vertex) {
        if (size_t main = src.find("void main("); main != std::string::npos) src.insert(main, "invariant gl_Position;\n");
    }
    static const char* dumpKeys = getenv("PAINTSPLASH_DUMP_SHADER");
    if (dumpKeys) {
        char k[20];
        snprintf(k, sizeof k, "%016llx", (unsigned long long)sh->key);
        if (strstr(dumpKeys, k)) {
            char name[48];
            snprintf(name, sizeof name, "shader_%s.glsl", k);
            if (FILE* f = fopen(name, "w")) { fputs(src.c_str(), f); fclose(f); }
            LOG("[gfx] shader %s written to %s", k, name);
        }
    }
    free_source(sh);
    std::string clampSrc;
    const bool relaxed = !sh->vertex && fast_shaders() && !vk_full_precision() && strstr(R.props.deviceName, "Mali-G52") == nullptr;
    if (sh->clampWanted && !R.features.depthClamp && depth_clamp_variant(src, sh->vertex, clampSrc))
        sh->clampMod = module_for(std::move(clampSrc), sh->key, sh->vertex, defer, false, relaxed);
    std::string lateSrc;
    if (!sh->vertex && sh->discards && R.driverID == VK_DRIVER_ID_ARM_PROPRIETARY && late_stencil_variant(src, lateSrc))
        sh->lateMod = module_for(std::move(lateSrc), sh->key, false, true, true, relaxed);
    sh->mod = module_for(std::move(src), sh->key, sh->vertex, defer, false, relaxed);
}

// the module of a translation: shared by identical sources; compiled now, or with defer only created
// (the cache replay) and compiled on first use. optional: most are never drawn, so it is not made ahead
static size_t g_modules_new;
static Module* module_for(std::string src, uint64_t key, bool vertex, bool defer, bool optional, bool relaxed) {
    uint64_t hash = hash_bytes(src.data(), src.size(), vertex ? 0x5653ull : 0x5053ull) ^ src.size();
    if (relaxed) hash ^= 0x52454C4158454433ull;
    auto it = g_modules.find(hash);
    if (it != g_modules.end()) {
        g_module_cache_hits++;
        if (!defer) start_module(it->second);
        return it->second;
    }
    auto* m = new Module();
    m->hash = hash;
    m->relaxed = relaxed;
    g_modules[hash] = m;
    if (defer) {
        if (!optional) g_modules_new += !spirv_cache_known(hash);
        m->state = CS_DEFERRED;
        m->pending = std::move(src);
        m->key = key;
        m->vertex = vertex;
        if (!optional) g_deferred_modules.push_back(m);
        return m;
    }
    compile_module(m, hash, key, vertex, std::move(src));
    return m;
}

// Depth clamp where the device has none (Mali-G52): the game draws its shadow cascades with depth
// clipping off (PA_CL_CLIP_CNTL), so casters in front of a cascade's near plane (palm crowns, rocks)
// still land in the shadow map, at its nearest depth. Without the feature they were clipped and those
// shadows came and went with the camera (issue #45). The vertex shader variant clamps the position's
// depth at the near plane, per vertex: exact for casters wholly in front; a triangle crossing the plane
// gets a little too deep (at worst a little less shadow). The far side is still clipped: nothing there
// can shadow anything in range, and clamped per vertex big ground triangles reaching past it came out
// too near (wrong shadows on the grass). Per pixel (gl_FragDepth) it was exact but cost the Mali-G52's
// shadow pass 2.4 -> 3.9 ms (no early depth test). Only for pipelines that want depth clamp (get_pipeline).
static bool depth_clamp_variant(const std::string& src, bool vertex, std::string& out) {
    if (!vertex) return false;
    const std::string def = "#define SET_POSITION(_v) ";
    size_t d = src.find(def), eol = d == std::string::npos ? d : src.find_first_of("\r\n", d);
    if (eol == std::string::npos) return false;
    out = src;
    out.insert(eol, "; if (gl_Position.w > 0.0) gl_Position.z = max(gl_Position.z, 0.0)");
    return true;
}

// Arm's driver writes the stencil before the shader discards when the draw has no depth test, so a mask
// cut out by a texture becomes a full rectangle (PPSSPP: Mali-G78 driver r38, Mali-G57 driver r54). A shader
// that writes its own depth is tested after it ran. The depth itself is not used: the test is off.
static bool late_stencil_variant(const std::string& src, std::string& out) {
    const size_t main = src.find("void main()"), open = main == std::string::npos ? main : src.find('{', main);
    if (open == std::string::npos) return false;
    out = src;
    out.insert(open + 1, "\ngl_FragDepth = gl_FragCoord.z;");
    return true;
}

static void compile_module(Module* m, uint64_t hash, uint64_t key, bool vertex, std::string src) {
    if (g_sync_shaders) {
        compile_now(m, hash, key, vertex, src);
        return;
    }
    g_compiles_in_flight++;
    m->ahead = g_cache_replaying;
    push_job([m, hash, key, vertex, src = std::move(src)] {
        compile_now(m, hash, key, vertex, src);
        g_compiles_in_flight--;
    }, m, !g_cache_replaying, g_slow_pipelines.on());
}

static size_t g_modules_freed, g_modules_remade;

static bool ensure_module(Module* m) {
    if (m->module) return true;
    if (m->state.load(std::memory_order_acquire) != CS_READY) return false;
    std::vector<uint32_t> spirv;
    if (!spirv_cache_read(m->hash, spirv)) return false;
    VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    ci.codeSize = spirv.size() * 4;
    ci.pCode = spirv.data();
    VkResult made;
    {
        compile_journal::Scope journal(compile_journal::kModule, m->hash);
        made = vkCreateShaderModule(R.device, &ci, nullptr, &m->module);
    }
    if (made != VK_SUCCESS) {
        m->module = VK_NULL_HANDLE;
        return false;
    }
    g_modules_remade++;
    return true;
}

static void free_modules() {
    static double last = 0;
    const double now = now_ms();
    if (now - last < 5000 || g_compiles_in_flight != 0 || !g_deferred_modules.empty()) return;
    last = now;
    size_t n = 0;
    for (auto& [hash, m] : g_modules) {
        if (!m->module || m->state.load(std::memory_order_acquire) != CS_READY || !spirv_cache_known(m->hash)) continue;
        vkDestroyShaderModule(R.device, m->module, nullptr);
        m->module = VK_NULL_HANDLE;
        n++;
    }
    g_modules_freed += n;
    if (n >= 100) LOG("[gfx] %zu shader modules freed (their pipelines are made; %zu made again so far)", n, g_modules_remade);
}

// descriptor set layout from the decompiler's Vulkan binding assignment
static void create_set_layout(Shader* sh) {
    auto& rm = sh->dec->resourceMapping;
    LatteDecompilerShader* dec = sh->dec;
    VkShaderStageFlags stage = sh->vertex ? VK_SHADER_STAGE_VERTEX_BIT : VK_SHADER_STAGE_FRAGMENT_BIT;
    // uniform ranges: the uniform-variable block's size, and each block's declared array size (all
    // the shader can read)
    const uint32_t maxRange = R.props.limits.maxUniformBufferRange;
    uint32_t ubos = 0;
    sh->activeUboCount = 0;
    if (rm.uniformVarsBufferBindingPoint >= 0) {
        sh->varsRange = (std::max<uint32_t>(dec->uniform.uniformRangeSize, 16) + 15) & ~15u;
        sh->varsUsesAlu = dec->uniform.loc_uniformRegister >= 0 || !dec->list_remappedUniformEntries_register.empty();
        sh->varsHasTexRescale = !dec->uniform.list_ufTexRescale.empty();
        bool memoOk = dec->list_remappedUniformEntries_bufferGroups.size() <= 8;
        sh->varsBufCount = 0;
        if (memoOk) {
            for (const auto& g : dec->list_remappedUniformEntries_bufferGroups) {
                uint32_t end = 0;
                for (const auto& e : g.entries) end = std::max<uint32_t>(end, e.indexOffset + 16);
                sh->varsBufRegOff[sh->varsBufCount] = g.kcacheBankIdOffset / 4;
                sh->varsBufEnd[sh->varsBufCount] = end;
                sh->varsBufCount++;
            }
        }
        sh->varsMemoOk = memoOk;
        sh->varsRemapGroups.clear();
        sh->varsRemapGroups.reserve(dec->list_remappedUniformEntries_bufferGroups.size());
        for (const auto& g : dec->list_remappedUniformEntries_bufferGroups) {
            Shader::RemapGroup rg{};
            rg.regOff = (uint16_t)(g.kcacheBankIdOffset / 4);
            rg.slot = (uint8_t)(g.kcacheBankIdOffset / 28);
            uint32_t end = 0;
            for (const auto& e : g.entries) {
                end = std::max<uint32_t>(end, e.indexOffset + 16);
                if (!rg.runs.empty()) {
                    auto& prev = rg.runs.back();
                    if ((uint32_t)prev.dstOff + prev.bytes == (uint32_t)e.mappedIndexOffset &&
                        (uint32_t)prev.srcOff + prev.bytes == (uint32_t)e.indexOffset &&
                        prev.bytes <= 65500u) {
                        prev.bytes += 16;
                        continue;
                    }
                }
                rg.runs.push_back({(uint16_t)e.mappedIndexOffset, (uint16_t)e.indexOffset, 16});
            }
            rg.camEnd = (uint16_t)std::min<uint32_t>(end, 65535u);
            sh->varsRemapGroups.push_back(std::move(rg));
        }
        std::vector<uint8_t> cov(sh->varsRange / 4, 0);
        auto markCov = [&](int32_t byteOff, uint32_t bytes) {
            if (byteOff < 0) return;
            uint32_t s = (uint32_t)byteOff / 4, e = std::min<uint32_t>(((uint32_t)byteOff + bytes) / 4, (uint32_t)cov.size());
            for (uint32_t i = s; i < e; i++) cov[i] = 1;
        };
        if (dec->uniform.loc_alphaTestRef >= 0) markCov(dec->uniform.loc_alphaTestRef, 4);
        if (dec->uniform.loc_pointSize >= 0) markCov(dec->uniform.loc_pointSize, 4);
        if (dec->uniform.loc_remapped >= 0) {
            const int32_t base = dec->uniform.loc_remapped;
            for (const auto& e : dec->list_remappedUniformEntries_register) markCov(base + (int32_t)e.mappedIndexOffset, 16);
            for (const auto& g : dec->list_remappedUniformEntries_bufferGroups)
                for (const auto& e : g.entries) markCov(base + (int32_t)e.mappedIndexOffset, 16);
        }
        if (dec->uniform.loc_uniformRegister >= 0)
            markCov((int32_t)((uint32_t)dec->uniform.loc_uniformRegister & ~3u), dec->uniform.count_uniformRegister * 16);
        if (dec->uniform.loc_windowSpaceToClipSpaceTransform >= 0) markCov(dec->uniform.loc_windowSpaceToClipSpaceTransform, 8);
        if (dec->uniform.loc_fragCoordScale >= 0) markCov(dec->uniform.loc_fragCoordScale, 16);
        for (const auto& e : dec->uniform.list_ufTexRescale) markCov(e.uniformLocation, 8);
        sh->varsNeedZero = std::any_of(cov.begin(), cov.end(), [](uint8_t v) { return v == 0; });
        sh->activeUbos[sh->activeUboCount++] = {0xFF, (uint8_t)rm.uniformVarsBufferBindingPoint};
        ubos++;
    }
    for (int i = 0; i < LATTE_NUM_MAX_UNIFORM_BUFFERS; i++) {
        if (rm.uniformBuffersBindingPoint[i] < 0) continue;
        uint32_t size = 0x10000;
        for (auto& q : dec->list_quickBufferList)
            if (q.index == (uint32_t)i && q.size) size = q.size;
        sh->blockRange[i] = std::min<uint32_t>((size + 15) & ~15u, maxRange);
        sh->activeUbos[sh->activeUboCount++] = {(uint8_t)i, (uint8_t)rm.uniformBuffersBindingPoint[i]};
        ubos++;
    }
    std::sort(sh->activeUbos, sh->activeUbos + sh->activeUboCount,
              [](const Shader::ActiveUbo& a, const Shader::ActiveUbo& b) { return a.binding < b.binding; });
    // the limit counts both stages of a pipeline layout
    sh->dynamicUbos = ubos <= R.props.limits.maxDescriptorSetUniformBuffersDynamic / 2;
    const VkDescriptorType uboType = sh->dynamicUbos ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC : VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    for (sint32 i = 0; i < rm.getTextureCount(); i++)
        sh->bindings.push_back({(uint32_t)(rm.getTextureBaseBindingPoint() + i), VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, stage, nullptr});
    if (rm.uniformVarsBufferBindingPoint >= 0)
        sh->bindings.push_back({(uint32_t)rm.uniformVarsBufferBindingPoint, uboType, 1, stage, nullptr});
    for (int i = 0; i < LATTE_NUM_MAX_UNIFORM_BUFFERS; i++)
        if (rm.uniformBuffersBindingPoint[i] >= 0)
            sh->bindings.push_back({(uint32_t)rm.uniformBuffersBindingPoint[i], uboType, 1, stage, nullptr});
    // identical binding lists share a layout
    static std::unordered_map<uint64_t, VkDescriptorSetLayout> cache;
    uint64_t h = hash_bytes(sh->bindings.data(), sh->bindings.size() * sizeof(VkDescriptorSetLayoutBinding)) ^ stage;
    for (auto& b : sh->bindings) h = hash_bytes(&b.binding, 8, h);
    auto it = cache.find(h);
    if (it != cache.end()) {
        sh->dsl = it->second;
        return;
    }
    VkDescriptorSetLayoutCreateInfo ci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    ci.bindingCount = (uint32_t)sh->bindings.size();
    ci.pBindings = sh->bindings.data();
    VK_CHECK(vkCreateDescriptorSetLayout(R.device, &ci, nullptr, &sh->dsl));
    cache[h] = sh->dsl;
}

// registers that influence how a shader stage is translated (gathered, then hashed in one pass)
// The registers the shader key takes whole (stage_state_hash); shader_reg_relevant below derives
// from this table and the masked ones in stage_state_hash, so keep both in step.
static const struct { uint32_t first, count; } kKeyRegs[] = {
    {mmSQ_VTX_SEMANTIC_0, 32}, {mmSPI_VS_OUT_ID_0, 10}, {mmSPI_VS_OUT_CONFIG, 1}, {mmPA_CL_VS_OUT_CNTL, 1},
    {mmSPI_PS_IN_CONTROL_0, 2}, {mmSPI_PS_INPUT_CNTL_0, 32}, {REGADDR::SQ_CONFIG, 1}, {mmCB_SHADER_MASK, 1},
    {mmCB_SHADER_CONTROL, 1}, {mmDB_SHADER_CONTROL, 1}, {mmSPI_INPUT_Z, 1}, {REGADDR::SX_ALPHA_TEST_CONTROL, 1},
    {REGADDR::PA_CL_VTE_CNTL, 1}, {REGADDR::PA_CL_CLIP_CNTL, 1}, {REGADDR::CB_COLOR_CONTROL, 1}, {REGADDR::CB_TARGET_MASK, 1},
    {mmCB_COLOR0_INFO, 8}};

static uint32_t stage_state_words(const uint32_t* regs, uint32_t texBase, uint32_t* buf) {
    uint32_t n = 0;
    for (auto& k : kKeyRegs) {
        memcpy(&buf[n], &regs[k.first], k.count * 4);
        n += k.count;
    }
    uint32_t cbBase[8];
    for (int i = 0; i < 8; i++) {
        cbBase[i] = regs[mmCB_COLOR0_BASE + i] & ~0xFFu;
        buf[n++] = cbBase[i] != 0;
    }
    buf[n++] = regs[REGADDR::DB_DEPTH_CONTROL] & 0x83;
    // texture types and formats
    for (int t = 0; t < 18; t++) {
        const uint32_t* w = &regs[texBase + t * 7];
        buf[n++] = ((w[0] & 7) << 10) | (w[4] & 0x3FF);
        buf[n++] = w[1] & 0xFC000000;
        uint32_t fb = 0, base = w[2] << 8;
        if (base)
            for (int i = 0; i < 8; i++)
                if (base == cbBase[i]) fb = 1 + i;
        buf[n++] = fb;
    }
    // depth-compare samplers
    for (int i = 0; i < 18 * 3; i++) buf[n++] = regs[REGADDR::SQ_TEX_SAMPLER_WORD0_0 + i * 3] & 0xF8000000;
    return n;
}
static uint64_t state_digest_mul(const uint32_t* buf, uint32_t n, uint64_t h, uint32_t texBase) {
    uint64_t a = h ^ 0x243F6A8885A308D3ull, b = texBase ^ 0x13198A2E03707344ull, c = 0xA4093822299F31D0ull, d = 0x082EFA98EC4E6C89ull;
    uint32_t i = 0;
    for (; i + 8 <= n; i += 8) {
        uint64_t w[4];
        memcpy(w, &buf[i], 32);
        a = (a ^ w[0]) * 0xFF51AFD7ED558CCDull; a ^= a >> 32;
        b = (b ^ w[1]) * 0xC4CEB9FE1A85EC53ull; b ^= b >> 32;
        c = (c ^ w[2]) * 0x9E3779B97F4A7C15ull; c ^= c >> 32;
        d = (d ^ w[3]) * 0xD6E8FEB86659FD93ull; d ^= d >> 32;
    }
    for (; i < n; i++) a = (a ^ buf[i]) * 0x100000001B3ull;
    uint64_t digest = (a ^ (b << 21 | b >> 43)) * 0x9E3779B97F4A7C15ull ^ (c ^ (d << 42 | d >> 22)) * 0xFF51AFD7ED558CCDull ^ n;
    return digest ^ digest >> 31;
}
#ifdef HAS_CRC32
// the same with the CRC32 instructions (four lanes, 128 bits folded to 64): about a third of the
// multiply chain's time (the digest only finds the memo entry; it is never stored anywhere)
__attribute__((target("crc"))) static uint64_t state_digest_crc(const uint32_t* buf, uint32_t n, uint64_t h, uint32_t texBase) {
    uint32_t a = (uint32_t)h, b = (uint32_t)(h >> 32), c = texBase, d = 0x9E3779B9u ^ n;
    uint32_t i = 0;
    for (; i + 8 <= n; i += 8) {
        uint64_t w[4];
        memcpy(w, &buf[i], 32);
        a = __crc32cd(a, w[0]);
        b = __crc32cd(b, w[1]);
        c = __crc32cd(c, w[2]);
        d = __crc32cd(d, w[3]);
    }
    for (; i < n; i++) a = __crc32cw(a, buf[i]);
    uint64_t lo = (uint64_t)a << 32 | b, hi = (uint64_t)c << 32 | d;
    uint64_t digest = lo * 0x9E3779B97F4A7C15ull ^ (hi << 29 | hi >> 35) * 0xFF51AFD7ED558CCDull;
    return digest ^ digest >> 31;
}
static const bool g_has_crc = HAS_CRC32 != 0;
#endif
static uint64_t stage_state_hash(const uint32_t* regs, uint64_t h, uint32_t texBase) {
    uint32_t buf[400];
    const uint32_t n = stage_state_words(regs, texBase, buf);
#ifdef HAS_CRC32
    const uint64_t digest = g_has_crc ? state_digest_crc(buf, n, h, texBase) : state_digest_mul(buf, n, h, texBase);
#else
    const uint64_t digest = state_digest_mul(buf, n, h, texBase);
#endif
    struct Memo { uint64_t h; uint32_t texBase; uint64_t key; };
    static FlatTable<Memo> memo;
    static size_t entries = 0;
    if (Memo* m = memo.find(digest); m && m->h == h && m->texBase == texBase) return m->key;
    if (entries >= 65536) {
        memo.clear();
        entries = 0;
    }
    uint64_t key = hash_bytes(buf, n * 4, h);
    memo[digest] = Memo{h, texBase, key};
    entries++;
    return key;
}

// Does a register change alter the shader key? gx2_core.cpp counts only those in g_shader_state_gen
// (plugged in below). The programs' addresses aren't counted: get_shader compares them itself.
extern "C" bool (*g_shader_reg_filter)(uint32_t reg, uint32_t oldv, uint32_t newv);
// (filled at load: a function-local static's guard is checked on every call)
static uint8_t g_whole_key_reg[0x10000];  // (bytes: no bit extraction per call)
static const bool g_whole_key_reg_filled = [] {
    for (auto& k : kKeyRegs)
        for (uint32_t i = 0; i < k.count; i++) g_whole_key_reg[k.first + i] = 1;
    return true;
}();
static bool shader_reg_relevant(uint32_t reg, uint32_t oldv, uint32_t newv) {
    const uint8_t* whole = g_whole_key_reg;
    constexpr size_t kWhole = sizeof g_whole_key_reg;
    if (reg < kWhole && whole[reg]) return true;
    const uint32_t* regs = gx2::regs();
    auto isColorBuffer = [&](uint32_t base) {
        if (!base) return false;
        for (int i = 0; i < 8; i++)
            if ((regs[mmCB_COLOR0_BASE + i] & ~0xFFu) == base) return true;
        return false;
    };
    uint32_t d = oldv ^ newv;
    for (uint32_t tb : {(uint32_t)REGADDR::SQ_TEX_RESOURCE_WORD0_N_PS, (uint32_t)REGADDR::SQ_TEX_RESOURCE_WORD0_N_VS,
                        (uint32_t)REGADDR::SQ_TEX_RESOURCE_WORD0_N_GS}) {
        if (reg < tb || reg >= tb + 18 * 7) continue;
        switch ((reg - tb) % 7) {
        case 0: return (d & 7) != 0;
        case 1: return (d & 0xFC000000) != 0;
        case 2: return isColorBuffer(oldv << 8) || isColorBuffer(newv << 8);  // a texture is (no longer) a color buffer
        case 4: return (d & 0x3FF) != 0;
        default: return false;
        }
    }
    const uint32_t sb = REGADDR::SQ_TEX_SAMPLER_WORD0_0;
    if (reg >= sb && reg < sb + 18 * 3 * 3) return (reg - sb) % 3 == 0 && (d & 0xF8000000) != 0;
    if (reg >= mmCB_COLOR0_BASE && reg < mmCB_COLOR0_BASE + 8) {
        // the key holds whether a color buffer is set, and which textures are color buffers
        if (((oldv & ~0xFFu) != 0) != ((newv & ~0xFFu) != 0)) return true;
        for (uint32_t tb : {(uint32_t)REGADDR::SQ_TEX_RESOURCE_WORD0_N_PS, (uint32_t)REGADDR::SQ_TEX_RESOURCE_WORD0_N_VS})
            for (int t = 0; t < 18; t++) {
                uint32_t base = regs[tb + t * 7 + 2] << 8;
                if (base && (base == (oldv & ~0xFFu) || base == (newv & ~0xFFu))) return true;
            }
        return false;
    }
    if (reg == REGADDR::DB_DEPTH_CONTROL) return (d & 0x83) != 0;
    return false;
}
// the registers shader_reg_relevant looks at: always (the whole ones), or depending on the change
extern "C" const uint8_t* g_shader_reg_kind;
static const uint8_t* shader_reg_kinds() {
    static uint8_t kind[0x10000];
    for (auto& k : kKeyRegs)
        for (uint32_t i = 0; i < k.count; i++) kind[k.first + i] = kShaderRegAlways;
    auto check = [](uint32_t first, uint32_t count) {
        for (uint32_t r = first; r < first + count; r++)
            if (kind[r] == kShaderRegNever) kind[r] = kShaderRegCheck;
    };
    for (uint32_t tb : {(uint32_t)REGADDR::SQ_TEX_RESOURCE_WORD0_N_PS, (uint32_t)REGADDR::SQ_TEX_RESOURCE_WORD0_N_VS,
                        (uint32_t)REGADDR::SQ_TEX_RESOURCE_WORD0_N_GS})
        check(tb, 18 * 7);
    check(REGADDR::SQ_TEX_SAMPLER_WORD0_0, 18 * 3 * 3);
    check(mmCB_COLOR0_BASE, 8);
    check(REGADDR::DB_DEPTH_CONTROL, 1);
    return kind;
}
static bool g_reg_filter_set = (g_shader_reg_filter = &shader_reg_relevant, g_shader_reg_kind = shader_reg_kinds(), true);

extern "C" void (*g_shader_regs_changed)(uint32_t first, uint32_t n);
extern "C" uint64_t g_shader_bulk_gen;
namespace kd {
constexpr uint32_t kTexSlots = 18 * 3;  // per stage: per texture unit (w0 & 7 | w4 & 0x300), w1 & 0x3F00000, color buffer index
struct Digest {
    uint64_t bulk = 0;                   // g_shader_bulk_gen it was built at (0: never)
    uint64_t common = 0, tex[2] = {};    // tex: 0 vertex, 1 pixel
    uint32_t keyVal[0x100] = {};         // values of the kKeyRegs words (by their order)
    uint32_t cbVal[8] = {}, depthVal = 0, samplerVal[54] = {}, texVal[2][kTexSlots] = {};
};
Digest g;
uint16_t g_key_slot[0x10000];  // kKeyRegs word -> its index + 1
const bool g_key_slots = [] {
    uint32_t n = 0;
    for (auto& k : kKeyRegs)
        for (uint32_t i = 0; i < k.count; i++) g_key_slot[k.first + i] = (uint16_t)++n;
    return true;
}();
inline uint64_t term(uint32_t slot, uint32_t v) {
    uint64_t x = ((uint64_t)slot << 32 | v) ^ 0x2545F4914F6CDD1Dull;
    x *= 0x9E3779B97F4A7C15ull;
    x ^= x >> 31;
    x *= 0xBF58476D1CE4E5B9ull;
    return x ^ (x >> 29);
}
inline void set(uint64_t& sum, uint32_t& stored, uint32_t slot, uint32_t v) {
    if (v == stored) return;
    sum += term(slot, v) - term(slot, stored);
    stored = v;
}
inline uint32_t tex_base_reg(int stage) {
    return stage ? REGADDR::SQ_TEX_RESOURCE_WORD0_N_PS : REGADDR::SQ_TEX_RESOURCE_WORD0_N_VS;
}
// the color buffer a texture is (stage_state_words' fb: the last matching one + 1, 0 for none)
inline uint32_t fb_index(const uint32_t* regs, uint32_t word2) {
    uint32_t fb = 0, base = word2 << 8;
    if (base)
        for (int i = 0; i < 8; i++)
            if (base == (regs[mmCB_COLOR0_BASE + i] & ~0xFFu)) fb = 1 + i;
    return fb;
}
void update_unit(const uint32_t* regs, int stage, uint32_t t) {
    const uint32_t* w = &regs[tex_base_reg(stage) + t * 7];
    const uint32_t slot = 0x20000 + stage * 0x100 + t * 3;
    set(g.tex[stage], g.texVal[stage][t * 3 + 0], slot + 0, ((w[0] & 7) << 10) | (w[4] & 0x3FF));
    set(g.tex[stage], g.texVal[stage][t * 3 + 1], slot + 1, w[1] & 0xFC000000);
    set(g.tex[stage], g.texVal[stage][t * 3 + 2], slot + 2, fb_index(regs, w[2]));
}
void update_reg(const uint32_t* regs, uint32_t r) {
    if (uint16_t k = g_key_slot[r]) {
        set(g.common, g.keyVal[k - 1], r, regs[r]);
        return;
    }
    if (r >= mmCB_COLOR0_BASE && r < mmCB_COLOR0_BASE + 8) {  // its flag, and which textures are color buffers
        set(g.common, g.cbVal[r - mmCB_COLOR0_BASE], 0x10000 + (r - mmCB_COLOR0_BASE), (regs[r] & ~0xFFu) != 0);
        for (int stage = 0; stage < 2; stage++)
            for (uint32_t t = 0; t < 18; t++) update_unit(regs, stage, t);
        return;
    }
    if (r == REGADDR::DB_DEPTH_CONTROL) {
        set(g.common, g.depthVal, 0x10010, regs[r] & 0x83);
        return;
    }
    const uint32_t sb = REGADDR::SQ_TEX_SAMPLER_WORD0_0;
    if (r >= sb && r < sb + 54 * 3) {
        if ((r - sb) % 3 == 0) set(g.common, g.samplerVal[(r - sb) / 3], r, regs[r] & 0xF8000000);
        return;
    }
    for (int stage = 0; stage < 2; stage++) {
        const uint32_t tb = tex_base_reg(stage);
        if (r >= tb && r < tb + 18 * 7) {
            uint32_t k = (r - tb) % 7;
            if (k == 0 || k == 1 || k == 2 || k == 4) update_unit(regs, stage, (r - tb) / 7);
            return;
        }
    }
}
void rebuild(const uint32_t* regs) {
    g = Digest{};
    // every slot starts at value 0 with its term counted, then moves to the register's value
    auto zero = [](uint64_t& sum, uint32_t slot) { sum += term(slot, 0); };
    uint32_t n = 0;
    for (auto& k : kKeyRegs)
        for (uint32_t i = 0; i < k.count; i++, n++) {
            zero(g.common, k.first + i);
            set(g.common, g.keyVal[n], k.first + i, regs[k.first + i]);
        }
    for (int i = 0; i < 8; i++) {
        zero(g.common, 0x10000 + i);
        set(g.common, g.cbVal[i], 0x10000 + i, (regs[mmCB_COLOR0_BASE + i] & ~0xFFu) != 0);
    }
    zero(g.common, 0x10010);
    set(g.common, g.depthVal, 0x10010, regs[REGADDR::DB_DEPTH_CONTROL] & 0x83);
    const uint32_t sb = REGADDR::SQ_TEX_SAMPLER_WORD0_0;
    for (uint32_t i = 0; i < 54; i++) {
        zero(g.common, sb + i * 3);
        set(g.common, g.samplerVal[i], sb + i * 3, regs[sb + i * 3] & 0xF8000000);
    }
    for (int stage = 0; stage < 2; stage++)
        for (uint32_t t = 0; t < 18; t++) {
            for (uint32_t p = 0; p < 3; p++) zero(g.tex[stage], 0x20000 + stage * 0x100 + t * 3 + p);
            update_unit(regs, stage, t);
        }
    g.bulk = g_shader_bulk_gen;
}
void regs_changed(uint32_t first, uint32_t n) {
    if (g.bulk != g_shader_bulk_gen) return;
    const uint32_t* regs = gx2::regs();
    const uint32_t sb = REGADDR::SQ_TEX_SAMPLER_WORD0_0;
    const uint32_t tbVs = REGADDR::SQ_TEX_RESOURCE_WORD0_N_VS;
    const uint32_t tbPs = REGADDR::SQ_TEX_RESOURCE_WORD0_N_PS;
    uint32_t texDirty[2] = {0, 0};
    bool cbDirty = false;
    for (uint32_t r = first, end = first + n; r < end; r++) {
        if (g_shader_reg_kind[r] == kShaderRegNever) continue;
        if (uint16_t k = g_key_slot[r]) {
            set(g.common, g.keyVal[k - 1], r, regs[r]);
            continue;
        }
        if (r >= mmCB_COLOR0_BASE && r < mmCB_COLOR0_BASE + 8) {
            set(g.common, g.cbVal[r - mmCB_COLOR0_BASE], 0x10000 + (r - mmCB_COLOR0_BASE), (regs[r] & ~0xFFu) != 0);
            cbDirty = true;
            continue;
        }
        if (r == REGADDR::DB_DEPTH_CONTROL) {
            set(g.common, g.depthVal, 0x10010, regs[r] & 0x83);
            continue;
        }
        if (r >= sb && r < sb + 54 * 3) {
            if ((r - sb) % 3 == 0) set(g.common, g.samplerVal[(r - sb) / 3], r, regs[r] & 0xF8000000);
            continue;
        }
        if (r >= tbVs && r < tbVs + 18 * 7) {
            uint32_t k = (r - tbVs) % 7;
            if (k == 0 || k == 1 || k == 2 || k == 4) texDirty[0] |= 1u << ((r - tbVs) / 7);
            continue;
        }
        if (r >= tbPs && r < tbPs + 18 * 7) {
            uint32_t k = (r - tbPs) % 7;
            if (k == 0 || k == 1 || k == 2 || k == 4) texDirty[1] |= 1u << ((r - tbPs) / 7);
            continue;
        }
    }
    if (cbDirty) {
        for (int stage = 0; stage < 2; stage++)
            for (uint32_t t = 0; t < 18; t++) update_unit(regs, stage, t);
    } else {
        for (int stage = 0; stage < 2; stage++) {
            for (uint32_t m = texDirty[stage]; m; m &= m - 1)
                update_unit(regs, stage, (uint32_t)std::countr_zero(m));
        }
    }
}
const bool g_hooked = (g_shader_regs_changed = &regs_changed, true);
// the digest of a stage's state (current registers)
uint64_t stage_digest(bool vertex) {
    const uint32_t* regs = gx2::regs();
    if (g.bulk != g_shader_bulk_gen) rebuild(regs);
    uint64_t d = g.common * 0x9E3779B97F4A7C15ull + g.tex[vertex ? 0 : 1];
    return d ^ (vertex ? 0x5653ull : 0x5053ull);
}
}  // namespace kd

// A pixel shader translated for the draw's vertex shader: the semantic ids that vertex shader
// exports (its output parameters through SPI_VS_OUT_ID) and the PS inputs none of them feeds. Those
// inputs are constants in the translation, the GPU's default value for them (SPI_PS_INPUT_CNTL
// DEFAULT_VAL; LatteDecompilerOptions::linkPSInputsToVS) instead of inputs no output writes, whose
// values are undefined and which some drivers refuse (original project 73c5a3d).
struct PsLink {
    bool linked = false;
    std::bitset<256> exports;
    uint32_t unfed = 0;  // bit f: PS input f has no vertex shader output
    uint64_t key = 0;    // unfed inputs and their DEFAULT_VAL, for the shader key
    uint32_t vsMask = 0; // the vertex shader's output parameters (recorded with the shader)
};
// mask: the vertex shader's outputParameterMask
static PsLink ps_link_mask(const uint32_t* regs, uint32_t mask) {
    PsLink link;
    link.linked = true;
    link.vsMask = mask;
    for (uint32_t i = 0; i < 32; ++i)
        if (mask & (1u << i)) link.exports.set((regs[mmSPI_VS_OUT_ID_0 + i / 4] >> (8 * (i % 4))) & 0xFF);
    const uint32_t control0 = regs[mmSPI_PS_IN_CONTROL_0];
    const uint32_t inputs = std::min<uint32_t>(control0 & 0x3F, GPU7_PS_MAX_INPUTS);
    const uint32_t position = (control0 >> 8) & 1 ? (control0 >> 10) & 0x1F : 0xFFFFFFFFu;
    uint32_t words[1 + GPU7_PS_MAX_INPUTS];
    uint32_t n = 1;
    for (uint32_t f = 0; f < inputs; ++f)
        if (f != position && !link.exports.test(regs[mmSPI_PS_INPUT_CNTL_0 + f] & 0xFF)) {
            link.unfed |= 1u << f;
            words[n++] = (regs[mmSPI_PS_INPUT_CNTL_0 + f] >> 8) & 3;
        }
    words[0] = link.unfed;
    link.key = link.unfed ? hash_bytes(words, n * 4, 0x5053'4C49'4E4Bull) : 0;
    return link;
}
static PsLink ps_link(const uint32_t* regs, const Shader* vs) {
    if (!vs || !vs->dec) return PsLink{};
    return ps_link_mask(regs, vs->dec->outputParameterMask);
}

static LatteDecompilerOptions translate_options() {
    LatteDecompilerOptions opt;
    opt.strictMul = true;
    opt.finiteColorOutputs = true;
    opt.fastShaders = fast_shaders();
    swaps_bytes();
    return opt;
}

constexpr uint64_t kAnyInputs = 0x414E59494E505554ull;
static Shader* get_shader_uncached(const uint32_t* regs, bool vertex, LatteFetchShader* fs, uint64_t fsKey,
                                   const PsLink& link = PsLink{}, bool anyInputs = false);

static bool fixed_point_textures_hold(const uint32_t* regs, const Shader* ps) {
    for (uint32_t units = ps->dec->fixedPointTextures; units; units &= units - 1)
        if (!LatteDecompiler_isFixedPointTexture(&regs[REGADDR::SQ_TEX_RESOURCE_WORD0_N_PS + std::countr_zero(units) * 7])) return false;
    return true;
}

static bool finite_float_textures_hold(const uint32_t* regs, const Shader* ps) {
    struct FiniteMemo {
        uint32_t addr = 0, w = 0, h = 0;
        uint64_t writeSeq = ~0ull;
        size_t surfaces = 0;
        Surface* best = nullptr;
    };
    static FiniteMemo memo[8];
    const uint64_t curWs = write_seq();
    const size_t curSurf = R.surfaces.size();
    for (uint32_t units = ps->dec->finiteFloatTextures; units; units &= units - 1) {
        const uint32_t* tw = &regs[REGADDR::SQ_TEX_RESOURCE_WORD0_N_PS + std::countr_zero(units) * 7];
        if (LatteDecompiler_isFixedPointTexture(tw)) continue;
        if (!LatteDecompiler_isFiniteFloatTexture(tw)) return false;
        const uint32_t addr = tw[2] << 8;
        if (!addr) return false;
        const uint32_t w = ((tw[0] >> 19) & 0x1FFF) + 1;
        const uint32_t h = (tw[1] & 0x1FFF) + 1;
        FiniteMemo& m = memo[(addr >> 8) & 7u];
        if (m.addr == addr && m.w == w && m.h == h && m.writeSeq == curWs && m.surfaces == curSurf) {
            if (!m.best || m.best->evicted || !m.best->knownFinite) return false;
            continue;
        }
        Surface* best = nullptr;
        auto range = R.surfaces.equal_range(addr);
        for (auto it = range.first; it != range.second; ++it) {
            Surface* o = it->second.get();
            if (!o->gpuWritten || o->isDepth || o->width != w || o->height != h) continue;
            if (!best || o->writeSeq > best->writeSeq) best = o;
        }
        m = {addr, w, h, curWs, curSurf, best};
        if (!best || !best->knownFinite) return false;
    }
    return true;
}

constexpr uint32_t kCheckedUniformEndBits = std::bit_cast<uint32_t>(LatteDecompilerShader::kCheckedUniformEnd);
static bool checked_uniforms_hold(const LatteDecompilerShader* dec, const uint32_t* regs) {
    if (dec->checkedUniforms.empty()) return true;
    const std::vector<uint32_t>& masks = dec->checkedUniforms;
    uint32_t over = 0;
    auto test = [&](uint32_t to, const void* from) {
        for (size_t c = 0, at = to / 4; c < 4 && at < masks.size(); c++, at++) {
            uint32_t v;
            memcpy(&v, (const uint8_t*)from + c * 4, 4);
            over |= (v & masks[at]) > kCheckedUniformEndBits;
        }
    };
    for (auto& e : dec->list_remappedUniformEntries_register) test(e.mappedIndexOffset, &regs[mmSQ_ALU_CONSTANT0_0 + e.indexOffset / 4]);
    for (auto& g : dec->list_remappedUniformEntries_bufferGroups) {
        const uint32_t addr = regs[mmSQ_PS_UNIFORM_BLOCK_START + g.kcacheBankIdOffset / 4];
        if (!addr) continue;
        for (auto& e : g.entries) test(e.mappedIndexOffset, mem::ptr(addr) + e.indexOffset);
    }
    return !over;
}

static bool inputs_hold(const uint32_t* regs, const Shader* vs, const Shader* ps) {
    return !(vs && vs->fromPack) && fixed_point_textures_hold(regs, ps) && finite_float_textures_hold(regs, ps) &&
           checked_uniforms_hold(ps->dec, regs);
}

static const bool g_use_key_digest = !getenv("PAINTSPLASH_KEY_DIGEST") || atoi(getenv("PAINTSPLASH_KEY_DIGEST")) != 0;
// vs: for a pixel shader, the draw's vertex shader (its inputs are linked to that one's outputs)
static Shader* get_shader(const uint32_t* regs, bool vertex, LatteFetchShader* fs, uint64_t fsKey, const Shader* vs = nullptr) {
    const uint32_t start = vertex ? mmSQ_PGM_START_VS : mmSQ_PGM_START_PS;
    const uint32_t addr = regs[start], size = regs[start + 1];
    if (regs != gx2::regs()) return get_shader_uncached(regs, vertex, fs, fsKey, vertex ? PsLink{} : ps_link(regs, vs));
    const bool fast = fast_shaders();
    // nothing shader-relevant changed since the previous draw: same shader
    struct Last { uint64_t gen = 0, frame = ~0ull, fsKey = 0; uint32_t addr = 0, size = 0; const Shader* vs = nullptr; Shader* s = nullptr; bool fast = false; };
    static Last last[2];
    Last& L = last[vertex ? 0 : 1];
    if (L.gen == g_shader_state_gen && L.frame == R.frame && L.fast == fast && L.addr == addr && L.size == size && (!vertex || L.fsKey == fsKey) &&
        (vertex || L.vs == vs))
        return L.s;
    // a state seen before (by its digest, kd above) with this program: its shader without the gather.
    // In a later frame the program's hash (program_hash: per frame, as the shader key takes it) must
    // still be the one it had, so a program rewritten in place is translated again as before.
    struct DigestHit { Shader* s; uint64_t prog; uint64_t frame; };
    struct DigestMemo { FlatTable<DigestHit> m; size_t entries = 0; };
    static DigestMemo dmemo[2];
    const bool useDigest = g_use_key_digest;
    DigestMemo& D = dmemo[vertex ? 0 : 1];
    uint64_t dk = 0;
    if (useDigest) {
        dk = kd::stage_digest(vertex);
        if (fast) dk ^= 0x4641535453484452ull;
        dk = FlatTable<DigestHit>::mix(dk ^ ((uint64_t)addr << 32 | size)) ^
             (vertex ? fsKey * 0xC2B2AE3D27D4EB4Full : (uint64_t)(uintptr_t)vs * 0x165667B19E3779F9ull);
        if (DigestHit* hit = D.m.find(dk)) {
            if (hit->frame != R.frame && (!addr || !size || program_hash(addr << 8, size << 3) != hit->prog)) {
                hit = nullptr;
            } else {
                hit->frame = R.frame;
                L = Last{g_shader_state_gen, R.frame, fsKey, addr, size, vs, hit->s, fast};
                return hit->s;
            }
        }
    }
    // the same state with another program (the game switches between a few): remembered per program
    struct Memo { uint64_t gen = 0, frame = ~0ull; bool fast = false; FlatTable<Shader*> m; };
    static Memo memo[2];
    Memo& M = memo[vertex ? 0 : 1];
    if (M.gen != g_shader_state_gen || M.frame != R.frame || M.fast != fast) {
        M.m.clear();
        M.gen = g_shader_state_gen;
        M.frame = R.frame;
        M.fast = fast;
    }
    uint64_t mk = ((uint64_t)addr << 32 | size) ^ (vertex ? fsKey * 0x9E3779B97F4A7C15ull : (uint64_t)(uintptr_t)vs * 0xC2B2AE3D27D4EB4Full);
    Shader** it = M.m.find(mk);
    Shader* s = it ? *it
                   : (M.m[mk] = get_shader_uncached(regs, vertex, fs, fsKey, vertex ? PsLink{} : ps_link(regs, vs)));
    L = Last{g_shader_state_gen, R.frame, fsKey, addr, size, vs, s, fast};
    if (dk && s && addr && size) {
        if (D.entries >= 16384) {  // (states and programs of other places: start over)
            D.m.clear();
            D.entries = 0;
        }
        DigestHit& h = D.m[dk];
        if (!h.s) D.entries++;
        h = DigestHit{s, program_hash(addr << 8, size << 3), R.frame};
    }
    return s;
}

static void cache_record_shader(const uint32_t* regs, bool vertex, const PsLink& link, bool anyInputs);
static bool g_defer_compiles = false;

static void compile_deferred(Shader* s) {
    if (s && s->mod) start_module(s->mod);
    if (s && s->clampMod) start_module(s->clampMod);
}

// the shader key of a state; base gets the program's part (the decompiler's shader id). 0: no program
static uint64_t shader_key(const uint32_t* regs, bool vertex, uint64_t fsKey, const PsLink& link, uint64_t* base = nullptr) {
    uint32_t addr = regs[vertex ? mmSQ_PGM_START_VS : mmSQ_PGM_START_PS] << 8;
    uint32_t size = regs[(vertex ? mmSQ_PGM_START_VS : mmSQ_PGM_START_PS) + 1] << 3;
    if (!addr || !size) return 0;
    uint64_t key = program_hash(addr, size) ^ (vertex ? 0x1111 : 0x2222);
    if (base) *base = key;
    key = stage_state_hash(regs, key, vertex ? REGADDR::SQ_TEX_RESOURCE_WORD0_N_VS : REGADDR::SQ_TEX_RESOURCE_WORD0_N_PS);
    if (vertex) key ^= fsKey * 31;
    else key ^= link.key * 37;  // 0 when every input is fed: the same translation as unlinked
    return key;
}

// Shader variants the game used this session (not the cache's replays): the
// cache keeps the records of those used in its last few sessions (shader_use_save, cache_load)
static std::vector<uint64_t> g_used_keys;
static inline void mark_used(Shader* s) {
    if (s->used || g_cache_replaying) return;
    s->used = true;
    g_used_keys.push_back(s->key);
}

// Mod packs' shader replacements (packs.h): Cemu names a pixel shader by a hash of its program plus
// the PS input table's key (LatteShader.cpp, LatteSHRC_UpdatePSBaseHash) and an aux hash of the state
// it was translated for (LatteSHRC_CalcPSAuxHash: CB_SHADER_MASK, alpha test, texture dimensions). A
// pack's GLSL for those hashes stands in for the translation.
static void use_pack_shader(Shader* s, uint64_t base, uint64_t aux, char type, uint32_t addr) {
    static const bool log = getenv("PAINTSPLASH_SHADER_HASH_LOG") != nullptr;
    if (log) LOG("[gfx] %s shader %08X: %016llx_%016llx_%cs", type == 'v' ? "vertex" : "pixel", addr, (unsigned long long)base,
                 (unsigned long long)aux, type);
    const std::string* src = packs::custom_shader(base, aux, type);
    if (!src) return;
    s->fromPack = true;
    delete s->dec->strBuf_shaderSource;
    s->dec->strBuf_shaderSource = new StringBuf((uint32)src->size() + 16);
    s->dec->strBuf_shaderSource->add(*src);
}

// Cemu's program hash (_calcShaderHashGeneric): the words as Cemu reads them (host order)
static uint64_t cemu_program_hash(uint32_t addr, uint32_t size) {
    uint64_t h1 = 0, h2 = 0;
    const uint32_t* code = (const uint32_t*)mem::ptr(addr);
    for (uint32_t i = 0; i < size / 4; i++) {
        uint32_t t = code[i];
        h1 += t;
        h2 ^= t;
        h1 = (h1 << 3) | (h1 >> 61);
        h2 = (h2 >> 7) | (h2 << 57);
    }
    return h1 + h2;
}

static std::vector<Shader::SplitAttr> split_attrs_for(LatteFetchShader* fs, const LatteDecompilerShader* dec) {
    std::vector<Shader::SplitAttr> out;
    if (!fs || !dec || !vertex_format_split_mask()) return out;
    int32_t tail = -1;
    for (int32_t loc : dec->resourceMapping.attributeMapping)
        if (loc > tail) tail = loc;
    if (tail < 0) return out;
    uint32_t next = (uint32_t)tail + 1;
    for (auto& g : fs->bufferGroups)
        for (sint32 j = 0; j < g.attribCount; j++) {
            auto& a = g.attrib[j];
            const int32_t loc = dec->resourceMapping.attributeMapping[a.semanticId];
            if (loc < 0) continue;
            if (vertex_format_splits(vertex_format_raw((uint32_t)a.format)))
                out.push_back({(uint32_t)a.semanticId, loc, next++});
        }
    return out;
}

static bool spare_bones(StringBuf*& source, const LatteFetchShader* fs) {
    if (std::none_of(fs->bufferGroups.begin(), fs->bufferGroups.end(), [](auto& g) { return g.wide; })) return false;
    std::string src = source->c_str();
    auto count = [&](const std::string& what) {
        size_t n = 0;
        for (size_t at = 0; (at = src.find(what, at)) != std::string::npos; at += what.size()) n++;
        return n;
    };
    size_t groups = 0;
    for (auto& g : fs->bufferGroups)
        if (g.wide)
            for (int i = 0; i < g.attribCount; i++) {
                if (g.attrib[i].offset < g.wide->stride) continue;
                size_t at = src.find("attrDataSem" + std::to_string(g.attrib[i].semanticId) + ".xyzw");
                if (at == std::string::npos || (at = src.find("\nR", at)) == std::string::npos) return false;
                if (count(src.substr(at + 1, src.find(' ', at + 1) - at - 1) + ".w") != 1) return false;
                groups++;
            }
    const std::string five = "(0x5 > R";
    if (groups != 2 || count(five) != 1) return false;
    src.replace(src.find(five), five.size(), "(0x8 > R");
    delete source;
    source = new StringBuf((uint32)src.size() + 16);
    source->add(src);
    return true;
}

// a vertex shader (LatteSHRC_UpdateVSBaseHash, LatteSHRC_CalcVSAuxHash): the program, the fetch shader,
// the PS input table, PA_CL_VTE_CNTL, rects / points, stream out, the clip space; aux: stream-out
// strides and integer-format textures
static void pack_vertex_shader(Shader* s, const uint32_t* regs, uint32_t addr, uint32_t size, LatteFetchShader* fs) {
    if (!fs) return;
    uint64_t base = cemu_program_hash(addr, size) + fs->key + LatteSHRC_GetPSInputTable()->key;  // (no geometry shaders)
    base += regs[REGADDR::PA_CL_VTE_CNTL] ^ 0x43F;
    const uint32_t prim = regs[REGADDR::VGT_PRIMITIVE_TYPE];
    if (prim == 0x11) base += 13;       // rects
    else if (prim == 0x01) base += 71;  // points
    base += regs[mmVGT_STRMOUT_EN] ? 21 : 0;
    if ((regs[REGADDR::PA_CL_CLIP_CNTL] >> 19) & 1) base += 0x1537;  // DX_CLIP_SPACE_DEF (halfZ)
    uint64_t aux = 0, auxTex = 0;
    if (s->dec->hasStreamoutBufferWrite)
        for (uint32_t i = 0; i < LATTE_NUM_STREAMOUT_BUFFER; i++) {
            if (!s->dec->streamoutBufferWriteMask[i]) continue;
            aux = (aux << 7) | (aux >> 57);
            aux += regs[mmVGT_STRMOUT_VTX_STRIDE_0 + i * 4];
        }
    for (uint8_t i = 0; i < s->dec->textureUnitListCount; i++) {
        const uint32_t word4 = regs[REGADDR::SQ_TEX_RESOURCE_WORD0_N_VS + s->dec->textureUnitList[i] * 7 + 4];
        if ((word4 & 0x300) == 0x100) {  // integer format
            auxTex = (auxTex << 7) | (auxTex >> 57);
            auxTex += 0x333;
        }
    }
    static const bool log = getenv("PAINTSPLASH_SHADER_HASH_LOG") != nullptr;
    if (log)
        LOG("[gfx] vertex shader %08X parts: prog %016llx fs %016llx psin %016llx vte %08X prim %X strmout %X clip %08X",
            addr, (unsigned long long)cemu_program_hash(addr, size), (unsigned long long)fs->key,
            (unsigned long long)LatteSHRC_GetPSInputTable()->key, regs[REGADDR::PA_CL_VTE_CNTL], prim, regs[mmVGT_STRMOUT_EN],
            regs[REGADDR::PA_CL_CLIP_CNTL]);
    s->splitAttrs = split_attrs_for(fs, s->dec);
    s->spareBones = spare_bones(s->dec->strBuf_shaderSource, fs);
    use_pack_shader(s, base, aux + auxTex, 'v', addr);
}

static void pack_pixel_shader(Shader* s, const uint32_t* regs, uint32_t addr, uint32_t size) {
    const uint64_t base = cemu_program_hash(addr, size) + LatteSHRC_GetPSInputTable()->key;  // (no geometry shaders in this game)
    uint64_t aux = 0;
    aux += regs[mmCB_SHADER_MASK];
    const uint32_t alpha = regs[REGADDR::SX_ALPHA_TEST_CONTROL];
    if ((alpha >> 3) & 1) {
        aux += alpha & 7;
        aux = (aux >> 3) | (aux << 61);
        aux += 1;
    }
    for (uint8_t i = 0; i < s->dec->textureUnitListCount; i++) {
        const uint32_t word0 = regs[REGADDR::SQ_TEX_RESOURCE_WORD0_N_PS + s->dec->textureUnitList[i] * 7];
        aux = (aux << 3) | (aux >> 61);
        aux += word0 & 7;
    }
    use_pack_shader(s, base, aux, 'p', addr);
}

static const int g_narrow_mode = getenv("PAINTSPLASH_NARROW_KEYS") ? atoi(getenv("PAINTSPLASH_NARROW_KEYS")) : 1;
struct ProgramUnits {
    uint32_t count = 0;
    uint8_t unit[LATTE_NUM_MAX_TEX_UNITS];
    uint16_t sampler[LATTE_NUM_MAX_TEX_UNITS];
    uint32_t outputs = 0;  // vertex: exported parameters (outputParameterMask)
};
static std::unordered_map<uint64_t, ProgramUnits> g_program_units;  // by the key's program part
static std::unordered_map<uint64_t, Shader*> g_narrow_map[2];         // by narrow key: the first translation
static inline std::unordered_map<uint64_t, Shader*>& active_narrow() { return g_narrow_map[fast_shaders() ? 1 : 0]; }
static uint64_t g_narrow_reused = 0, g_narrow_checked = 0, g_narrow_differ = 0, g_translations = 0;

struct NarrowParts {
    uint32_t n = 0, count = 0;
    uint32_t end[24];
    const char* name[24];
    void mark(const char* nm) { name[count] = nm; end[count++] = n; }
};
static uint32_t narrow_words(const uint32_t* regs, bool vertex, const ProgramUnits& u, const LatteFetchShader* fs, uint32_t* buf,
                             NarrowParts& P) {
    uint32_t& n = P.n;
    n = 0;
    auto put = [&](uint32_t reg, uint32_t count) {
        memcpy(&buf[n], &regs[reg], count * 4);
        n += count;
    };
    // the PS input table (both stages: the vertex shader exports what it takes)
    const uint32_t numInputs = std::min<uint32_t>(regs[mmSPI_PS_IN_CONTROL_0] & 0x3F, 32);
    const uint32_t posInput = (regs[mmSPI_PS_IN_CONTROL_0] >> 8) & 1 ? (regs[mmSPI_PS_IN_CONTROL_0] >> 10) & 0x1F : ~0u;  // gl_FragCoord
    if (vertex) {
        buf[n++] = fs ? (uint32_t)fs->key : 0;
        buf[n++] = fs ? (uint32_t)(fs->key >> 32) : 0;
        P.mark("fetch shader");
        if (fs)
            for (const auto* groups : {&fs->bufferGroups, &fs->bufferGroupsInvalid})
                for (const auto& g : *groups)
                    for (sint32 a = 0; a < g.attribCount; a++) {
                        uint32_t slot = 0xFF;
                        for (uint32_t f = 0; f < 32; f++)
                            if (regs[mmSQ_VTX_SEMANTIC_0 + f] == g.attrib[a].semanticId) { slot = f; break; }
                        const auto& at = g.attrib[a];
                        buf[n++] = slot | ((uint32_t)at.format << 8) | ((uint32_t)at.endianSwap << 16) |
                                   ((uint32_t)at.nfa << 20) | (at.isSigned ? (1u << 22) : 0u) |
                                   (at.cpuSwapped ? (1u << 23) : 0u) | (at.words ? (1u << 24) : 0u);
                        buf[n++] = ((uint32_t)at.ds[0]) | ((uint32_t)at.ds[1] << 3) |
                                   ((uint32_t)at.ds[2] << 6) | ((uint32_t)at.ds[3] << 9);
                    }
        P.mark("attribute slots");
        for (uint32_t i = 0; i < 32; i++) {
            if (!(u.outputs & (1u << i))) continue;
            uint32_t sid = (regs[mmSPI_VS_OUT_ID_0 + i / 4] >> (8 * (i % 4))) & 0xFF, taken = 0xFF;
            for (uint32_t f = 0; f < numInputs; f++)
                if (f != posInput && (regs[mmSPI_PS_INPUT_CNTL_0 + f] & 0xFF) == sid) {
                    // with its location (the PS input's index) and flat / no-perspective
                    taken = sid | (regs[mmSPI_PS_INPUT_CNTL_0 + f] & 0x1400) << 8 | f << 24;
                    break;
                }
            buf[n++] = taken;
        }
        buf[n++] = regs[mmSPI_PS_IN_CONTROL_0] & 0x7FFF00;  // position input, parameter generation
        P.mark("exported semantics");
        put(mmSPI_VS_OUT_CONFIG, 1);
        put(mmPA_CL_VS_OUT_CNTL, 1);
        put(REGADDR::PA_CL_VTE_CNTL, 1);
        put(REGADDR::PA_CL_CLIP_CNTL, 1);
        put(REGADDR::SQ_CONFIG, 1);
        put(REGADDR::VGT_PRIMITIVE_TYPE, 1);
        put(mmVGT_STRMOUT_EN, 1);
        put(mmVGT_STRMOUT_VTX_STRIDE_0, 4);
        P.mark("vs registers");
    } else {
        put(mmSPI_PS_IN_CONTROL_0, 2);
        put(mmSPI_PS_INPUT_CNTL_0, numInputs);
        P.mark("PS input table");
        put(mmCB_SHADER_MASK, 1);
        put(mmCB_SHADER_CONTROL, 1);
        put(REGADDR::CB_COLOR_CONTROL, 1);
        P.mark("CB shader/color control");
        put(REGADDR::CB_TARGET_MASK, 1);
        P.mark("CB_TARGET_MASK");
        put(mmCB_COLOR0_INFO, 8);
        P.mark("CB_COLOR_INFO");
        for (int i = 0; i < 8; i++) buf[n++] = (regs[mmCB_COLOR0_BASE + i] & ~0xFFu) != 0;
        P.mark("CB bases set");
        put(mmDB_SHADER_CONTROL, 1);
        put(mmSPI_INPUT_Z, 1);
        buf[n++] = regs[REGADDR::DB_DEPTH_CONTROL] & 0x83;
        P.mark("depth registers");
        put(REGADDR::SX_ALPHA_TEST_CONTROL, 1);
        P.mark("alpha test");
        put(REGADDR::PA_CL_VTE_CNTL, 1);
        put(REGADDR::PA_CL_CLIP_CNTL, 1);
        put(REGADDR::SQ_CONFIG, 1);
        P.mark("ps other registers");
    }
    uint32_t cbBase[8];
    for (int i = 0; i < 8; i++) cbBase[i] = regs[mmCB_COLOR0_BASE + i] & ~0xFFu;
    const uint32_t texBase = vertex ? REGADDR::SQ_TEX_RESOURCE_WORD0_N_VS : REGADDR::SQ_TEX_RESOURCE_WORD0_N_PS;
    const uint32_t samplerBase = vertex ? SAMPLER_BASE_INDEX_VERTEX : SAMPLER_BASE_INDEX_PIXEL;
    for (uint32_t j = 0; j < u.count; j++) {  // as stage_state_words, for the program's units only
        const uint32_t t = u.unit[j];
        const uint32_t* w = &regs[texBase + t * 7];
        buf[n++] = t;
        buf[n++] = ((w[0] & 7) << 10) | (w[4] & 0x3FF);
        buf[n++] = w[1] & 0xFC000000;
        uint32_t fb = 0, tb = w[2] << 8;
        if (tb)
            for (int i = 0; i < 8; i++)
                if (tb == cbBase[i]) fb = 1 + i;
        buf[n++] = fb;
        if (u.sampler[j] < LATTE_NUM_MAX_TEX_UNITS)
            buf[n++] = regs[REGADDR::SQ_TEX_SAMPLER_WORD0_0 + (u.sampler[j] + samplerBase) * 3] & 0xF8000000;
    }
    P.mark("used textures/samplers");
    return n;
}
static uint64_t narrow_key(const uint32_t* regs, bool vertex, const ProgramUnits& u, const LatteFetchShader* fs, uint64_t base,
                           const PsLink& link) {
    uint32_t buf[512];
    NarrowParts P;
    const uint32_t n = narrow_words(regs, vertex, u, fs, buf, P);
    uint64_t key = hash_bytes(buf, n * 4, base ^ 0x6E6172726F77ull);
    return vertex ? key : key ^ link.key * 37;
}

struct NarrowRef { std::vector<uint32_t> words; uint64_t linkKey, srcHash; };
static std::unordered_map<uint64_t, NarrowRef> g_narrow_ref;
static std::map<std::string, uint64_t> g_narrow_diff;
static void narrow_diagnose(const uint32_t* regs, bool vertex, const ProgramUnits& u, const LatteFetchShader* fs, uint64_t base,
                            uint64_t linkKey, uint64_t srcHash) {
    uint32_t buf[512];
    NarrowParts P;
    const uint32_t n = narrow_words(regs, vertex, u, fs, buf, P);
    auto it = g_narrow_ref.find(base);
    if (it == g_narrow_ref.end()) {
        g_narrow_ref.emplace(base, NarrowRef{std::vector<uint32_t>(buf, buf + n), linkKey, srcHash});
        return;
    }
    const NarrowRef& r = it->second;
    if (r.srcHash != srcHash) return;  // a different translation: rightly a different variant
    const std::string stage = vertex ? "vs " : "ps ";
    if (!vertex && r.linkKey != linkKey) g_narrow_diff[stage + "PS link"]++;
    if (r.words.size() != n) {
        g_narrow_diff[stage + "length"]++;
        return;
    }
    for (uint32_t p = 0, i = 0; p < P.count; p++) {
        bool d = false;
        for (; i < P.end[p]; i++) d |= r.words[i] != buf[i];
        if (d) g_narrow_diff[stage + P.name[p]]++;
    }
}

static Shader* get_shader_uncached(const uint32_t* regs, bool vertex, LatteFetchShader* fs, uint64_t fsKey, const PsLink& link,
                                   bool anyInputs) {
    uint32_t addr = regs[vertex ? mmSQ_PGM_START_VS : mmSQ_PGM_START_PS] << 8;
    uint32_t size = regs[(vertex ? mmSQ_PGM_START_VS : mmSQ_PGM_START_PS) + 1] << 3;
    uint64_t base = 0;
    uint64_t key = shader_key(regs, vertex, fsKey, link, &base);
    if (!key) return nullptr;
    if (anyInputs) key ^= kAnyInputs;
    const bool fast = fast_shaders();
    auto& shaders = active_shaders();
    auto& narrow = active_narrow();
    ShaderHot& hot = shader_hot(key, fast);
    g_shader_lookups++;
    if (hot.s && hot.key == key && hot.fast == fast) { mark_used(hot.s); return hot.s; }
    g_shader_map_lookups++;
    auto it = shaders.find(key);
    if (it != shaders.end()) {
        hot = {key, it->second, fast};
        mark_used(it->second);
        return it->second;
    }
    uint64_t nkey = 0;
    Shader* twin = nullptr;  // the translation for the same narrow key
    if (g_narrow_mode) {
        if (auto pu = g_program_units.find(base); pu != g_program_units.end()) {
            nkey = narrow_key(regs, vertex, pu->second, fs, base, link) ^ (anyInputs ? kAnyInputs : 0);
            if (auto ni = narrow.find(nkey); ni != narrow.end()) twin = ni->second;
        }
        if (twin && g_narrow_mode == 1) {
            // a shader of its own (its key in records, pipelines and exports as before) sharing the
            // twin's translation, modules and layout (pipelines are keyed by modules: shared too)
            double t0 = now_ms();
            auto* a = new Shader();
            a->key = key;
            a->vertex = vertex;
            a->dec = twin->dec;
            a->mod = twin->mod;
            a->dsl = twin->dsl;
            a->bindings = twin->bindings;
            a->dynamicUbos = twin->dynamicUbos;
            a->varsRange = twin->varsRange;
            a->varsMemoOk = twin->varsMemoOk;
            a->varsUsesAlu = twin->varsUsesAlu;
            a->varsHasTexRescale = twin->varsHasTexRescale;
            a->varsNeedZero = twin->varsNeedZero;
            a->varsBufCount = twin->varsBufCount;
            memcpy(a->varsBufRegOff, twin->varsBufRegOff, sizeof a->varsBufRegOff);
            memcpy(a->varsBufEnd, twin->varsBufEnd, sizeof a->varsBufEnd);
            a->varsRemapGroups = twin->varsRemapGroups;
            memcpy(a->blockRange, twin->blockRange, sizeof a->blockRange);
            memcpy(a->activeUbos, twin->activeUbos, sizeof a->activeUbos);
            a->activeUboCount = twin->activeUboCount;
            a->state.store(twin->state.load());
            a->clampWanted = twin->clampWanted;
            a->clampMod = twin->clampMod;
            a->lateMod = twin->lateMod;
            a->gatherUnits = twin->gatherUnits;
            a->discards = twin->discards;
            a->writesDepth = twin->writesDepth;
            a->fromPack = twin->fromPack;
            a->takesAnyInputs = twin->takesAnyInputs;
            a->effect = twin->effect;
            a->splitAttrs = twin->splitAttrs;
            a->spareBones = twin->spareBones;
            shaders[key] = a;
            hot = {key, a, fast};
            mark_used(a);
            cache_record_shader(regs, vertex, link, anyInputs);
            g_narrow_reused++;
            g_t_decompile += now_ms() - t0;
            return a;
        }
    }

    auto* s = new Shader();
    s->key = key;
    s->vertex = vertex;
    s->takesAnyInputs = anyInputs;
    shaders[key] = s;
    hot = {key, s, fast};
    mark_used(s);
    double t0 = now_ms();
    LatteShader_UpdatePSInputs((uint32*)regs);
    LatteDecompilerOptions opt = translate_options();
    opt.checkedInputs = !anyInputs;
    if (!vertex && link.linked) {
        opt.linkPSInputsToVS = true;
        opt.vsOutputSemantics = link.exports;
    }
    LatteDecompilerOutput_t out{};
    if (compile_journal::left_out(compile_journal::kTranslation, key)) {
        s->state = CS_FAILED;
        return s;
    }
    {
        compile_journal::Scope journal(compile_journal::kTranslation, key);
        if (vertex)
            LatteDecompiler_DecompileVertexShader(base, (uint32*)regs, mem::ptr(addr), size, fs, opt, &out);
        else
            LatteDecompiler_DecompilePixelShader(base, (uint32*)regs, mem::ptr(addr), size, opt, &out);
    }
    if (!out.shader || out.shader->hasError || !out.shader->strBuf_shaderSource) {
        LOG("[gfx] %s shader %08X failed to translate", vertex ? "vertex" : "pixel", addr);
        s->state = CS_FAILED;
        return s;
    }
    if (!vertex) {
        s->gatherUnits = vk_area_sample::gathered_units(out.shader->strBuf_shaderSource->c_str());
        s->effect = game_effects::of_pixel_program(cemu_program_hash(addr, size));
    }
    s->discards = strstr(out.shader->strBuf_shaderSource->c_str(), "discard") != nullptr;
    s->writesDepth = strstr(out.shader->strBuf_shaderSource->c_str(), "gl_FragDepth") != nullptr;
    s->dec = FinishDecompiledShader(out);
    {
        LATTE_PA_CL_CLIP_CNTL clip;
        uint32_t raw = regs[REGADDR::PA_CL_CLIP_CNTL];
        memcpy(&clip, &raw, 4);
        s->clampWanted = clip.get_ZCLIP_FAR_DISABLE() && !R.features.depthClamp;
    }
    if (vertex) pack_vertex_shader(s, regs, addr, size, fs);
    else pack_pixel_shader(s, regs, addr, size);
    g_translations++;
    if (g_narrow_mode) {
        auto pu = g_program_units.find(base);
        if (pu == g_program_units.end()) {
            ProgramUnits u;
            u.count = s->dec->textureUnitListCount;
            for (uint32_t j = 0; j < u.count; j++) {
                u.unit[j] = s->dec->textureUnitList[j];
                u.sampler[j] = s->dec->textureUnitSamplerAssignment[u.unit[j]];
            }
            u.outputs = s->dec->outputParameterMask;
            pu = g_program_units.emplace(base, u).first;
        }
        if (!nkey) nkey = narrow_key(regs, vertex, pu->second, fs, base, link) ^ (anyInputs ? kAnyInputs : 0);
        if (g_narrow_mode == 2) {
            const StringBuf* src = s->dec->strBuf_shaderSource;
            s->srcHash = hash_bytes(src->c_str(), src->getLen());
            narrow_diagnose(regs, vertex, pu->second, fs, base, link.key, s->srcHash);
            if (twin) {
                g_narrow_checked++;
                if (twin->srcHash != s->srcHash || twin->clampWanted != s->clampWanted) {
                    if (g_narrow_differ++ < 10)
                        LOG("[gfx] narrow key check: %s shader %08X key %016llx translates differently from %016llx",
                            vertex ? "vertex" : "pixel", addr, (unsigned long long)key, (unsigned long long)twin->key);
                }
            }
        }
        narrow.emplace(nkey, s);  // (the first translation stays)
    }
    create_set_layout(s);
    cache_record_shader(regs, vertex, link, anyInputs);
    g_t_decompile += now_ms() - t0;
    if (const char* dump = getenv("PAINTSPLASH_DUMP_SHADERS")) {
        std::string dir = dump[0] == '/' ? dump : "shaders";
        mkdir(dir.c_str(), 0755);
        char name[96];
        snprintf(name, sizeof name, "/%s_%08X_%016llx.glsl", vertex ? "vs" : "ps", addr, (unsigned long long)key);
        if (FILE* f = fopen((dir + name).c_str(), "w")) { fputs(s->dec->strBuf_shaderSource->c_str(), f); fclose(f); }
    }
    // cache replay: new modules are compiled on first use or gradually in the background
    compile_shader(s, g_defer_compiles);
    static uint32_t count = 0;
    if (++count % 100 == 0) LOG("[gfx] %u shaders translated", count);
    return s;
}

// ---------------------------------------------------------------- conversions
static VkBlendFactor blend_factor(uint32_t f) {
    const bool dual = R.features.dualSrcBlend;
    switch (f) {
    case 0x00: return VK_BLEND_FACTOR_ZERO;
    case 0x01: return VK_BLEND_FACTOR_ONE;
    case 0x02: return VK_BLEND_FACTOR_SRC_COLOR;
    case 0x03: return VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
    case 0x04: case 0x0B: return VK_BLEND_FACTOR_SRC_ALPHA;
    case 0x05: case 0x0C: return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    case 0x06: return VK_BLEND_FACTOR_DST_ALPHA;
    case 0x07: return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
    case 0x08: return VK_BLEND_FACTOR_DST_COLOR;
    case 0x09: return VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR;
    case 0x0A: return VK_BLEND_FACTOR_SRC_ALPHA_SATURATE;
    case 0x0D: return VK_BLEND_FACTOR_CONSTANT_COLOR;
    case 0x0E: return VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR;
    case 0x0F: return dual ? VK_BLEND_FACTOR_SRC1_COLOR : VK_BLEND_FACTOR_SRC_COLOR;
    case 0x10: return dual ? VK_BLEND_FACTOR_ONE_MINUS_SRC1_COLOR : VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
    case 0x11: return dual ? VK_BLEND_FACTOR_SRC1_ALPHA : VK_BLEND_FACTOR_SRC_ALPHA;
    case 0x12: return dual ? VK_BLEND_FACTOR_ONE_MINUS_SRC1_ALPHA : VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    case 0x13: return VK_BLEND_FACTOR_CONSTANT_ALPHA;
    case 0x14: return VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_ALPHA;
    default: return VK_BLEND_FACTOR_ONE;
    }
}
static VkBlendOp blend_op(uint32_t f) {
    switch (f) {
    case 1: return VK_BLEND_OP_SUBTRACT;
    case 2: return VK_BLEND_OP_MIN;
    case 3: return VK_BLEND_OP_MAX;
    case 4: return VK_BLEND_OP_REVERSE_SUBTRACT;
    default: return VK_BLEND_OP_ADD;
    }
}
static bool logic_op_of(uint32_t rop, VkLogicOp& op) {
    static const VkLogicOp t[16] = {VK_LOGIC_OP_CLEAR, VK_LOGIC_OP_NOR, VK_LOGIC_OP_AND_INVERTED, VK_LOGIC_OP_COPY_INVERTED,
                                    VK_LOGIC_OP_AND_REVERSE, VK_LOGIC_OP_INVERT, VK_LOGIC_OP_XOR, VK_LOGIC_OP_NAND,
                                    VK_LOGIC_OP_AND, VK_LOGIC_OP_EQUIVALENT, VK_LOGIC_OP_NO_OP, VK_LOGIC_OP_OR_INVERTED,
                                    VK_LOGIC_OP_COPY, VK_LOGIC_OP_OR_REVERSE, VK_LOGIC_OP_OR, VK_LOGIC_OP_SET};
    if ((rop >> 4) != (rop & 0xF)) return false;
    op = t[rop >> 4];
    return true;
}
static VkCompareOp compare_op(uint32_t f) {
    static const VkCompareOp t[8] = {VK_COMPARE_OP_NEVER, VK_COMPARE_OP_LESS, VK_COMPARE_OP_EQUAL, VK_COMPARE_OP_LESS_OR_EQUAL,
                                     VK_COMPARE_OP_GREATER, VK_COMPARE_OP_NOT_EQUAL, VK_COMPARE_OP_GREATER_OR_EQUAL,
                                     VK_COMPARE_OP_ALWAYS};
    return t[f & 7];
}
static VkStencilOp stencil_op(uint32_t f) {
    static const VkStencilOp t[8] = {VK_STENCIL_OP_KEEP, VK_STENCIL_OP_ZERO, VK_STENCIL_OP_REPLACE,
                                     VK_STENCIL_OP_INCREMENT_AND_CLAMP, VK_STENCIL_OP_DECREMENT_AND_CLAMP, VK_STENCIL_OP_INVERT,
                                     VK_STENCIL_OP_INCREMENT_AND_WRAP, VK_STENCIL_OP_DECREMENT_AND_WRAP};
    return t[f & 7];
}

// ---------------------------------------------------------------- render passes and framebuffers
// Everything that makes a render pass compatible: attachment formats (VK_FORMAT_UNDEFINED = none)
struct PassFormats {  // only uint32 members: hashed as raw bytes
    uint32_t color[8] = {};
    uint32_t depth = 0;
    uint32_t stencil = 0;
};

// clears: bit i = color attachment i, kClearDepth / kClearStencil = depth buffer (the load op
// clears instead of loading; render passes that differ only in that stay compatible)
constexpr uint32_t kClearDepth = 1u << 8, kClearStencil = 1u << 9;
constexpr uint32_t kUnstored = 1u << 10;
constexpr uint32_t kAnew = 1u << 19;
constexpr uint32_t kDepthAsWas = 1u << 27, kDepthRead = 1u << 28;
static VkRenderPass get_render_pass(const PassFormats& pf, uint32_t clears = 0) {
    static std::unordered_map<uint64_t, VkRenderPass> cache;
    uint64_t h = hash_bytes(&pf, sizeof pf, hash_bytes(&clears, sizeof clears));
    auto it = cache.find(h);
    if (it != cache.end()) return it->second;
    std::vector<VkAttachmentDescription> atts;
    VkAttachmentReference colorRefs[8];
    uint32_t colorCount = 0;
    for (int i = 0; i < 8; i++)
        if (pf.color[i]) colorCount = i + 1;
    for (uint32_t i = 0; i < colorCount; i++) {
        if (!pf.color[i]) { colorRefs[i] = {VK_ATTACHMENT_UNUSED, VK_IMAGE_LAYOUT_UNDEFINED}; continue; }
        VkAttachmentDescription a{};
        a.format = (VkFormat)pf.color[i];
        a.samples = VK_SAMPLE_COUNT_1_BIT;
        a.loadOp = clears & (1u << i) ? VK_ATTACHMENT_LOAD_OP_CLEAR : clears & (kAnew << i) ? VK_ATTACHMENT_LOAD_OP_DONT_CARE : VK_ATTACHMENT_LOAD_OP_LOAD;
        a.storeOp = clears & (kUnstored << i) ? VK_ATTACHMENT_STORE_OP_DONT_CARE : VK_ATTACHMENT_STORE_OP_STORE;
        a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        a.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        a.initialLayout = a.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        colorRefs[i] = {(uint32_t)atts.size(), VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        atts.push_back(a);
    }
    VkAttachmentReference depthRef{};
    if (pf.depth) {
        VkAttachmentDescription a{};
        a.format = (VkFormat)pf.depth;
        a.samples = VK_SAMPLE_COUNT_1_BIT;
        a.loadOp = clears & kClearDepth ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
        a.storeOp = clears & kDepthAsWas || (clears & kDepthRead && g_store_none) ? VK_ATTACHMENT_STORE_OP_NONE_EXT : clears & (kUnstored << kPassDepth) ? VK_ATTACHMENT_STORE_OP_DONT_CARE : VK_ATTACHMENT_STORE_OP_STORE;
        a.stencilLoadOp = !pf.stencil ? VK_ATTACHMENT_LOAD_OP_DONT_CARE
                          : clears & kClearStencil ? VK_ATTACHMENT_LOAD_OP_CLEAR : VK_ATTACHMENT_LOAD_OP_LOAD;
        a.stencilStoreOp = !pf.stencil ? VK_ATTACHMENT_STORE_OP_DONT_CARE
                           : clears & kDepthRead ? VK_ATTACHMENT_STORE_OP_STORE : a.storeOp;
        a.initialLayout = a.finalLayout = clears & kDepthRead ? VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_STENCIL_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        depthRef = {(uint32_t)atts.size(), a.initialLayout};
        atts.push_back(a);
    }
    VkSubpassDescription sp{};
    sp.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sp.colorAttachmentCount = colorCount;
    sp.pColorAttachments = colorRefs;
    sp.pDepthStencilAttachment = pf.depth ? &depthRef : nullptr;
    static const bool broad = getenv("PAINTSPLASH_BROAD_BARRIERS") != nullptr;
    VkPipelineStageFlags att = 0;
    VkAccessFlags attWrite = 0, attAll = 0;
    if (colorCount > 0) {
        att |= VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        attWrite |= VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        attAll |= VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT;
    }
    if (pf.depth) {
        att |= VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        attWrite |= VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        attAll |= VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT;
    }
    if (!att) att = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
    VkSubpassDependency deps[2] = {{VK_SUBPASS_EXTERNAL, 0, att, att, attWrite, attAll, 0}, {0, VK_SUBPASS_EXTERNAL, att, att, attWrite, attAll, 0}};
    if (pf.depth && !g_store_none) {
        deps[0].dstStageMask |= VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        deps[0].dstAccessMask |= VK_ACCESS_SHADER_READ_BIT;
    }
    if (broad) {
        deps[0] = {VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT, VK_ACCESS_MEMORY_WRITE_BIT,
                   VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, 0};
        deps[1] = {0, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_ALL_GRAPHICS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_ACCESS_MEMORY_WRITE_BIT,
                   VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT, 0};
    }
    VkRenderPassCreateInfo ci{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    ci.attachmentCount = (uint32_t)atts.size();
    ci.pAttachments = atts.data();
    ci.subpassCount = 1;
    ci.pSubpasses = &sp;
    ci.dependencyCount = 2;
    ci.pDependencies = deps;
    VkRenderPass rp;
    VK_CHECK(vkCreateRenderPass(R.device, &ci, nullptr, &rp));
    cache[h] = rp;
    return rp;
}

static PassStores<PassFormats> g_pass_stores;

static void rewrite_pass(const PassStores<PassFormats>::Pass* p) {
    if (p) rec::replace_render_pass(p->at, get_render_pass(p->formats, p->loads | p->unstored * kUnstored));
}

void drop_last_store(Image& img, uint32_t layer) {
    if (R.cmd) rewrite_pass(g_pass_stores.cleared_later(img.lastPass, R.cmdSerial, layer));
    img.lastPass = {};
}

static std::unordered_map<uint64_t, VkFramebuffer> g_framebuffers;

static VkFramebuffer get_framebuffer(VkRenderPass rp, const VkImageView* views, uint32_t n, uint32_t w, uint32_t h) {
    auto& cache = g_framebuffers;
    uint64_t key = hash_bytes(&rp, sizeof rp);
    key = hash_bytes(views, n * sizeof(VkImageView), key);
    key = hash_bytes(&w, 4, key);
    key = hash_bytes(&h, 4, key);
    auto it = cache.find(key);
    if (it != cache.end()) return it->second;
    VkFramebufferCreateInfo ci{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    ci.renderPass = rp;
    ci.attachmentCount = n;
    ci.pAttachments = views;
    ci.width = w;
    ci.height = h;
    ci.layers = 1;
    VkFramebuffer fb;
    VK_CHECK(vkCreateFramebuffer(R.device, &ci, nullptr, &fb));
    cache[key] = fb;
    return fb;
}

// ---------------------------------------------------------------- pipelines
// State that Vulkan bakes into the pipeline
struct PipelineState {
    PassFormats pass;
    uint32_t blend[8] = {}, colorControl = 0, targetMask = 0;
    uint32_t topology = 0;
    uint32_t cull = 0;          // bit 0 front, bit 1 back
    uint32_t frontCCW = 0;
    uint32_t depthControl = 0;  // DB_DEPTH_CONTROL (0 without depth buffer)
    uint32_t depthClamp = 0;
    uint32_t intTargets = 0;    // bit per color attachment with an integer format; bits 28-31: hud_cov_slot
};
// the colour attachment of the HUD coverage (hud_coverage.h; 0: none): the pixel shader's variant.
// Kept in intTargets' unused bits, so PipelineState (and the shader cache's pipeline recipes, which
// hold it as it is) keeps its size: a larger one made every cached recipe unreadable.
static uint32_t hud_cov_slot(const PipelineState& st) { return st.intTargets >> 28; }
static Module* pixel_module(const Shader* ps, const PipelineState& st) {
    const bool writesStencil = (st.depthControl & (0x3Fu << 11)) || ((st.depthControl & 0x80u) && (st.depthControl & (0x3Fu << 23)));  // fail and pass operations, front and back
    const bool stencilOnly = st.pass.depth && st.pass.stencil && (st.depthControl & 3) == 1 && writesStencil;  // stencil test on, depth test off
    return stencilOnly && ps->lateMod && ps->lateMod->state != CS_FAILED ? ps->lateMod : ps->mod;
}
constexpr uint32_t kTwinSlot = 8;
static void set_hud_cov_slot(PipelineState& st, uint32_t slot) { st.intTargets = (st.intTargets & 0x0FFFFFFFu) | (slot << 28); }

struct Pipeline {
    VkPipeline pipeline = VK_NULL_HANDLE;   // valid once status == CS_READY
    VkPipelineLayout layout = VK_NULL_HANDLE;
    std::atomic<int> status{CS_PENDING};
    uint64_t lastUse = 0;                   // the frame a draw last asked for it (evict_pipelines)
    uint64_t recipe = 0;                    // hash of its PipelineRecipe
    uint64_t content = 0;
    uint32_t users = 1;
    bool ahead = false;
    bool noPs = false;
};
static std::unordered_map<uint64_t, Pipeline*> g_pipelines;
static std::unordered_map<uint64_t, Pipeline*> g_pipelines_by_content;
static size_t g_pipelines_shared;
static void drop_pipeline(Pipeline* pl) {
    if (--pl->users) return;
    if (auto it = g_pipelines_by_content.find(pl->content); it != g_pipelines_by_content.end() && it->second == pl) g_pipelines_by_content.erase(it);
    vkDestroyPipeline(R.device, pl->pipeline, nullptr);
    delete pl;
}
// the frame's pipelines are found in a small table first (cleared when pipelines are freed)
static HotCache<Pipeline*, 1024> g_pipe_hot;
// pipelines freed (evict_pipelines): made again when needed, but not recorded in the cache file again
static std::unordered_set<uint64_t> g_pipes_freed;
static size_t g_pipes_remade;  // freed ones a draw needed again

bool low_memory() {
    static const bool on = [] {
        const char* e = getenv("PAINTSPLASH_LOW_MEMORY");
        return e && atoi(e) != 0;
    }();
    return on;
}

static VkPipelineLayout get_pipeline_layout(Shader* vs, Shader* ps) {
    static std::unordered_map<uint64_t, VkPipelineLayout> cache;
    static VkDescriptorSetLayout empty = VK_NULL_HANDLE;
    if (!empty) {
        VkDescriptorSetLayoutCreateInfo ci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        VK_CHECK(vkCreateDescriptorSetLayout(R.device, &ci, nullptr, &empty));
    }
    VkDescriptorSetLayout sets[2] = {vs->dsl ? vs->dsl : empty, (ps && ps->dsl) ? ps->dsl : empty};
    uint64_t h = hash_bytes(sets, sizeof sets);
    auto it = cache.find(h);
    if (it != cache.end()) return it->second;
    VkPipelineLayoutCreateInfo ci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    ci.setLayoutCount = 2;
    ci.pSetLayouts = sets;
    VkPipelineLayout l;
    VK_CHECK(vkCreatePipelineLayout(R.device, &ci, nullptr, &l));
    cache[h] = l;
    return l;
}

static bool g_building_ahead = false;
static double g_waited_ms;
static uint64_t g_waited_n;
static bool wait_compiled(const std::atomic<int>& st) {
    if (st.load(std::memory_order_acquire) == CS_READY) return true;
    if (g_building_ahead) return false;
    double t0 = now_ms();
    {  // a safety limit only: compiles take milliseconds to a few hundred
        std::unique_lock<std::mutex> lk(g_compile_m);
        g_compile_cv.wait_for(lk, std::chrono::seconds(g_slow_pipelines.on() ? 10 : 2),
                              [&] { return st.load(std::memory_order_acquire) != CS_PENDING; });
    }
    g_waited_ms += now_ms() - t0;
    g_waited_n++;
    return st.load(std::memory_order_acquire) == CS_READY;
}

static bool draw_early() { return !g_building_ahead && !g_sync_shaders && g_slow_pipelines.on() && rec::enabled(); }
static bool unfinished(const Module* m) { return m->state.load(std::memory_order_acquire) == CS_PENDING; }
static void needed_now(bool& ahead, const void* what) {
    if (!ahead || g_building_ahead || g_cache_replaying) return;
    ahead = false;
    g_workers.needed_now(what);
}
static bool module_usable(const Shader* s) {
    if (s->mod && unfinished(s->mod)) needed_now(s->mod->ahead, s->mod);
    return (s->mod && !s->mod->ahead && unfinished(s->mod) && draw_early()) || wait_compiled(shader_state(s));
}
static bool pipeline_usable(Pipeline* pl) {
    if (pl->status.load(std::memory_order_acquire) == CS_PENDING) needed_now(pl->ahead, pl);
    return (pl->status.load(std::memory_order_acquire) == CS_PENDING && draw_early()) || wait_compiled(pl->status);
}
static double g_recording_waited_ms;
static uint64_t g_recording_waited_n;
static std::mutex g_recording_waited_m;
static VkPipeline finished_pipeline(void* what) {
    Pipeline* pl = (Pipeline*)what;
    auto pending = [&] { return pl->status.load(std::memory_order_acquire) == CS_PENDING; };
    if (pending()) {
        const double t0 = now_ms();
        {
            std::unique_lock<std::mutex> lk(g_compile_m);
            g_compile_cv.wait_for(lk, std::chrono::seconds(10), [&] { return !pending(); });
        }
        std::lock_guard<std::mutex> lk(g_recording_waited_m);
        g_recording_waited_ms += now_ms() - t0;
        g_recording_waited_n++;
    }
    return pl->status.load(std::memory_order_acquire) == CS_READY ? pl->pipeline : VK_NULL_HANDLE;
}

static void cache_record_pipeline(const uint32_t* regs, Shader* vs, Shader* ps, uint64_t fsKey, const PipelineState& st);
static uint64_t recipe_hash(const uint32_t* regs, Shader* vs, Shader* ps, uint64_t fsKey, const PipelineState& st);
static uint64_t cached_content(const uint32_t* regs, Shader* vs, Shader* ps, uint64_t fsKey, const PipelineState& st);

struct BuildTimes {
    std::atomic<uint64_t> n{0}, us{0}, slow{0}, most{0};
    void add(uint64_t took) {
        n++;
        us += took;
        if (took >= 5000) slow++;
        atomic_max(most, took);
    }
};
enum BuiltKind { kNewShader, kNewPair, kKnownPair, kBuiltKinds };
static BuildTimes g_built[kBuiltKinds];

// everything vkCreateGraphicsPipelines points to, kept alive for a background compile
struct PipelineDesc {
    VkPipelineShaderStageCreateInfo stages[3];
    std::vector<VkVertexInputBindingDescription> bindings;
    std::vector<VkVertexInputAttributeDescription> attribs;
    VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    VkPipelineColorBlendAttachmentState blend[8]{};
    VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    VkDynamicState dyn[8];
    VkPipelineDynamicStateCreateInfo dy{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    VkGraphicsPipelineCreateInfo pi{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
};

static uint64_t pipeline_content(const PipelineDesc& d, const Module* vm, const Module* pm) {
    const uint64_t objects[] = {(uint64_t)(uintptr_t)vm, (uint64_t)(uintptr_t)pm, (uint64_t)d.pi.renderPass, (uint64_t)d.pi.layout};
    const uint32_t state[] = {(uint32_t)d.ia.topology, d.rs.depthClampEnable, d.rs.cullMode, (uint32_t)d.rs.frontFace,
                              d.ds.depthTestEnable, d.ds.depthWriteEnable, (uint32_t)d.ds.depthCompareOp, d.ds.stencilTestEnable,
                              d.cb.logicOpEnable, (uint32_t)d.cb.logicOp, d.cb.attachmentCount, d.pi.stageCount};
    uint64_t h = hash_bytes(objects, sizeof objects);
    h = hash_bytes(state, sizeof state, h);
    h = hash_bytes(&d.ds.front, sizeof d.ds.front, h);
    h = hash_bytes(&d.ds.back, sizeof d.ds.back, h);
    h = hash_bytes(d.blend, sizeof d.blend, h);
    h = hash_bytes(d.bindings.data(), d.bindings.size() * sizeof d.bindings[0], h);
    return hash_bytes(d.attribs.data(), d.attribs.size() * sizeof d.attribs[0], h);
}

static VkPrimitiveTopology topology_of(uint32_t t) { return (VkPrimitiveTopology)t; }

static void prep_invalidate();  // (the draw fast path's key, below)
static bool hud_coverage_on() {
    static const bool on = (!getenv("PAINTSPLASH_HUD_COVERAGE") || atoi(getenv("PAINTSPLASH_HUD_COVERAGE")) != 0);
    return on && R.features.independentBlend;
}
static Surface g_cov;
static Surface* g_cov_target = nullptr;
static uint64_t g_cov_frame = ~0ull;
static bool g_cov_valid = false;
struct CovModule { VkShaderModule module; uint32_t location; };
static std::unordered_map<Module*, CovModule> g_cov_modules[2];  // module VK_NULL_HANDLE: no variant

void hud_coverage_begin(Surface* tv) {
    g_cov_frame = ~0ull;
    if (!tv || scene_unseen() || !hud_coverage_on() || !tv->img.image) return;
    if (!g_cov.img.image || g_cov.img.width != tv->img.width || g_cov.img.height != tv->img.height) {
        if (g_cov.img.image) retire_image(g_cov.img);
        g_cov.img = Image{};
        if (!create_image(g_cov.img, VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D, VK_FORMAT_R8_UNORM, tv->img.width, tv->img.height, 1, 1, 1,
                          VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, false, false,
                          false))
            return;
        g_cov.fmt = FormatInfo{};
        g_cov.fmt.format = VK_FORMAT_R8_UNORM;
        g_cov.fmt.renderable = true;
        g_cov.fmt.kind = FormatInfo::FLOAT;
        g_cov.slices = 1;
        g_cov.mips = 1;
        g_cov.addr = 0;  // private: never found by address lookups
        g_cov.gpuWritten = true;
    }
    // guest size and scales as the picture's, so draws scale their viewports alike
    g_cov.width = tv->width;
    g_cov.height = tv->height;
    g_cov.rscale = tv->rscale;
    g_cov.ax = tv->ax;
    g_cov.ay = tv->ay;
    // cleared by the first HUD pass's load op (or before the in-between frame reads it)
    g_cov.img.pendingClear = {true, 0, VK_IMAGE_ASPECT_COLOR_BIT, VkClearValue{}};
    g_cov_target = tv;
    g_cov_frame = R.frame;
    g_cov_valid = true;
    prep_invalidate();  // the next draw resolves its targets again (the fast path keeps the last draw's)
}

// the coverage of `frame`'s HUD, if every HUD draw wrote it (rp::record)
void hud_coverage_end(Surface* picture) {
    if (g_cov_target != picture) return;
    g_cov_target = nullptr;
    prep_invalidate();
}
Image* hud_coverage(uint64_t frame) { return g_cov_frame == frame && g_cov_valid && g_cov.img.image ? &g_cov.img : nullptr; }

static Surface* twin_target(const Surface* of) {
    Surface& t = g_twin.target;
    if (!interchangeable(t.img, of->img)) {
        const Image& i = of->img;
        if (t.img.image) retire_image(std::exchange(t.img, Image{}));
        if (i.layers != 1 || i.mips != 1 || !create_image(t.img, i.type, i.viewType, i.format, i.width, i.height, 1, 1, 1, i.usage, false, false, false)) return nullptr;
        t.fmt = of->fmt;
        t.gpuWritten = true;
    }
    return &t;
}

static CovModule coverage_module(Module* m, bool twin = false) {
    if (!m || m->state.load(std::memory_order_acquire) != CS_READY || !m->hash) return {VK_NULL_HANDLE, 0};
    auto it = g_cov_modules[twin].find(m);
    if (it != g_cov_modules[twin].end()) return it->second;
    std::vector<uint32_t> spirv;
    if (!spirv_cache_read(m->hash, spirv)) spirv.clear();
    VkShaderModule vm = VK_NULL_HANDLE;
    uint32_t location = 0;
    if (!spirv.empty() && hud_coverage::add_output(spirv, location, twin)) {
        VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        ci.codeSize = spirv.size() * 4;
        ci.pCode = spirv.data();
        const uint64_t journalId = compile_journal::module_id(spirv.data(), spirv.size() * 4);
        VkResult made = VK_ERROR_UNKNOWN;
        if (!compile_journal::left_out(compile_journal::kModule, journalId)) {
            compile_journal::Scope journal(compile_journal::kModule, journalId);
            made = vkCreateShaderModule(R.device, &ci, nullptr, &vm);
        }
        if (made != VK_SUCCESS) vm = VK_NULL_HANDLE;
    }
    static int failures = 0;
    if (!vm && failures++ < 8) LOG("[framegen] HUD shader %016llx: no coverage variant", (unsigned long long)m->hash);
    g_cov_modules[twin][m] = {vm, location};
    return {vm, location};
}

// the coverage attachment's blend from the picture's: what the draw leaves of the picture behind
static VkPipelineColorBlendAttachmentState coverage_blend(const VkPipelineColorBlendAttachmentState& c0) {
    VkPipelineColorBlendAttachmentState c{};
    c.colorWriteMask = (c0.colorWriteMask & 7) ? VK_COLOR_COMPONENT_R_BIT : 0;
    if (!c0.blendEnable) return c;  // replaces what was there: covered
    c.blendEnable = VK_TRUE;
    c.colorBlendOp = c.alphaBlendOp = VK_BLEND_OP_ADD;
    VkBlendFactor src = VK_BLEND_FACTOR_SRC_ALPHA, dst = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;  // "over"
    if (c0.colorBlendOp == VK_BLEND_OP_ADD || c0.colorBlendOp == VK_BLEND_OP_SUBTRACT) switch (c0.dstColorBlendFactor) {
        case VK_BLEND_FACTOR_ZERO: src = VK_BLEND_FACTOR_ONE; dst = VK_BLEND_FACTOR_ZERO; break;          // replaces
        case VK_BLEND_FACTOR_ONE: src = VK_BLEND_FACTOR_ZERO; dst = VK_BLEND_FACTOR_ONE; break;           // adds: covers nothing
        case VK_BLEND_FACTOR_SRC_ALPHA: src = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA; dst = VK_BLEND_FACTOR_SRC_ALPHA; break;
        default: break;
    }
    c.srcColorBlendFactor = c.srcAlphaBlendFactor = src;
    c.dstColorBlendFactor = c.dstAlphaBlendFactor = dst;
    return c;
}

static VkShaderModule rect_gs_module(const uint32_t* regs, Shader* vs) {
    static std::unordered_map<uint64_t, VkShaderModule> cache;
    static std::unordered_set<uint64_t> failed;
    LatteShader_UpdatePSInputs((uint32*)regs);
    LatteShaderPSInputTable* table = LatteSHRC_GetPSInputTable();
    std::vector<int32_t> sems;
    std::string src = "#version 450\nlayout(triangles) in;\nlayout(triangle_strip) out;\nlayout(max_vertices = 4) out;\n"
                      "in gl_PerVertex { vec4 gl_Position; } gl_in[];\n";
    for (int pass = 0; pass < 2; pass++) {
        for (uint32_t i = 0; i < 32; i++) {
            if (!(vs->dec->outputParameterMask & (1u << i))) continue;
            const int32_t sem = table->getVertexShaderOutParamSemanticId((uint32_t*)regs, (int32_t)i);
            if (sem < 0) continue;
            auto* imp = table->getPSImportBySemanticId(sem);
            if (!imp) continue;
            if (!pass) sems.push_back(sem);
            char buf[224];
            snprintf(buf, sizeof buf, "layout(location = %d) %s%s%s vec4 passParameterSem%d%s;\n",
                     table->getPSImportLocationBySemanticId(sem), imp->isFlat ? "flat " : "",
                     imp->isNoPerspective ? "noperspective " : "", pass ? "out" : "in", sem, pass ? "Out" : "In[]");
            src += buf;
        }
    }
    src += "vec4 gen4thVertexA(vec4 a, vec4 b, vec4 c) { return b - (c - a); }\n";
    src += "vec4 gen4thVertexB(vec4 a, vec4 b, vec4 c) { return c - (b - a); }\n";
    src += "vec4 gen4thVertexC(vec4 a, vec4 b, vec4 c) { return c + (b - a); }\n";
    src += "void main() {\n";
    src += "float d01 = length(gl_in[1].gl_Position.xy - gl_in[0].gl_Position.xy);\n";
    src += "float d02 = length(gl_in[2].gl_Position.xy - gl_in[0].gl_Position.xy);\n";
    src += "float d12 = length(gl_in[2].gl_Position.xy - gl_in[1].gl_Position.xy);\n";
    char buf[256];
    auto emit_seq = [&](const int (&seq)[4], char variant) {
        for (int k = 0; k < 4; k++) {
            if (seq[k] == 3) {
                for (int32_t sem : sems) {
                    snprintf(buf, sizeof buf, "passParameterSem%dOut = gen4thVertex%c(passParameterSem%dIn[0], passParameterSem%dIn[1], passParameterSem%dIn[2]);\n", sem, variant, sem, sem, sem);
                    src += buf;
                }
                snprintf(buf, sizeof buf, "gl_Position = gen4thVertex%c(gl_in[0].gl_Position, gl_in[1].gl_Position, gl_in[2].gl_Position);\n", variant);
                src += buf;
            } else {
                for (int32_t sem : sems) {
                    snprintf(buf, sizeof buf, "passParameterSem%dOut = passParameterSem%dIn[%d];\n", sem, sem, seq[k]);
                    src += buf;
                }
                snprintf(buf, sizeof buf, "gl_Position = gl_in[%d].gl_Position;\n", seq[k]);
                src += buf;
            }
            src += "EmitVertex();\n";
        }
    };
    const int seqA[4] = {2, 1, 0, 3}, seqB[4] = {1, 2, 0, 3}, seqC[4] = {0, 1, 2, 3};
    src += "if (d01 > d02 && d01 > d12) {\n";
    emit_seq(seqA, 'A');
    src += "} else if (d02 > d01 && d02 > d12) {\n";
    emit_seq(seqB, 'B');
    src += "} else {\n";
    emit_seq(seqC, 'C');
    src += "}\n}\n";
    const uint64_t hash = hash_bytes(src.data(), src.size(), 0x4753ull);
    if (auto it = cache.find(hash); it != cache.end()) return it->second;
    if (failed.count(hash)) return VK_NULL_HANDLE;
    std::vector<uint32_t> spirv;
    std::string log;
    if (!compile_glsl_stage(src.c_str(), EShLangGeometry, spirv, log)) {
        failed.insert(hash);
        LOG("[gfx] rects geometry shader failed: %s", log.c_str());
        return VK_NULL_HANDLE;
    }
    VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    ci.codeSize = spirv.size() * 4;
    ci.pCode = spirv.data();
    VkShaderModule mod = VK_NULL_HANDLE;
    if (vkCreateShaderModule(R.device, &ci, nullptr, &mod) != VK_SUCCESS) {
        failed.insert(hash);
        LOG("[gfx] rects geometry shader module failed");
        return VK_NULL_HANDLE;
    }
    cache[hash] = mod;
    return mod;
}

static void log_vertex_layout(const PipelineDesc& d, bool wide) {
    static std::set<std::string> seen;
    if (!wide && (seen.size() >= 40 || std::none_of(d.attribs.begin(), d.attribs.end(), [](auto& a) {
            return a.format == VK_FORMAT_R8_UINT || a.format == VK_FORMAT_R8G8_UINT || a.format == VK_FORMAT_R16_UINT;
        }))) return;
    std::string line = wide ? " widened," : "";
    for (auto& b : d.bindings) line += " stride " + std::to_string(b.stride);
    for (auto& a : d.attribs)
        line += ", location " + std::to_string(a.location) + " format " + std::to_string(a.format) + " offset " + std::to_string(a.offset);
    if (seen.insert(line).second) LOG("[gfx] vertex layout:%s", line.c_str());
}

static void describe_vertex_input(PipelineDesc& d) {
    d.vi.vertexBindingDescriptionCount = (uint32_t)d.bindings.size();
    d.vi.pVertexBindingDescriptions = d.bindings.data();
    d.vi.vertexAttributeDescriptionCount = (uint32_t)d.attribs.size();
    d.vi.pVertexAttributeDescriptions = d.attribs.data();
}

static void add_vertex_input(PipelineDesc& d, const uint32_t* regs, const Shader* vs, const LatteFetchShader* fs) {
    // vertex input: attributes fetched as uint and decoded (byte-swapped) in the shader
    for (auto& g : fs->bufferGroups) {
        bool instanced = false, any = false;
        for (sint32 j = 0; j < g.attribCount; j++) {
            auto& a = g.attrib[j];
            sint32 loc = vs->dec->resourceMapping.attributeMapping[a.semanticId];
            if (loc < 0) continue;
            VkFormat vf = vertex_format((uint32_t)a.format);
            if (vf == VK_FORMAT_UNDEFINED) continue;
            if (a.words) vf = vf == VK_FORMAT_R16G16B16A16_UINT ? VK_FORMAT_R32G32_UINT : VK_FORMAT_R32_UINT;
            d.attribs.push_back({(uint32_t)loc, (uint32_t)g.attributeBufferIndex, vf, (uint32_t)a.offset});
            const VkFormat raw = vertex_format_raw((uint32_t)a.format);
            if (vertex_format_splits(raw)) {
                uint32_t tailLoc = 0;
                for (auto& sa : vs->splitAttrs)
                    if (sa.semantic == (uint32_t)a.semanticId) { tailLoc = sa.tailLocation; break; }
                d.attribs.push_back({tailLoc, (uint32_t)g.attributeBufferIndex, vertex_tail_format(raw), (uint32_t)(a.offset + vertex_tail_offset(raw))});
            }
            if (a.fetchType == LatteConst::VertexFetchType2::INSTANCE_DATA) instanced = true;
            any = true;
        }
        if (!any) continue;
        uint32_t stride = (regs[mmSQ_VTX_ATTRIBUTE_BLOCK_START + g.attributeBufferIndex * 7 + 2] >> 11) & 0xFFFF;
        if (g.wide) stride = g.wide->wideStride;
        d.bindings.push_back({(uint32_t)g.attributeBufferIndex, stride,
                               instanced && stride ? VK_VERTEX_INPUT_RATE_INSTANCE : VK_VERTEX_INPUT_RATE_VERTEX});
    }
}

static Pipeline* get_pipeline(const uint32_t* regs, Shader* vs, Shader* ps, LatteFetchShader* fs, uint64_t fsKey, const PipelineState& st) {
    uint32_t colorCount = 0;
    for (int i = 0; i < 8; i++)
        if (st.pass.color[i]) colorCount = i + 1;
    const bool noPs = colorCount == 0 && st.pass.depth != 0 && !ps->discards && !ps->writesDepth && !hud_cov_slot(st);
    Module* pm = noPs ? nullptr : pixel_module(ps, st);
    if (pm && pm != ps->mod) {
        start_module(pm);
        if (unfinished(pm)) needed_now(pm->ahead, pm);
        if (hud_cov_slot(st)) wait_compiled(pm->state);
    }
    if (hud_cov_slot(st) && (!pm || !coverage_module(pm, hud_cov_slot(st) & kTwinSlot).module)) return nullptr;  // (never a pipeline without its module)
    // depth clamp emulated (depth_clamp_variant): the variant pair, once compiled; else as before
    Module* vm = vs->mod;
    if (st.depthClamp && !R.features.depthClamp && vs->clampMod) {
        start_module(vs->clampMod);
        if (vs->clampMod->state != CS_FAILED) {
            if (unfinished(vs->clampMod)) needed_now(vs->clampMod->ahead, vs->clampMod);
            if (!wait_compiled(vs->clampMod->state)) return nullptr;
            vm = vs->clampMod;
        }
    }
    // shaders with identical translations share pipelines
    Module* mods[2] = {vm, pm};
    uint64_t h = fast_hash_bytes(mods, sizeof mods);
    h = fast_hash_bytes(&vs->dsl, sizeof(vs->dsl), h);
    VkDescriptorSetLayout psDsl = noPs ? VK_NULL_HANDLE : ps->dsl;
    h = fast_hash_bytes(&psDsl, sizeof(psDsl), h);
    h ^= fsKey;
    h = fast_hash_bytes(&st, sizeof st, h);
    if (Pipeline** p = g_pipe_hot.find(h)) {
        (*p)->lastUse = R.frame;
        return pipeline_usable(*p) ? *p : nullptr;
    }
    auto it = g_pipelines.find(h);
    if (it != g_pipelines.end()) {
        g_pipe_hot.put(h, it->second);
        it->second->lastUse = R.frame;
        return pipeline_usable(it->second) ? it->second : nullptr;
    }
    const bool early = unfinished(vm) || (pm && unfinished(pm));
    if ((!unfinished(vm) && !ensure_module(vm)) || (pm && !unfinished(pm) && !ensure_module(pm))) return nullptr;  // (freed: made again from the disk cache)
    VkShaderModule gsMod = VK_NULL_HANDLE;
    if (st.topology == 0x11) {
        if (!R.features.geometryShader || g_building_ahead) return nullptr;
        gsMod = rect_gs_module(regs, vs);
        if (!gsMod) return nullptr;
    }
    for (auto& sa : vs->splitAttrs)
        if (sa.tailLocation >= R.props.limits.maxVertexInputAttributes) {
            static std::atomic<uint64_t> dropped{0};
            if (dropped++ < 8) LOG("[gfx] vertex split tail location %u exceeds device limit %u", sa.tailLocation, R.props.limits.maxVertexInputAttributes);
            return nullptr;
        }
    auto* pl = new Pipeline();
    pl->lastUse = R.frame;
    pl->noPs = noPs;
    pl->recipe = recipe_hash(regs, vs, ps, fsKey, st);
    g_pipelines[h] = pl;
    g_pipe_hot.put(h, pl);
    if (g_pipes_freed.empty() || !g_pipes_freed.count(h)) cache_record_pipeline(regs, vs, ps, fsKey, st);
    else g_pipes_remade++;
    pl->layout = get_pipeline_layout(vs, noPs ? nullptr : ps);

    auto d = std::make_shared<PipelineDesc>();
    d->stages[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, early ? VK_NULL_HANDLE : vm->module, "main", nullptr};
    if (noPs) {
        if (gsMod) d->stages[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_GEOMETRY_BIT, gsMod, "main", nullptr};
    } else {
        d->stages[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT,
                        hud_cov_slot(st) ? coverage_module(pm, hud_cov_slot(st) & kTwinSlot).module : early ? VK_NULL_HANDLE : pm->module, "main", nullptr};
        if (gsMod) d->stages[2] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_GEOMETRY_BIT, gsMod, "main", nullptr};
    }
    add_vertex_input(*d, regs, vs, fs);
    log_vertex_layout(*d, std::any_of(fs->bufferGroups.begin(), fs->bufferGroups.end(), [](auto& g) { return g.wide; }));
    describe_vertex_input(*d);
    d->ia.topology = st.topology == 0x11 ? VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST : topology_of(st.topology);
    d->vp.viewportCount = d->vp.scissorCount = 1;
    d->rs.depthClampEnable = st.depthClamp && R.features.depthClamp;
    d->rs.polygonMode = VK_POLYGON_MODE_FILL;
    bool cullFront = st.cull & 1, cullBack = st.cull & 2;
    if (st.topology == 0x11) { if (st.frontCCW) cullBack = cullFront; else cullFront = cullBack; }
    d->rs.cullMode = (cullFront ? VK_CULL_MODE_FRONT_BIT : 0) | (cullBack ? VK_CULL_MODE_BACK_BIT : 0);
    d->rs.frontFace = st.frontCCW ? VK_FRONT_FACE_COUNTER_CLOCKWISE : VK_FRONT_FACE_CLOCKWISE;
    d->rs.depthBiasEnable = VK_TRUE;  // values are dynamic (zero when the game disables the offset)
    d->rs.lineWidth = 1.0f;
    d->ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    if (st.pass.depth) {
        LATTE_DB_DEPTH_CONTROL dc;
        memcpy(&dc, &st.depthControl, 4);
        d->ds.depthWriteEnable = dc.get_Z_WRITE_ENABLE();
        if (dc.get_Z_ENABLE()) {
            d->ds.depthTestEnable = VK_TRUE;
            d->ds.depthCompareOp = compare_op((uint32_t)dc.get_Z_FUNC());
        }
        if (dc.get_STENCIL_ENABLE() && st.pass.stencil) {
            d->ds.stencilTestEnable = VK_TRUE;
            d->ds.front.compareOp = compare_op((uint32_t)dc.get_STENCIL_FUNC_F());
            d->ds.front.failOp = stencil_op((uint32_t)dc.get_STENCIL_FAIL_F());
            d->ds.front.depthFailOp = stencil_op((uint32_t)dc.get_STENCIL_ZFAIL_F());
            d->ds.front.passOp = stencil_op((uint32_t)dc.get_STENCIL_ZPASS_F());
            if (dc.get_BACK_STENCIL_ENABLE()) {
                d->ds.back.compareOp = compare_op((uint32_t)dc.get_STENCIL_FUNC_B());
                d->ds.back.failOp = stencil_op((uint32_t)dc.get_STENCIL_FAIL_B());
                d->ds.back.depthFailOp = stencil_op((uint32_t)dc.get_STENCIL_ZFAIL_B());
                d->ds.back.passOp = stencil_op((uint32_t)dc.get_STENCIL_ZPASS_B());
            } else {
                d->ds.back = d->ds.front;
            }
        }
    }

    uint32_t blendMask = (st.colorControl >> 8) & 0xFF;
    int firstUsed = -1;
    for (uint32_t i = 0; i < colorCount; i++) {
        VkPipelineColorBlendAttachmentState& ca = d->blend[i];
        if (!st.pass.color[i]) continue;
        if (firstUsed < 0) firstUsed = (int)i;
        uint32_t m = (st.targetMask >> (4 * i)) & 0xF;
        ca.colorWriteMask = m;  // R=1 G=2 B=4 A=8, as in Vulkan
        // integer targets can't blend
        bool isInt = (st.intTargets >> i) & 1;
        if ((blendMask & (1 << i)) && !isInt) {
            LATTE_CB_BLENDN_CONTROL b;
            memcpy(&b, &st.blend[i], 4);
            ca.blendEnable = VK_TRUE;
            ca.colorBlendOp = blend_op((uint32_t)b.get_COLOR_COMB_FCN());
            ca.srcColorBlendFactor = blend_factor((uint32_t)b.get_COLOR_SRCBLEND());
            ca.dstColorBlendFactor = blend_factor((uint32_t)b.get_COLOR_DSTBLEND());
            if (b.get_SEPARATE_ALPHA_BLEND()) {
                ca.alphaBlendOp = blend_op((uint32_t)b.get_ALPHA_COMB_FCN());
                ca.srcAlphaBlendFactor = blend_factor((uint32_t)b.get_ALPHA_SRCBLEND());
                ca.dstAlphaBlendFactor = blend_factor((uint32_t)b.get_ALPHA_DSTBLEND());
            } else {
                ca.alphaBlendOp = ca.colorBlendOp;
                ca.srcAlphaBlendFactor = ca.srcColorBlendFactor;
                ca.dstAlphaBlendFactor = ca.dstColorBlendFactor;
            }
        }
    }
    // without independent blending every attachment must use the same state
    if (!R.features.independentBlend && firstUsed >= 0)
        for (uint32_t i = 0; i < colorCount; i++) d->blend[i] = d->blend[firstUsed];
    if (const uint32_t slot = hud_cov_slot(st)) d->blend[slot % kTwinSlot] = slot & kTwinSlot ? d->blend[0] : coverage_blend(d->blend[0]);
    {
        const uint32_t rop = (st.colorControl >> 16) & 0xFF;
        if (rop != 0xCC) {
            VkLogicOp op;
            if (logic_op_of(rop, op) && R.features.logicOp) {
                d->cb.logicOpEnable = VK_TRUE;
                d->cb.logicOp = op;
            } else {
                static std::atomic<uint64_t> dropped{0};
                if (dropped++ < 8) LOG("[gfx] color logic op %02X not applied (known %d, feature %d)", rop, (int)logic_op_of(rop, op), (int)R.features.logicOp);
            }
        }
    }
    d->cb.attachmentCount = colorCount;
    d->cb.pAttachments = d->blend;
    d->dyn[0] = VK_DYNAMIC_STATE_VIEWPORT;
    d->dyn[1] = VK_DYNAMIC_STATE_SCISSOR;
    d->dyn[2] = VK_DYNAMIC_STATE_DEPTH_BIAS;
    d->dyn[3] = VK_DYNAMIC_STATE_BLEND_CONSTANTS;
    d->dyn[4] = VK_DYNAMIC_STATE_STENCIL_COMPARE_MASK;
    d->dyn[5] = VK_DYNAMIC_STATE_STENCIL_WRITE_MASK;
    d->dyn[6] = VK_DYNAMIC_STATE_STENCIL_REFERENCE;
    d->dyn[7] = VK_DYNAMIC_STATE_LINE_WIDTH;
    d->dy.dynamicStateCount = 8;
    d->dy.pDynamicStates = d->dyn;
    d->pi.stageCount = (noPs ? 1 : 2) + (gsMod ? 1 : 0);
    d->pi.pStages = d->stages;
    d->pi.pVertexInputState = &d->vi;
    d->pi.pInputAssemblyState = &d->ia;
    d->pi.pViewportState = &d->vp;
    d->pi.pRasterizationState = &d->rs;
    d->pi.pMultisampleState = &d->ms;
    d->pi.pDepthStencilState = &d->ds;
    d->pi.pColorBlendState = &d->cb;
    d->pi.pDynamicState = &d->dy;
    d->pi.layout = pl->layout;
    d->pi.renderPass = get_render_pass(st.pass);

    if (g_slow_pipelines.on() && !gsMod && !hud_cov_slot(st)) {
        const uint64_t content = pipeline_content(*d, vm, pm);
        auto [same, isNew] = g_pipelines_by_content.emplace(content, pl);
        if (!isNew) {
            Pipeline* made = same->second;
            made->users++;
            made->lastUse = R.frame;
            delete pl;
            g_pipelines[h] = made;
            g_pipe_hot.put(h, made);
            g_pipelines_shared++;
            note_cached_pipeline(cached_content(regs, vs, ps, fsKey, st));
            return pipeline_usable(made) ? made : nullptr;
        }
        pl->content = content;
    }

    static std::unordered_set<uint64_t> pairs;
    const Module* const pair[] = {vm, pm};
    const bool newPair = pairs.insert(hash_bytes(pair, sizeof pair)).second, newShader = !vm->built || (pm && !pm->built);
    vm->built = true;
    if (pm) pm->built = true;
    const BuiltKind kind = newShader ? kNewShader : newPair ? kNewPair : kKnownPair;
    const uint64_t known = gsMod || hud_cov_slot(st) ? 0 : cached_content(regs, vs, ps, fsKey, st);
    auto build = [pl, d, vsKey = vs->key, psKey = noPs ? 0ull : ps->key, vm, pm, noPs, early, kind, known] {
        if (early) {
            if (vm->state.load(std::memory_order_acquire) != CS_READY || (pm && pm->state.load(std::memory_order_acquire) != CS_READY)) {
                pl->status.store(CS_FAILED, std::memory_order_release);
                compile_done();
                return;
            }
            d->stages[0].module = vm->module;
            if (!noPs && !d->stages[1].module) d->stages[1].module = pm->module;
        }
        if (compile_journal::left_out(compile_journal::kPipeline, pl->recipe)) {
            static std::atomic<int> logged{0};
            if (logged++ < 8) LOG("[gfx] pipeline %016llx left out (it crashed while compiling)", (unsigned long long)pl->recipe);
            pl->status.store(CS_FAILED, std::memory_order_release);
            compile_done();
            return;
        }
        auto t0 = std::chrono::steady_clock::now();
        VkResult r;
        {
            compile_journal::Scope journal(compile_journal::kPipeline, pl->recipe);
            r = create_graphics_pipeline(&d->pi, &pl->pipeline);
        }
        const auto took = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count();
        g_t_pipeline_us += (uint64_t)took;
        g_built[kind].add((uint64_t)took);
        if (g_slow_pipelines.add(took / 1000.0f)) {
            more_workers();
            LOG("[gfx] this driver takes %.0f ms for a new pipeline: draws no longer wait for theirs one by one", g_slow_pipelines.average());
        }
        if (r != VK_SUCCESS) LOG("[gfx] pipeline creation failed: VkResult %d", (int)r);
        if (r != VK_SUCCESS && !recoverable_pipeline_failure(r)) VK_CHECK(r);
        if (r == VK_SUCCESS) {
            g_pipelines_created++;
            if (known) note_cached_pipeline(known);
            rec::crumb_pipeline(pl->pipeline, vsKey, psKey);
        }
        pl->status.store(r == VK_SUCCESS ? CS_READY : CS_FAILED, std::memory_order_release);
        compile_done();
    };
    if (g_sync_shaders) {
        build();
        return pl->status == CS_READY ? pl : nullptr;
    }
    g_compiles_in_flight++;
    pl->ahead = g_cache_replaying;
    std::function<void()> job = [build] {
        build();
        g_compiles_in_flight--;
    };
    bool waits = false;
    if (early) {
        std::lock_guard<std::mutex> lk(g_compile_m);
        WaitingBuild waiting = pm ? WaitingBuild{{&vm->state, &pm->state}, job, pl} : WaitingBuild{{&vm->state, nullptr}, job, pl};
        waits = !waiting.ready();
        if (waits) g_waiting_builds.push_back(std::move(waiting));
    }
    if (!waits) push_job(std::move(job), pl, !g_cache_replaying, g_slow_pipelines.on());
    return pipeline_usable(pl) ? pl : nullptr;
}

// ---------------------------------------------------------------- samplers and textures
static std::unordered_map<uint64_t, VkSampler> g_samplers;
static HotCache<VkSampler, 64> g_samplers_hot;

static VkSamplerAddressMode address_mode(uint32_t c) {
    switch (c) {
    case 0: return VK_SAMPLER_ADDRESS_MODE_REPEAT;
    case 1: return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
    case 2: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    case 3:
        if (!R.mirrorClampToEdge) {
            static std::atomic<int> mirrored{0}; int n = ++mirrored;
            if (n == 1 || n == 10 || n == 100)
                LOG("[gfx] mirror-once sampler on a device without mirror-clamp-to-edge: %d axes degraded to mirrored repeat", n); }
        return R.mirrorClampToEdge ? VK_SAMPLER_ADDRESS_MODE_MIRROR_CLAMP_TO_EDGE : VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
    default: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    }
}

static std::atomic<bool> g_aniso{false};
bool aniso_enabled() { return g_aniso.load(std::memory_order_relaxed); }
void set_aniso(bool v) { g_aniso = v; LOG("[gfx] anisotropic filtering %s", v ? "on" : "off"); }

// allowAniso: the bound texture is a real mipmapped asset (not a buffer the GPU rendered); the game also
// reads its screen-sized lighting/occlusion buffers through mip-filtering samplers, and anisotropy there
// blurs the screen-space effects
// pack: the mod packs' texture rules for the bound texture (packs.h; anisotropy, LOD bias), or null
static VkSampler get_sampler(const uint32_t* w, bool allowAniso = false, bool integer = false, bool linearSupported = true,
                             const packs::TextureOverride* pack = nullptr, bool letters = false) {
    LATTE_SQ_TEX_SAMPLER_WORD0_0 w0;
    LATTE_SQ_TEX_SAMPLER_WORD1_0 w1;
    memcpy(&w0, &w[0], 4);
    memcpy(&w1, &w[1], 4);
    const bool compare = (uint32_t)w0.get_DEPTH_COMPARE_FUNCTION() != 0;
    const bool nearestOnly = sampler_nearest_only(integer, compare, linearSupported);
    const bool anisoForce = allowAniso && aniso_enabled() && !nearestOnly && !(pack && pack->anisotropy >= 0);
    uint64_t h = hash_bytes(w, 12) ^ (anisoForce ? 0x5A5A5A5A5A5A5A5Aull : 0) ^ (nearestOnly ? 0x4E4E4E4E00000000ull : 0) ^
                 (integer ? 0x494E544F00000000ull : 0) ^ (letters ? 0x4C45545445525300ull : 0);
    if (pack) {
        const int32_t f[5] = {pack->anisotropy, pack->hasLodBias, pack->hasRelativeLodBias, pack->lodBias, pack->relativeLodBias};
        h = hash_bytes(f, sizeof f, h);
    }
    if (VkSampler* hot = g_samplers_hot.find(h)) return *hot;
    if (auto it = g_samplers.find(h); it != g_samplers.end()) {
        g_samplers_hot.put(h, it->second);
        return it->second;
    }
    VkSamplerCreateInfo d{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    d.addressModeU = address_mode((uint32_t)w0.get_CLAMP_X());
    d.addressModeV = address_mode((uint32_t)w0.get_CLAMP_Y());
    d.addressModeW = address_mode((uint32_t)w0.get_CLAMP_Z());
    // E_XY_FILTER: only POINT (0) and ANISO_POINT (4) are nearest; bilinear/bicubic/aniso-bilinear filter
    auto xy = [](uint32_t f) { return (f == 0 || f == 4) ? VK_FILTER_NEAREST : VK_FILTER_LINEAR; };
    d.magFilter = xy((uint32_t)w0.get_XY_MAG_FILTER());
    d.minFilter = xy((uint32_t)w0.get_XY_MIN_FILTER());
    uint32_t mip = (uint32_t)w0.get_MIP_FILTER();
    d.mipmapMode = mip >= 2 ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
    float maxAniso = 1.0f;
    uint32_t anisoRatio = (uint32_t)w0.get_MAX_ANISO_RATIO();
    if (pack && pack->anisotropy >= 0) anisoRatio = (uint32_t)pack->anisotropy;  // a pack's level instead of the game's
    if (anisoRatio) maxAniso = (float)std::min(1u << anisoRatio, 16u);
    if (anisoForce && mip != 0 && d.minFilter == VK_FILTER_LINEAR && (uint32_t)w0.get_DEPTH_COMPARE_FUNCTION() == 0) maxAniso = 16;
    if (maxAniso > 1.0f && R.features.samplerAnisotropy) {
        d.anisotropyEnable = VK_TRUE;
        d.maxAnisotropy = std::min(maxAniso, R.props.limits.maxSamplerAnisotropy);
    }
    if (anisoForce) {  // shows the option reaches the GPU (the first few samplers it changes)
        static std::atomic<int> forced{0};
        int n = ++forced;
        if (n == 1 || n == 10 || n == 100)
            LOG("[gfx] anisotropic filtering: %d texture samplers at %gx", n, d.anisotropyEnable ? d.maxAnisotropy : 1.0f);
    }
    if (mip == 0) {  // not mipmapped: base level only
        d.minLod = 0;
        d.maxLod = 0.25f;
    } else {
        d.minLod = w1.get_MIN_LOD() / 64.0f;
        d.maxLod = std::max(d.minLod, w1.get_MAX_LOD() / 64.0f);
    }
    int bias = (int)w1.get_LOD_BIAS();
    if (pack && (pack->hasLodBias || pack->hasRelativeLodBias)) {
        if (pack->hasRelativeLodBias) bias += pack->relativeLodBias;
        if (pack->hasLodBias) bias = pack->lodBias;
    }
    const float lim = R.props.limits.maxSamplerLodBias;
    d.mipLodBias = std::clamp(bias / 64.0f, -lim, lim);
    if (pack) {  // shows the rules reach the GPU (the first few samplers they change)
        static std::atomic<int> changed{0};
        int n = ++changed;
        if (n <= 3 || n == 100)
            LOG("[gfx] mod pack texture rule: sampler %d at %gx anisotropy, LOD bias %+.2f", n, d.anisotropyEnable ? d.maxAnisotropy : 1.0f,
                d.mipLodBias);
    }
    uint32_t border = (uint32_t)w0.get_BORDER_COLOR_TYPE();
    d.borderColor = border == 1 ? VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK
                  : border == 2 ? VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE
                                : VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
    if (uint32_t cmp = (uint32_t)w0.get_DEPTH_COMPARE_FUNCTION()) {
        d.compareEnable = VK_TRUE;
        d.compareOp = compare_op(cmp);
    }
    if (integer) d.borderColor = VkBorderColor((uint32_t)d.borderColor + 1);
    if (letters) {
        d.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        d.minLod = 0;
        d.maxLod = 1;
        d.mipLodBias = -1;
    }
    restrict_sampler_filtering(d, nearestOnly);
    VkSampler s;
    VK_CHECK(vkCreateSampler(R.device, &d, nullptr, &s));
    g_samplers[h] = s;
    return s;
}

// the view type a decompiled shader declares for a texture unit (see LatteDecompilerEmitGLSLHeader.hpp)
static VkImageViewType shader_view_type(Latte::E_DIM dim) {
    switch (dim) {
    case E_DIM::DIM_1D: return VK_IMAGE_VIEW_TYPE_1D;
    case E_DIM::DIM_1D_ARRAY: return VK_IMAGE_VIEW_TYPE_1D_ARRAY;
    case E_DIM::DIM_3D: return VK_IMAGE_VIEW_TYPE_3D;
    case E_DIM::DIM_CUBEMAP: return VK_IMAGE_VIEW_TYPE_CUBE_ARRAY;  // samplerCubeArray
    case E_DIM::DIM_2D_ARRAY: case E_DIM::DIM_2D_ARRAY_MSAA: return VK_IMAGE_VIEW_TYPE_2D_ARRAY;
    default: return VK_IMAGE_VIEW_TYPE_2D;
    }
}

static VkImageView null_texture(VkImageViewType type) {
    static std::unordered_map<int, VkImageView> cache;
    static std::vector<Image*> images;
    auto it = cache.find((int)type);
    if (it != cache.end()) return it->second;
    auto* img = new Image();
    images.push_back(img);
    VkImageType it_ = type == VK_IMAGE_VIEW_TYPE_1D || type == VK_IMAGE_VIEW_TYPE_1D_ARRAY ? VK_IMAGE_TYPE_1D
                    : type == VK_IMAGE_VIEW_TYPE_3D                                       ? VK_IMAGE_TYPE_3D
                                                                                          : VK_IMAGE_TYPE_2D;
    bool cube = type == VK_IMAGE_VIEW_TYPE_CUBE || type == VK_IMAGE_VIEW_TYPE_CUBE_ARRAY;
    uint32_t layers = cube ? 6 : 1;
    if (!create_image(*img, it_, type, VK_FORMAT_R8G8B8A8_UNORM, 1, 1, 1, layers, 1,
                      VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, cube, false, false))
        fatal("cannot create a placeholder texture");
    prepare(*img, Use::COPY_DST);
    VkClearColorValue zero{};
    VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, layers};
    vkCmdClearColorImage(command_buffer(), img->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zero, 1, &range);
    prepare(*img, Use::SAMPLED);
    VkImageView v = make_view(*img, type, 0, layers, {}, VK_IMAGE_ASPECT_COLOR_BIT);
    if (!v) fatal("cannot create a placeholder texture view");
    cache[(int)type] = v;
    return v;
}

// image view with the shader's expected type and the resource's component swizzle; null if the
// image can't be viewed that way
struct CachedView {
    VkImage image;
    VkImageView view;
};
static std::unordered_map<uint64_t, CachedView> g_views;
static HotCache<VkImageView, 1024> g_views_hot;  // the frame's views first; cleared with g_views' erasures

static VkImageView texture_view(Surface* s, Image& img, VkImageViewType type, const uint32_t* words) {
    LATTE_SQ_TEX_RESOURCE_WORD1_N w1;
    LATTE_SQ_TEX_RESOURCE_WORD4_N w4;
    memcpy(&w1, &words[1], 4);
    memcpy(&w4, &words[4], 4);
    uint32_t sel[4];
    texture_swizzle::components(LatteTexture_ReconstructGX2Format(w1, w4), words[4], sel);
    if (s->fmt.depth) sel[0] = 0, sel[1] = 1, sel[2] = 2, sel[3] = 3;  // depth: shaders read .x
    uint64_t key = (uint64_t)(uintptr_t)img.image ^ ((uint64_t)type << 56) ^ ((uint64_t)(sel[0] | sel[1] << 4 | sel[2] << 8 | sel[3] << 12) << 40);
    if (VkImageView* hv = g_views_hot.find(key)) return *hv;
    auto it = g_views.find(key);
    if (it != g_views.end()) {
        g_views_hot.put(key, it->second.view);
        return it->second.view;
    }
    uint32_t layers = 0;
    switch (type) {
    case VK_IMAGE_VIEW_TYPE_1D: if (img.type == VK_IMAGE_TYPE_1D) layers = 1; break;
    case VK_IMAGE_VIEW_TYPE_1D_ARRAY: if (img.type == VK_IMAGE_TYPE_1D) layers = img.layers; break;
    case VK_IMAGE_VIEW_TYPE_3D: if (img.type == VK_IMAGE_TYPE_3D) layers = 1; break;
    case VK_IMAGE_VIEW_TYPE_2D: if (img.type == VK_IMAGE_TYPE_2D) layers = 1; break;
    case VK_IMAGE_VIEW_TYPE_2D_ARRAY: if (img.type == VK_IMAGE_TYPE_2D) layers = img.layers; break;
    case VK_IMAGE_VIEW_TYPE_CUBE_ARRAY:
        if (img.type == VK_IMAGE_TYPE_2D && img.cube && img.layers >= 6) {
            layers = img.layers / 6 * 6;
            if (!R.features.imageCubeArray) { type = VK_IMAGE_VIEW_TYPE_CUBE; layers = 6; }
        }
        break;
    default: break;
    }
    VkImageView v = VK_NULL_HANDLE;
    if (layers) {
        static const VkComponentSwizzle sw[8] = {VK_COMPONENT_SWIZZLE_R, VK_COMPONENT_SWIZZLE_G, VK_COMPONENT_SWIZZLE_B,
                                                 VK_COMPONENT_SWIZZLE_A, VK_COMPONENT_SWIZZLE_ZERO, VK_COMPONENT_SWIZZLE_ONE,
                                                 VK_COMPONENT_SWIZZLE_ZERO, VK_COMPONENT_SWIZZLE_ZERO};
        VkComponentMapping cm{sw[sel[0] & 7], sw[sel[1] & 7], sw[sel[2] & 7], sw[sel[3] & 7]};
        if (s->fmt.depth) cm = {};
        v = make_view(img, type, 0, layers, cm, s->fmt.depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT);
    }
    if (!v) {
        static int warned = 0;
        if (warned++ < 10)
            LOG("[gfx] texture view failed: %ux%u vk format %d image type %d -> view type %d", s->width, s->height, (int)img.format,
                (int)img.type, (int)type);
    }
    g_views[key] = {img.image, v};
    g_views_hot.put(key, v);
    return v;
}

// Graphics > Picture quality > bloom strength (percent; 100 is the original game)
static std::atomic<int> g_bloom_pct{100};
int bloom_strength() { return g_bloom_pct.load(std::memory_order_relaxed); }
void set_bloom_strength(int pct) { g_bloom_pct = std::clamp(pct, 0, 100); LOG("[gfx] bloom strength %d%%", g_bloom_pct.load()); }
// Graphics > Picture quality > shadows: 2 = both of the game's sun shadow maps, 1 = the far one is not
// drawn at all, 0 = neither (for weaker GPUs)
static std::atomic<int> g_shadows{2};
int shadows() { return g_shadows.load(std::memory_order_relaxed); }
void set_shadows(int v) { g_shadows = std::clamp(v, 0, 2); LOG("[gfx] shadows: %s", v >= 2 ? "all" : v == 1 ? "near only" : "off"); }

static std::atomic<bool> g_depth_of_field{true};
bool depth_of_field() { return g_depth_of_field.load(std::memory_order_relaxed); }
void set_depth_of_field(bool v) { g_depth_of_field = v; LOG("[gfx] depth of field %s", v ? "on" : "off"); }

static std::atomic<bool> g_edge_smoothing{true};
bool edge_smoothing() { return g_edge_smoothing.load(std::memory_order_relaxed); }
void set_edge_smoothing(bool v) { g_edge_smoothing = v; LOG("[gfx] edge smoothing %s", v ? "on" : "off"); }

static std::atomic<bool> g_fast_shaders{!getenv("PAINTSPLASH_SAFE_MODE") && getenv("PAINTSPLASH_FAST_SHADERS") && atoi(getenv("PAINTSPLASH_FAST_SHADERS")) != 0};
bool fast_shaders() { return g_fast_shaders.load(std::memory_order_relaxed); }
void set_fast_shaders(bool v) {
    g_fast_shaders.store(v, std::memory_order_relaxed);
    LOG("[gfx] faster shaders %s", v ? "on" : "off");
}

static bool effect_off(const uint32_t* regs, game_effects::Effect effect) {
    switch (effect) {
    case game_effects::DEPTH_OF_FIELD: return !depth_of_field();
    case game_effects::EDGE_SMOOTHING:
        return !edge_smoothing() && game_effects::rewrites_own_picture(regs[mmCB_COLOR0_BASE], &regs[REGADDR::SQ_TEX_RESOURCE_WORD0_N_PS]);
    default: return false;
    }
}

static bool skip_shadow(const uint32_t* regs, const Shader* ps, const Surface* target) {
    using Maps = game_effects::ShadowMaps;
    static Maps maps;
    uint32_t units = 0;
    for (uint8_t i = 0; i < ps->dec->textureUnitListCount; i++) units |= 1u << ps->dec->textureUnitList[i];
    if ((units >> Maps::kNearUnit & 1) && (units >> Maps::kFarUnit & 1)) {
        const uint32_t* textures = &regs[REGADDR::SQ_TEX_RESOURCE_WORD0_N_PS];
        maps.learn(&textures[Maps::kNearUnit * 7], &textures[Maps::kFarUnit * 7]);
    }
    return target && target->width == Maps::kSize && target->height == Maps::kSize && maps.skip_target(target->addr, R.frame, shadows() > 0);
}

static std::vector<std::pair<Surface*, Surface*>> g_feedback_swaps;

struct CopySwap {
    Image *target, *copy;
    Image::UnreadCopy unread;
};
static std::vector<CopySwap> g_copy_swaps;

struct FeedbackSwapScope {
    ~FeedbackSwapScope() {
        for (auto [s, copy] : g_feedback_swaps) swap_images(s->img, copy->img);
        g_feedback_swaps.clear();
        for (const CopySwap& c : g_copy_swaps) {
            swap_images(*c.target, *c.copy);
            c.copy->unreadCopy = c.unread;
            c.copy->contents = c.target->contents;
        }
        g_copy_swaps.clear();
    }
};

bool interchangeable(const Image& a, const Image& b) {
    return a.image && b.image && a.type == b.type && a.format == b.format && a.usage == b.usage && a.cube == b.cube &&
           a.width == b.width && a.height == b.height && a.depth == 1 && b.depth == 1 && a.layers == 1 && b.layers == 1 &&
           a.mips == 1 && b.mips == 1;
}

static bool g_copy_read_too = false;

bool depth_read_while_attached(VkFormat f) {
    return R.props.vendorID == 0x10DE || f == VK_FORMAT_D32_SFLOAT_S8_UINT;
}

static bool take_copied_target(Image& target, Image& copy) {
    if (!copy.contents || copy.contents != target.contents || !copy.unreadCopy.commands || copy.unreadCopy.commands != R.cmdSerial ||
        !interchangeable(target, copy))
        return false;
    if (g_color_copy.waits && (&target == &g_color_copy.from->img || &target == &g_color_copy.to->img ||
                               &copy == &g_color_copy.from->img || &copy == &g_color_copy.to->img))
        make_color_copy();
    end_pass();
    g_copy_swaps.push_back({&target, &copy, copy.unreadCopy});
    before_write(copy);
    swap_images(target, copy);
    target.unreadCopy = {};
    target.contents = 0;
    return true;
}

// a copy of `s` taken now, for sampling while `s` is a bound attachment (Vulkan forbids reading an
// attachment of the current render pass as a texture)
static Surface* feedback_copy(Surface* s, bool replaced) {
    if (replaced && g_game_copy.first == s && !g_copy_read_too && take_copied_target(s->img, g_game_copy.second->img)) return g_game_copy.second;
    if (!s->feedbackCopy) {
        auto* c = new Surface();
        c->width = s->width;
        c->height = s->height;
        c->slices = s->slices;
        c->mips = s->img.mips;  // (a picture with its mip chain in place: all of it)
        c->format = s->format;
        c->dim = s->dim;
        c->tileMode = s->tileMode;
        c->isDepth = s->isDepth;
        c->fmt = s->fmt;
        c->gpuWritten = true;
        if (!create_surface_image(c, true)) { delete c; return nullptr; }
        s->feedbackCopy = c;
    }
    const ProfName name("read while drawn into", s->addr);
    Surface* c = s->feedbackCopy;
    c->knownFinite = s->knownFinite;
    if (replaced && interchangeable(s->img, c->img)) {
        if (g_color_copy.waits && (s == g_color_copy.from || s == g_color_copy.to)) make_color_copy();
        end_pass();
        swap_images(s->img, c->img);
        g_feedback_swaps.emplace_back(s, c);
        return c;
    }
    prepare(s->img, Use::COPY_SRC);
    prepare(c->img, Use::COPY_DST);
    VkImageCopy r[16]{};
    const uint32_t levels = std::min({s->img.mips, c->img.mips, 16u});
    for (uint32_t l = 0; l < levels; l++) {
        r[l].srcSubresource = {s->img.aspect, l, 0, std::min(s->img.layers, c->img.layers)};
        r[l].dstSubresource = {c->img.aspect, l, 0, std::min(s->img.layers, c->img.layers)};
        r[l].extent = {std::max(std::min(s->img.width, c->img.width) >> l, 1u), std::max(std::min(s->img.height, c->img.height) >> l, 1u), 1};
    }
    vkCmdCopyImage(command_buffer(), s->img.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, c->img.image,
                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, levels, r);
    return c;
}

// textures of one stage, resolved before the render pass begins
// image pixels per guest pixel of a rescaled surface, x and y: the image's size over the guest's,
// not rscale, as the image sizes are rounded. With the product, a full-target viewport ended half
// a pixel short where the size rounds up at .5 (160x90 at 1.25x: 112.5 of 113 rows, 80x45 at 1.10x:
// 49.5 of 50); the last row's centre lies on the edge and was never drawn, kept old contents, and the
// bloom spread it into the blue haze along the bottom edge (Adreno 640, 1.50x at start, 1.10x)
static float image_scale_x(const Surface* s) {
    return s->rscale == 1.0f && s->ax == 1.0f ? 1.0f : (float)s->img.width / (float)s->width;
}
static float image_scale_y(const Surface* s) {
    return s->rscale == 1.0f && s->ay == 1.0f ? 1.0f : (float)s->img.height / (float)s->height;
}

struct StageTextures {
    VkImageView view[LATTE_NUM_MAX_TEX_UNITS];
    VkSampler sampler[LATTE_NUM_MAX_TEX_UNITS];
    float unitScale[LATTE_NUM_MAX_TEX_UNITS];  // by texture unit: resolution scale of the bound surface (x)
    float unitScaleY[LATTE_NUM_MAX_TEX_UNITS]; // ... (y; the image sizes are rounded)
    uint32_t unitW[LATTE_NUM_MAX_TEX_UNITS], unitH[LATTE_NUM_MAX_TEX_UNITS];  // ... its guest size (0: none)
    Image* sampled[LATTE_NUM_MAX_TEX_UNITS];   // by binding: the image to prepare for sampling (prepare_sampled)
    Surface* surf[LATTE_NUM_MAX_TEX_UNITS];    // ... and the surface it belongs to (note_pass_reads)
    int count = 0;
    bool ownTarget = false;                    // the draw reads what it draws into (a copy made for each such draw)
};

static bool pass_prefetch_on() {
    static const bool on = !getenv("PAINTSPLASH_PASS_PREFETCH") || atoi(getenv("PAINTSPLASH_PASS_PREFETCH")) != 0;
    return on;
}
struct PassRead {
    uint32_t addr, width, height, format;
    VkPipelineStageFlags stages;
    uint64_t lastFrame;
};
static std::unordered_map<uint64_t, std::vector<PassRead>> g_pass_reads;
static uint64_t g_pass_prefetched = 0, g_pass_splits_seen = 0;

static uint64_t pass_signature(Surface* const* colors, Surface* depth, uint32_t w, uint32_t h) {
    uint32_t key[11] = {};
    for (int i = 0; i < 8; i++) key[i] = colors[i] ? colors[i]->addr ^ colors[i]->format << 1 : 0;
    key[8] = depth ? depth->addr : 0;
    key[9] = w;
    key[10] = h;
    return hash_bytes(key, sizeof key);
}

// the surface a texture was found as (not a private copy: feedback, mip chain)
static bool primary_surface(const Surface* s) {
    if (!s || !s->addr) return false;
    auto range = R.surfaces.equal_range(s->addr);
    for (auto it = range.first; it != range.second; ++it)
        if (it->second.get() == s) return true;
    return false;
}

// a draw in the open pass is about to sample these: the ones not yet readable by `stages` will end it
static void note_pass_reads(const StageTextures& t, VkPipelineStageFlags stages) {
    if (!R.pass || !pass_prefetch_on()) return;
    for (int i = 0; i < t.count; i++) {
        Image* im = t.sampled[i];
        Surface* s = t.surf[i];
        if (!im || !s || im != &s->img) continue;
        if (!im->pendingClear.on && im->use == Use::SAMPLED && (im->readStages & stages) == stages) continue;
        bool attached = s == R.passDepth;
        for (int c = 0; c < 8 && !attached; c++) attached = R.passColor[c] == s;
        if (attached || !primary_surface(s)) continue;
        auto& v = g_pass_reads[pass_signature(R.passColor, R.passDepth, R.passWidth, R.passHeight)];
        bool found = false;
        for (auto& r : v)
            if (r.addr == s->addr && r.width == s->width && r.height == s->height && r.format == s->format) {
                r.lastFrame = R.frame;
                r.stages |= stages;
                found = true;
            }
        if (!found && v.size() < 16) v.push_back({s->addr, s->width, s->height, s->format, stages, R.frame});
        g_pass_splits_seen++;
        DLOG("[pass] texture %08X %ux%u first read in the pass (use %d): ready before it next time", s->addr, s->width, s->height,
             (int)im->use);
    }
}

// the pass about to begin: the textures it read last time, readable by those stages now
static void prefetch_pass_reads(Surface* const* colors, Surface* depth, uint32_t w, uint32_t h) {
    if (!pass_prefetch_on() || g_pass_reads.empty()) return;
    auto it = g_pass_reads.find(pass_signature(colors, depth, w, h));
    if (it == g_pass_reads.end()) return;
    auto& v = it->second;
    for (size_t k = 0; k < v.size();) {
        PassRead& r = v[k];
        if (R.frame - r.lastFrame > 120) {  // not read there for 4 s: forgotten
            v[k] = v.back();
            v.pop_back();
            continue;
        }
        k++;
        auto range = R.surfaces.equal_range(r.addr);
        for (auto si = range.first; si != range.second; ++si) {
            Surface* s = si->second.get();
            if (s->width != r.width || s->height != r.height || s->format != r.format || !s->img.image) continue;
            if (s == depth || (!s->img.pendingClear.on && s->img.use == Use::SAMPLED && (s->img.readStages & r.stages) == r.stages)) continue;
            bool attached = false;
            for (int c = 0; c < 8 && !attached; c++) attached = colors[c] == s;
            if (attached) continue;
            prepare_read(s->img, r.stages);
            g_pass_prefetched++;
        }
    }
}

static void prepare_sampled(StageTextures& t, bool vertex, const Image* attached = nullptr) {
    for (int i = 0; i < t.count; i++)
        if (t.sampled[i] && t.sampled[i] != attached) prepare_read(*t.sampled[i], vertex ? VK_PIPELINE_STAGE_VERTEX_SHADER_BIT : VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
}

// Linear filtering where the format supports it (depth formats often don't: D32_SFLOAT on the Adreno
// 640 with Qualcomm's driver v502; found by the validation layer)
static bool filters_linear(VkFormat f) {
    static std::unordered_map<uint32_t, bool> known;  // render thread
    static int8_t core[256];
    const uint32_t id = (uint32_t)f;
    if (id < 256 && core[id]) return core[id] > 0;
    auto it = known.find(id);
    if (it != known.end()) return it->second;
    VkFormatProperties fp;
    vkGetPhysicalDeviceFormatProperties(R.pd, f, &fp);
    bool ok = (fp.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT) != 0;
    if (!ok) LOG("[gfx] format %d can't be filtered linearly: its textures are point sampled", (int)f);
    if (id < 256) core[id] = ok ? 1 : -1;
    else known.emplace(id, ok);
    return ok;
}

static uint64_t g_set_cache_epoch = 0;
static uint64_t g_post_sh_epoch = 1;
struct TexUnitCache {
    uint32_t tw[7] = {}, sw[3] = {};
    uint32_t dim = 0, reach = 0;
    bool depthCmp = false, aniso = false, valid = false;
    uint64_t frame = ~0ull, writeSeq = ~0ull, invalGen = ~0ull, setEpoch = ~0ull, swapGen = ~0ull;
    size_t surfaces = 0;
    Surface* s = nullptr;
    Image* sampled = nullptr;
    VkImageView view = VK_NULL_HANDLE;
    VkSampler sampler = VK_NULL_HANDLE;
    float scaleX = 1.0f, scaleY = 1.0f;
    uint32_t w = 0, h = 0;
};
constexpr uint32_t kTexUnitCacheWays = 8;
static TexUnitCache g_tex_unit_cache[2][LATTE_NUM_MAX_TEX_UNITS][kTexUnitCacheWays];
static uint8_t g_tex_unit_next[2][LATTE_NUM_MAX_TEX_UNITS];

static void resolve_textures(const uint32_t* regs, Shader* sh, bool vertex, Surface* const* colors, Surface* depth, uint32_t replaced,
                             StageTextures& out) {
    LatteDecompilerShader* dec = sh->dec;
    auto& rm = dec->resourceMapping;
    const uint32_t texBase = vertex ? REGADDR::SQ_TEX_RESOURCE_WORD0_N_VS : REGADDR::SQ_TEX_RESOURCE_WORD0_N_PS;
    const uint32_t samplerBase = vertex ? SAMPLER_BASE_INDEX_VERTEX : SAMPLER_BASE_INDEX_PIXEL;
    if (sh->gatherUnits || !dec->uniform.list_ufTexRescale.empty() || g_check_draws) {
        for (int u = 0; u < LATTE_NUM_MAX_TEX_UNITS; u++) {
            out.unitScale[u] = out.unitScaleY[u] = 1.0f;
            out.unitW[u] = out.unitH[u] = 0;
        }
    }
    out.count = rm.getTextureCount();
    out.ownTarget = false;
    static const uint32_t kDefaultSampler[3] = {};
    const bool cacheOk = !g_check_draws && !replaced && !log_this_frame();
    const uint32_t depthCopyTo = g_depth_copy.waits ? g_depth_copy.to->addr : ~0u;
    const uint32_t colorCopyTo = g_color_copy.waits ? g_color_copy.to->addr : ~0u;
    const uint64_t curWriteSeq = write_seq();
    const size_t curSurfaces = R.surfaces.size();
    const bool curAniso = aniso_enabled();
    const int stageIdx = vertex ? 0 : 1;
    int maxColor = 0;
    for (int c = 0; c < 8; c++)
        if (colors[c]) maxColor = c + 1;
    for (sint32 i = 0; i < rm.getTextureCount(); i++) {
        out.view[i] = VK_NULL_HANDLE;
        out.sampler[i] = VK_NULL_HANDLE;
        out.sampled[i] = nullptr;
        out.surf[i] = nullptr;
        sint32 unit = rm.getRelativeTextureUnitFromRelativeBindingPoint(i);
        if (unit < 0) continue;
        const uint32_t* tw = &regs[texBase + unit * 7];
        uint32_t samplerIdx = dec->textureUnitSamplerAssignment[unit];
        if (samplerIdx >= LATTE_NUM_MAX_TEX_UNITS) samplerIdx = LATTE_NUM_MAX_TEX_UNITS;
        const uint32_t* sw = samplerIdx < LATTE_NUM_MAX_TEX_UNITS ? &regs[REGADDR::SQ_TEX_SAMPLER_WORD0_0 + (samplerIdx + samplerBase) * 3]
                                                                 : kDefaultSampler;
        const uint32_t texAddr = tw[2] << 8;
        const bool copyTarget = (g_depth_copy.waits && texAddr == depthCopyTo) || (g_color_copy.waits && texAddr == colorCopyTo);
        if (cacheOk && !copyTarget) {
            const uint32_t dim = (uint32_t)dec->textureUnitDim[unit];
            const bool depthCmp = dec->textureUsesDepthCompare[unit];
            bool hit = false;
            for (uint32_t way = 0; way < kTexUnitCacheWays; way++) {
                const TexUnitCache& uc = g_tex_unit_cache[stageIdx][unit][way];
                if (!uc.valid || uc.tw[2] != tw[2] || uc.sw[0] != sw[0] || uc.frame != R.frame ||
                    !uc.s || uc.s->evicted || uc.s == depth ||
                    (uc.s->gpuWritten ? uc.writeSeq != curWriteSeq : uc.invalGen != g_inval_gen) ||
                    uc.surfaces != curSurfaces || uc.setEpoch != g_set_cache_epoch || uc.swapGen != g_image_swap_gen ||
                    uc.aniso != curAniso || uc.dim != dim || uc.depthCmp != depthCmp ||
                    memcmp(uc.tw, tw, sizeof uc.tw) != 0 || memcmp(uc.sw, sw, sizeof uc.sw) != 0)
                    continue;
                bool attached = false;
                for (int c = 0; c < maxColor; c++) attached |= colors[c] == uc.s;
                if (attached) break;
                out.view[i] = uc.view;
                out.sampler[i] = uc.sampler;
                out.sampled[i] = uc.sampled;
                out.surf[i] = uc.s;
                out.unitScale[unit] = uc.scaleX;
                out.unitScaleY[unit] = uc.scaleY;
                out.unitW[unit] = uc.w;
                out.unitH[unit] = uc.h;
                hit = true;
                if (g_draw_prof) g_dprof.tcHit++;
                break;
            }
            if (hit) continue;
            if (g_draw_prof) g_dprof.tcMiss++;
        } else if (g_draw_prof) {
            g_dprof.tcSkip++;
        }
        uint32_t reach = 16;
        if (samplerIdx < LATTE_NUM_MAX_TEX_UNITS) {
            LATTE_SQ_TEX_SAMPLER_WORD0_0 s0;
            LATTE_SQ_TEX_SAMPLER_WORD1_0 s1;
            memcpy(&s0, &sw[0], 4);
            memcpy(&s1, &sw[1], 4);
            if ((uint32_t)s0.get_MIP_FILTER() == 0) reach = 1;
            else reach = std::max((uint32_t)s1.get_MIN_LOD(), (uint32_t)s1.get_MAX_LOD()) / 64 + 2;
        }
        VkImageViewType type = shader_view_type(dec->textureUnitDim[unit]);
        Surface* s = sampled_texture(tw, dec->textureUsesDepthCompare[unit], reach);
        bool shared = false;
        if (g_depth_copy.waits && s == g_depth_copy.to) {
            shared = g_depth_copy.from == depth;
            if ((rp::enabled() && (vertex || !depth_read_while_attached(g_depth_copy.from->img.format))) || (shared && (vertex || !depth_read_while_attached(depth->img.format)))) {
                make_depth_copy();
                shared = false;
            } else {
                s = g_depth_copy.from;
            }
        }
        if (g_color_copy.waits && s == g_color_copy.to) {
            bool attached = false;
            for (int c = 0; c < 8; c++) attached |= colors[c] == g_color_copy.from;
            if (attached) make_color_copy();
            else s = g_color_copy.from;
        }
        bool wasAttached = false;
        if (s && !shared) {
            bool attached = s == depth;
            bool kept = attached;
            for (int c = 0; c < 8; c++) {
                if (colors[c] != s) continue;
                attached = true;
                kept |= !((replaced >> c) & 1);
            }
            wasAttached = attached;
            out.ownTarget |= attached;
            if (attached) s = feedback_copy(s, !kept);
            else
                for (int c = 0; c < 8; c++)
                    if ((replaced >> (8 + c)) & 1) take_copied_target(colors[c]->img, s->img);
        }
        Image* sharp = s ? sharp_letters(s->letters) : nullptr;
        VkImageView v = s && s->img.image ? texture_view(s, sharp ? *sharp : s->img, type, tw) : VK_NULL_HANDLE;
        DLOG("[draw]   %s tex%u %08X %ux%u fmt %X gpu=%d view=%d smp %08X %08X %08X", vertex ? "VS" : "PS", unit, tw[2] << 8,
             s ? s->width : 0, s ? s->height : 0, s ? s->format : 0, s ? s->gpuWritten : -1, v != VK_NULL_HANDLE,
             regs[REGADDR::SQ_TEX_SAMPLER_WORD0_0 + (std::min<uint32_t>(samplerIdx, 17) + samplerBase) * 3],
             regs[REGADDR::SQ_TEX_SAMPLER_WORD0_0 + (std::min<uint32_t>(samplerIdx, 17) + samplerBase) * 3 + 1],
             regs[REGADDR::SQ_TEX_SAMPLER_WORD0_0 + (std::min<uint32_t>(samplerIdx, 17) + samplerBase) * 3 + 2]);
        if (v) {
            out.sampled[i] = sharp ? sharp : &s->img;  // prepared once the draw's textures are all resolved (prepare_sampled)
            out.surf[i] = s;
            out.unitScale[unit] = image_scale_x(s);
            out.unitScaleY[unit] = image_scale_y(s);
            out.unitW[unit] = s->width;
            out.unitH[unit] = s->height;
        }
        else v = null_texture(type == VK_IMAGE_VIEW_TYPE_CUBE_ARRAY && !R.features.imageCubeArray ? VK_IMAGE_VIEW_TYPE_CUBE : type);
        out.view[i] = v;
        // compare samplers (shadow maps) filter depth by the compare feature, not this one
        const bool integer = s && s->fmt.kind != FormatInfo::FLOAT;
        const bool linearSupported = !s || filters_linear(s->img.format);
        const packs::TextureOverride* pack = s ? packs::texture_override(s->format, s->tileMode, s->width, s->height, s->slices, s->addr) : nullptr;
        out.sampler[i] = get_sampler(sw, s && !s->gpuWritten && s->mips > 1, integer, linearSupported, pack, sharp != nullptr);
        const bool linearGpu = s && s->gpuWritten && (s->tileMode == (uint32_t)Latte::E_HWTILEMODE::TM_LINEAR_GENERAL ||
                                                      s->tileMode == (uint32_t)Latte::E_HWTILEMODE::TM_LINEAR_ALIGNED);
        if (cacheOk && !copyTarget && s && out.surf[i] && !wasAttached && !shared && !linearGpu &&
            (!g_depth_copy.waits || s != g_depth_copy.to) && (!g_color_copy.waits || s != g_color_copy.to)) {
            TexUnitCache& uc = g_tex_unit_cache[stageIdx][unit][g_tex_unit_next[stageIdx][unit]++ & (kTexUnitCacheWays - 1)];
            memcpy(uc.tw, tw, sizeof uc.tw);
            memcpy(uc.sw, sw, sizeof uc.sw);
            uc.dim = (uint32_t)dec->textureUnitDim[unit];
            uc.reach = reach;
            uc.depthCmp = dec->textureUsesDepthCompare[unit];
            uc.aniso = curAniso;
            uc.frame = R.frame;
            uc.writeSeq = write_seq();
            uc.invalGen = g_inval_gen;
            uc.surfaces = R.surfaces.size();
            uc.setEpoch = g_set_cache_epoch;
            uc.swapGen = g_image_swap_gen;
            uc.s = s;
            uc.sampled = out.sampled[i];
            uc.view = out.view[i];
            uc.sampler = out.sampler[i];
            uc.scaleX = out.unitScale[unit];
            uc.scaleY = out.unitScaleY[unit];
            uc.w = out.unitW[unit];
            uc.h = out.unitH[unit];
            uc.valid = true;
        }
    }
}

// Descriptor sets for shaders with dynamic uniform buffers, kept across draws and frames. Everything
// they reference (image views, samplers, transient buffers) lives as long as the renderer.
static std::unordered_map<uint64_t, VkDescriptorSet> g_set_cache;
static HotCache<VkDescriptorSet, 1024> g_set_hot;  // the frame's sets first; cleared with g_set_cache
static gfx::SetPools<VkDescriptorPool> g_set_pools;

static VkDescriptorSet cached_descriptor_set_build(uint64_t key, const Shader* sh, const VkDescriptorImageInfo* images, uint32_t nt,
                                                   const VkDescriptorBufferInfo* buffers, uint32_t nb) {
    if (VkDescriptorSet* hs = g_set_hot.find(key)) return *hs;
    auto it = g_set_cache.find(key);
    if (it != g_set_cache.end()) {
        g_set_hot.put(key, it->second);
        return it->second;
    }
    VkDescriptorSet set = VK_NULL_HANDLE;
    for (int attempt = 0; attempt < 2 && !set; attempt++) {
        if (VkDescriptorPool cur = g_set_pools.current()) {
            VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
            ai.descriptorPool = cur;
            ai.descriptorSetCount = 1;
            ai.pSetLayouts = &sh->dsl;
            if (vkAllocateDescriptorSets(R.device, &ai, &set) == VK_SUCCESS) break;
            set = VK_NULL_HANDLE;
        }
        VkDescriptorPoolSize sizes[] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 8192},
                                        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 8192}};
        VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        pi.maxSets = 2048;
        pi.poolSizeCount = 2;
        pi.pPoolSizes = sizes;
        g_set_pools.add([&] {
            VkDescriptorPool pool;
            VK_CHECK(vkCreateDescriptorPool(R.device, &pi, nullptr, &pool));
            return pool;
        });
    }
    if (!set) fatal("cannot allocate a cached descriptor set");
    VkWriteDescriptorSet writes[LATTE_NUM_MAX_TEX_UNITS + LATTE_NUM_MAX_UNIFORM_BUFFERS + 1];
    uint32_t nw = 0;
    const uint32_t texBase = (uint32_t)sh->dec->resourceMapping.getTextureBaseBindingPoint();
    for (uint32_t i = 0; i < nt; i++) {
        VkWriteDescriptorSet& w = writes[nw++];
        w = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstSet = set;
        w.dstBinding = texBase + i;
        w.descriptorCount = 1;
        w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w.pImageInfo = &images[i];
    }
    for (uint32_t k = 0; k < nb; k++) {
        VkWriteDescriptorSet& w = writes[nw++];
        w = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstSet = set;
        w.dstBinding = sh->activeUbos[k].binding;
        w.descriptorCount = 1;
        w.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
        w.pBufferInfo = &buffers[k];
    }
    vkUpdateDescriptorSets(R.device, nw, writes, 0, nullptr);
    g_set_cache[key] = set;
    g_set_hot.put(key, set);
    return set;
}

// A render target is being replaced by an image of another size (the resolution scale changed):
// forget everything that refers to the old image and free it once the GPU is done with it.
void retire_image(const Image& old) { retire_images({old}); }

void retire_images(const std::vector<Image>& olds) {
    if (olds.empty()) return;
    end_pass();
    std::vector<VkImageView> views;
    std::unordered_set<VkImage> images;
    bool anyAttach = false;
    for (const Image& old : olds) {
        forget_image(old);
        rp::forget_image(old.image);
        images.insert(old.image);
        if (!old.attachViews.empty() || (old.usage & (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT)))
            anyAttach = true;
        for (VkImageView v : old.attachViews)
            if (v) views.push_back(v);
    }
    for (auto it = g_views.begin(); it != g_views.end();) {
        if (images.count(it->second.image)) {
            if (it->second.view) views.push_back(it->second.view);
            it = g_views.erase(it);
        } else {
            ++it;
        }
    }
    std::vector<VkFramebuffer> fbs;
    if (anyAttach) {
        for (auto& [k, fb] : g_framebuffers) fbs.push_back(fb);
        g_framebuffers.clear();
        g_post_sh_epoch++;
    }
    std::vector<VkDescriptorPool> pools;
    if (!views.empty()) {
        g_views_hot.clear();
        g_set_cache.clear();
        g_set_hot.clear();
        g_set_cache_epoch++;
        pools = g_set_pools.drop();
    }
    std::vector<Image> imgs = olds;
    on_complete([imgs, views, fbs, pools] {
        for (VkDescriptorPool p : pools) vkResetDescriptorPool(R.device, p, 0);
        g_set_pools.reuse(pools);
        for (VkFramebuffer fb : fbs) vkDestroyFramebuffer(R.device, fb, nullptr);
        for (VkImageView v : views) vkDestroyImageView(R.device, v, nullptr);
        for (const Image& img : imgs) vmaDestroyImage(R.vma, img.image, img.alloc);
    });
}

void drop_descriptor_sets() {
    g_set_cache.clear();
    g_set_hot.clear();
    g_set_cache_epoch++;
    std::vector<VkDescriptorPool> pools = g_set_pools.drop();
    on_complete([pools] {
        for (VkDescriptorPool p : pools) vkResetDescriptorPool(R.device, p, 0);
        g_set_pools.reuse(pools);
    });
}

void drop_descriptor_sets_now() {
    g_set_cache.clear();
    g_set_hot.clear();
    g_set_cache_epoch++;
    std::vector<VkDescriptorPool> pools = g_set_pools.drop();
    for (VkDescriptorPool p : pools) vkResetDescriptorPool(R.device, p, 0);
    g_set_pools.reuse(pools);
}

// frame boundary (swap): bound the cache's memory by starting over when it gets large (rare)
void descriptor_cache_trim() {
    if (g_set_cache.size() < 32768) return;
    wait_idle();
    std::vector<VkDescriptorPool> pools = g_set_pools.drop();
    for (VkDescriptorPool p : pools) vkResetDescriptorPool(R.device, p, 0);
    g_set_pools.reuse(pools);
    g_set_cache.clear();
    g_set_hot.clear();
    g_set_cache_epoch++;
    LOG("[gfx] descriptor set cache reset");
}

// ---------------------------------------------------------------- redundant state filter
// State recorded by the draws of the current render pass: commands that would set it to what it
// already is are skipped (each one costs the driver at the next draw). Only draws record state inside
// their render passes (presentation and the other passes begin their own), so the cache starts over
// whenever a draw render pass begins.
struct DrawState {
    VkPipeline pipeline = VK_NULL_HANDLE;
    uint32_t stencil[6] = {};
    float blend[4] = {}, bias[3] = {}, lineWidth = 1.0f;
    VkViewport viewport{};
    VkRect2D scissor{};
    VkBuffer vb[16] = {};
    VkDeviceSize vbOffset[16] = {};
    uint32_t vbGuestAddr[16] = {};
    uint32_t vbGuestSize[16] = {};
    const SwapVertices* vbSwap[16] = {};
    const WideVertices* vbWide[16] = {};
    bool vbSpareBones[16] = {};
    uint64_t vbGen[16] = {};
    uint64_t vbSerial = ~0ull;
    uint64_t dynGen = 0;
    uint32_t dynDepthCtl = 0, dynScMode = 0, dynClipCtl = 0;
    float dynK = 0.0f, dynKy = 0.0f;
    VkBuffer ib = VK_NULL_HANDLE;
    VkIndexType ibType = VK_INDEX_TYPE_UINT32;
    VkPipelineLayout dsLayout[2] = {};
    VkDescriptorSet dsSet[2] = {};
    uint32_t dsDynCount[2] = {};
    uint32_t dsDynOffsets[2][LATTE_NUM_MAX_UNIFORM_BUFFERS + 1] = {};
    bool valid = false;
};
static DrawState g_ds;

static void bind_draw_set(VkCommandBuffer cmd, VkPipelineLayout layout, uint32_t stage, VkDescriptorSet set, uint32_t dynCount,
                          const uint32_t* dynOffsets) {
    if (g_ds.dsLayout[stage] == layout && g_ds.dsSet[stage] == set && g_ds.dsDynCount[stage] == dynCount &&
        (!dynCount || memcmp(g_ds.dsDynOffsets[stage], dynOffsets, dynCount * sizeof(uint32_t)) == 0))
        return;
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, stage, 1, &set, dynCount, dynOffsets);
    const uint32_t other = 1 - stage;
    if (g_ds.dsLayout[other] != layout) g_ds.dsSet[other] = VK_NULL_HANDLE;
    g_ds.dsLayout[stage] = layout;
    g_ds.dsSet[stage] = set;
    g_ds.dsDynCount[stage] = dynCount;
    if (dynCount) memcpy(g_ds.dsDynOffsets[stage], dynOffsets, dynCount * sizeof(uint32_t));
}

struct LastVars {
    uint64_t serial = ~0ull;
    uint64_t hash = 0;
    uint32_t size = 0;
    Upload u{};
    std::vector<uint8_t> data;
};
constexpr uint32_t kLastVarsSlots = 4;
static LastVars g_last_vars[2][kLastVarsSlots];
static uint32_t g_last_vars_next[2] = {};
static uint32_t g_last_vars_cur[2] = {};

constexpr uint32_t kCameraBlock = 7;

struct StageBind {
    VkDescriptorSet set = VK_NULL_HANDLE;
    uint32_t nd = 0;
    uint32_t offs[LATTE_NUM_MAX_UNIFORM_BUFFERS + 1];
    bool hasVars = false;
};

static bool stage_bind_needed(VkPipelineLayout layout, uint32_t stage, const StageBind& b) {
    if (!b.set) return false;
    return !(g_ds.dsLayout[stage] == layout && g_ds.dsSet[stage] == b.set && g_ds.dsDynCount[stage] == b.nd &&
             (!b.nd || memcmp(g_ds.dsDynOffsets[stage], b.offs, b.nd * sizeof(uint32_t)) == 0));
}

static void bind_draw_stages(VkCommandBuffer cmd, VkPipelineLayout layout, const StageBind& vs, const StageBind& ps) {
    const bool need0 = stage_bind_needed(layout, 0, vs);
    const bool need1 = stage_bind_needed(layout, 1, ps);
    if (need0 && need1) {
        VkDescriptorSet sets[2] = {vs.set, ps.set};
        uint32_t combined[(LATTE_NUM_MAX_UNIFORM_BUFFERS + 1) * 2];
        if (vs.nd) memcpy(combined, vs.offs, vs.nd * sizeof(uint32_t));
        if (ps.nd) memcpy(combined + vs.nd, ps.offs, ps.nd * sizeof(uint32_t));
        vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 2, sets, vs.nd + ps.nd, combined);
        g_ds.dsLayout[0] = g_ds.dsLayout[1] = layout;
        g_ds.dsSet[0] = vs.set; g_ds.dsSet[1] = ps.set;
        g_ds.dsDynCount[0] = vs.nd; g_ds.dsDynCount[1] = ps.nd;
        if (vs.nd) memcpy(g_ds.dsDynOffsets[0], vs.offs, vs.nd * sizeof(uint32_t));
        if (ps.nd) memcpy(g_ds.dsDynOffsets[1], ps.offs, ps.nd * sizeof(uint32_t));
    } else if (need0) {
        bind_draw_set(cmd, layout, 0, vs.set, vs.nd, vs.offs);
    } else if (need1) {
        bind_draw_set(cmd, layout, 1, ps.set, ps.nd, ps.offs);
    }
}

// prepares one stage's descriptor set: textures, support buffer (uniform registers, remapped
// uniforms, helper values) and uniform blocks
static StageBind prepare_stage(const uint32_t* regs, Shader* sh, bool vertex,
                               const StageTextures& tex, float targetScale, float targetScaleY, game_effects::Effect effect) {
    StageBind out;
    const auto block = [&](uint32_t slot, uint32_t addr, uint32_t size) { return vertex && slot == kCameraBlock ? shadow_blocks::read_camera(addr, size) : mem::ptr(addr); };
    if (!sh->dsl || sh->bindings.empty()) return out;
    LatteDecompilerShader* dec = sh->dec;
    auto& rm = dec->resourceMapping;
    const bool dyn = sh->dynamicUbos;
    VkDescriptorImageInfo images[LATTE_NUM_MAX_TEX_UNITS];
    VkDescriptorBufferInfo buffers[LATTE_NUM_MAX_UNIFORM_BUFFERS + 1];
    const uint32_t nt = (uint32_t)rm.getTextureCount();
    for (uint32_t i = 0; i < nt; i++) {
        const bool attached = tex.sampled[i] && tex.sampled[i]->use == Use::DEPTH_READ;
        images[i] = {tex.sampler[i], tex.view[i], attached ? VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_STENCIL_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    }
    const VkDeviceSize uboAlign = std::max<VkDeviceSize>(R.props.limits.minUniformBufferOffsetAlignment, 16);
    const uint32_t blockBase = vertex ? mmSQ_VTX_UNIFORM_BLOCK_START : mmSQ_PS_UNIFORM_BLOCK_START;
    uint32_t nb = 0;
    const bool prof = g_draw_prof;
    for (uint32_t k = 0; k < sh->activeUboCount; k++) {
        const uint8_t slot = sh->activeUbos[k].slot;
        if (slot == 0xFF) {
            out.hasVars = true;
            const uint64_t t0 = prof ? dprof_ns() : 0;
            uint32_t size = sh->varsRange;
            const uint32_t stage = vertex ? 0u : 1u;
            const bool canMemo = g_track_writes && sh->varsMemoOk && sh->varsBufCount == 0 && sh->gatherUnits == 0 && sh->effect == game_effects::NONE &&
                                 effect == game_effects::NONE && regs == gx2::regs() && !rp::enabled() &&
                                 !title_texts::watching();
            uint64_t rescaleHash = 0;
            if (canMemo && sh->varsHasTexRescale) {
                uint64_t h = 0x9E3779B97F4A7C15ull;
                for (const auto& e : dec->uniform.list_ufTexRescale) {
                    const bool known = e.texUnit < LATTE_NUM_MAX_TEX_UNITS;
                    uint32_t sx, sy;
                    const float fx = known ? tex.unitScale[e.texUnit] : 1.0f;
                    const float fy = known ? tex.unitScaleY[e.texUnit] : 1.0f;
                    memcpy(&sx, &fx, 4);
                    memcpy(&sy, &fy, 4);
                    h = (h ^ ((uint64_t)sx << 32 | sy)) * 0xBF58476D1CE4E5B9ull;
                }
                rescaleHash = h;
            }
            bool memoHit = false;
            if (canMemo) {
                for (uint32_t ms = 0; ms < 2; ms++) {
                    const Shader::VarsMemo& m = sh->varsMemo[ms];
                    if (m.serial != R.cmdSerial) continue;
                    if (sh->varsUsesAlu && m.aluGen != g_alu_const_gen[stage]) continue;
                    if (sh->varsHasTexRescale && m.rescaleHash != rescaleHash) continue;
                    if (dec->uniform.loc_alphaTestRef >= 0 && regs[REGADDR::SX_ALPHA_REF] != m.alphaRef) continue;
                    if (dec->uniform.loc_pointSize >= 0 && regs[REGADDR::PA_SU_POINT_SIZE] != m.pointSize) continue;
                    if (dec->uniform.loc_windowSpaceToClipSpaceTransform >= 0 &&
                        (regs[REGADDR::PA_CL_VPORT_XSCALE] != m.vport0 || regs[REGADDR::PA_CL_VPORT_YSCALE] != m.vport1)) continue;
                    if (dec->uniform.loc_fragCoordScale >= 0 && (targetScale != m.scaleX || targetScaleY != m.scaleY)) continue;
                    bool bufsSame = true;
                    for (uint8_t j = 0; j < sh->varsBufCount; j++) {
                        const uint32_t ba = regs[blockBase + sh->varsBufRegOff[j]];
                        if (ba != m.addr[j] || (ba && !memw::unchanged_since(ba, sh->varsBufEnd[j], m.gen[j]))) {
                            bufsSame = false;
                            break;
                        }
                    }
                    if (bufsSame) {
                        const Upload u = m.upload;
                        buffers[nb++] = {u.buf, dyn ? 0 : u.offset, size};
                        if (dyn) out.offs[out.nd++] = (uint32_t)u.offset;
                        if (prof) { g_dprof.recVars += dprof_ns() - t0; g_dprof.vmHit++; }
                        memoHit = true;
                        break;
                    }
                }
                if (!memoHit && prof) g_dprof.vmMiss++;
            } else if (prof) {
                g_dprof.vmNoMemo++;
            }
            if (memoHit) continue;
            const uint64_t memoGen = (canMemo && sh->varsBufCount > 0) ? memw::now() : 0;
            uint8_t varsStack[2048];
            static std::vector<uint8_t> varsHeap;
            uint8_t* varsPtr = size <= sizeof(varsStack) ? varsStack : (varsHeap.size() < size ? varsHeap.resize(size) : void(), varsHeap.data());
            uint32_t regAt = size, regEnd = size;
            if (dec->uniform.loc_uniformRegister >= 0) {
                regAt = std::min<uint32_t>((uint32_t)dec->uniform.loc_uniformRegister & ~3u, size);
                regEnd = std::min<uint32_t>(regAt + dec->uniform.count_uniformRegister * 16, size);
            }
            bool needZero = sh->varsNeedZero;
            if (!needZero) {
                for (const auto& rg : sh->varsRemapGroups) {
                    if (!regs[blockBase + rg.regOff]) { needZero = true; break; }
                }
            }
            if (needZero) {
                if (regAt) memset(varsPtr, 0, regAt);
                if (size > regEnd) memset(varsPtr + regEnd, 0, size - regEnd);
            }
            float* f = (float*)varsPtr;
            auto at = [&](sint32 loc) { return f + loc / 4; };
            if (dec->uniform.loc_alphaTestRef >= 0) {
                LATTE_SX_ALPHA_REF ref;
                uint32_t raw = regs[REGADDR::SX_ALPHA_REF];
                memcpy(&ref, &raw, 4);
                *at(dec->uniform.loc_alphaTestRef) = ref.get_ALPHA_TEST_REF();
            }
            if (dec->uniform.loc_pointSize >= 0) {
                float pw = (float)(regs[REGADDR::PA_SU_POINT_SIZE] & 0xFFFF) / 8.0f;
                *at(dec->uniform.loc_pointSize) = pw == 0 ? 1.0f / 8.0f : pw;
            }
            uint32_t aluBase = mmSQ_ALU_CONSTANT0_0 + (vertex ? 0x400 : 0);
            if (dec->uniform.loc_remapped >= 0) {
                uint8_t* dst = (uint8_t*)at(dec->uniform.loc_remapped);
                for (auto& e : dec->list_remappedUniformEntries_register)
                    memcpy(dst + e.mappedIndexOffset, &regs[aluBase + e.indexOffset / 4], 16);
                if (!title_texts::watching()) {
                    for (const auto& rg : sh->varsRemapGroups) {
                        const uint32_t addr = regs[blockBase + rg.regOff];
                        if (!addr) continue;
                        const uint8_t* from = (vertex && rg.slot == kCameraBlock) ? shadow_blocks::read_camera(addr, rg.camEnd) : mem::ptr(addr);
                        for (const auto& r : rg.runs) memcpy(dst + r.dstOff, from + r.srcOff, r.bytes);
                    }
                } else {
                    for (auto& g : dec->list_remappedUniformEntries_bufferGroups) {
                        uint32_t addr = regs[blockBase + g.kcacheBankIdOffset / 4];
                        if (!addr) continue;
                        const uint32_t slot = g.kcacheBankIdOffset / 28;
                        const uint8_t* from;
                        if (vertex && slot == kCameraBlock) {
                            uint32_t end = 0;
                            for (auto& e : g.entries) end = std::max<uint32_t>(end, e.indexOffset + 16);
                            from = shadow_blocks::read_camera(addr, end);
                        } else {
                            from = mem::ptr(addr);
                        }
                        for (auto& e : g.entries) {
                            memcpy(dst + e.mappedIndexOffset, from + e.indexOffset, 16);
                            title_texts::note_entry(addr, e.indexOffset, dst + e.mappedIndexOffset);
                        }
                    }
                }
                if (sh->effect == game_effects::BLOOM_EXTRACT && (uint32_t)dec->uniform.loc_remapped + 2 * 4 <= size)
                    game_effects::scale_bloom((float*)dst, bloom_strength());
                if ((effect == game_effects::GLOW_BLUR && !vertex) || effect == game_effects::EDGE_SMOOTHING) {
                    float wide, up, down;
                    tv_shape(wide, up, down);
                    if ((uint32_t)dec->uniform.loc_remapped + 4 * 4 <= size) game_effects::scale_texel_steps((float*)dst, effect, wide, (up + down) / 2);
                }
                for (uint32_t units = sh->gatherUnits; units; units &= units - 1) {
                    const int unit = std::countr_zero(units);
                    if (unit < LATTE_NUM_MAX_TEX_UNITS)
                        vk_area_sample::scale_gather_grid((float*)dst, (size - (uint32_t)dec->uniform.loc_remapped) / 16, tex.unitW[unit],
                                                          tex.unitH[unit], tex.unitScale[unit], tex.unitScaleY[unit]);
                }
            }
            if (dec->uniform.loc_uniformRegister >= 0) memcpy(varsPtr + regAt, &regs[aluBase], regEnd - regAt);
            if (dec->uniform.loc_windowSpaceToClipSpaceTransform >= 0) {
                float vw = 2.0f * gx2::bitsf(regs[REGADDR::PA_CL_VPORT_XSCALE]);
                float vh = -2.0f * gx2::bitsf(regs[REGADDR::PA_CL_VPORT_YSCALE]);
                float* v = at(dec->uniform.loc_windowSpaceToClipSpaceTransform);
                v[0] = vw != 0 ? 2.0f / vw : 0;
                v[1] = vh != 0 ? 2.0f / vh : 0;
            }
            if (dec->uniform.loc_fragCoordScale >= 0) {
                float* v = at(dec->uniform.loc_fragCoordScale);
                v[0] = 1.0f / targetScale;
                v[1] = 1.0f / targetScaleY;
                v[2] = v[3] = 0.0f;
            }
            for (auto& e : dec->uniform.list_ufTexRescale) {
                bool known = e.texUnit < LATTE_NUM_MAX_TEX_UNITS;
                at(e.uniformLocation)[0] = known ? tex.unitScale[e.texUnit] : 1.0f;
                at(e.uniformLocation)[1] = known ? tex.unitScaleY[e.texUnit] : 1.0f;
            }
            Upload u{};
            {
                const bool directCmp = R.uploadCached && !rp::enabled();
                const uint64_t h = fast_hash_bytes(varsPtr, size);
                bool hit = false;
                for (uint32_t s = 0; s < kLastVarsSlots; s++) {
                    const LastVars& lv = g_last_vars[stage][s];
                    if (lv.serial != R.cmdSerial || lv.size != size || lv.hash != h) continue;
                    const void* cmpPtr = directCmp ? lv.u.ptr : (lv.data.size() == size ? (const void*)lv.data.data() : nullptr);
                    if (cmpPtr && memcmp(cmpPtr, varsPtr, size) == 0) {
                        u = lv.u;
                        g_last_vars_cur[stage] = s;
                        hit = true;
                        break;
                    }
                }
                if (!hit) {
                    const uint32_t idx = g_last_vars_next[stage]++ & (kLastVarsSlots - 1);
                    LastVars& lv = g_last_vars[stage][idx];
                    lv.u = upload_alloc(size, uboAlign);
                    memcpy(lv.u.ptr, varsPtr, size);
                    g_bytes_vars += size;
                    lv.serial = R.cmdSerial;
                    lv.hash = h;
                    lv.size = size;
                    if (!directCmp) {
                        lv.data.resize(size);
                        memcpy(lv.data.data(), varsPtr, size);
                    }
                    g_last_vars_cur[stage] = idx;
                    u = lv.u;
                }
            }
            if (canMemo) {
                Shader::VarsMemo& m = sh->varsMemo[sh->varsMemoNext++ & 1u];
                m.serial = R.cmdSerial;
                m.aluGen = g_alu_const_gen[stage];
                m.rescaleHash = rescaleHash;
                m.upload = u;
                m.alphaRef = regs[REGADDR::SX_ALPHA_REF];
                m.pointSize = regs[REGADDR::PA_SU_POINT_SIZE];
                m.vport0 = regs[REGADDR::PA_CL_VPORT_XSCALE];
                m.vport1 = regs[REGADDR::PA_CL_VPORT_YSCALE];
                m.scaleX = targetScale;
                m.scaleY = targetScaleY;
                for (uint8_t j = 0; j < sh->varsBufCount; j++) {
                    m.addr[j] = regs[blockBase + sh->varsBufRegOff[j]];
                    m.gen[j] = memoGen;
                }
            }
            buffers[nb++] = {u.buf, dyn ? 0 : u.offset, size};
            if (dyn) out.offs[out.nd++] = (uint32_t)u.offset;
            if (prof) g_dprof.recVars += dprof_ns() - t0;
        } else {
            const uint64_t t0 = prof ? dprof_ns() : 0;
            uint32_t addr = regs[blockBase + slot * 7];
            uint32_t size = sh->blockRange[slot];
            if (uint32_t game = regs[blockBase + slot * 7 + 1] + 1; game > 16 && game < size) {
                uint32_t p = 256;
                while (p < game) p <<= 1;
                size = std::min(size, p);
            }
            static SubmissionCopies blocks;
            Upload u;
            if (addr && addr + (uint64_t)size <= 0x100000000ull) {
                u = copy_deduped(blocks, block(slot, addr, size), addr, size, uboAlign, g_bytes_ubo, g_bytes_ubo_reused);
            } else {
                u = upload_alloc(size, uboAlign);
                memset(u.ptr, 0, size);
            }
            if (title_texts::watching()) title_texts::note_block(addr, size, u.ptr);
            buffers[nb++] = {u.buf, dyn ? 0 : u.offset, size};
            if (dyn) out.offs[out.nd++] = (uint32_t)u.offset;
            if (prof) g_dprof.recUbo += dprof_ns() - t0;
        }
    }
    const uint64_t td0 = prof ? dprof_ns() : 0;
    if (!dyn) {
        VkDescriptorSet set = alloc_descriptor_set(sh->dsl);
        VkWriteDescriptorSet writes[LATTE_NUM_MAX_TEX_UNITS + LATTE_NUM_MAX_UNIFORM_BUFFERS + 1];
        uint32_t nw = 0;
        const uint32_t texBase = (uint32_t)rm.getTextureBaseBindingPoint();
        for (uint32_t i = 0; i < nt; i++) {
            VkWriteDescriptorSet& w = writes[nw++];
            w = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            w.dstSet = set;
            w.dstBinding = texBase + i;
            w.descriptorCount = 1;
            w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            w.pImageInfo = &images[i];
        }
        for (uint32_t k = 0; k < nb; k++) {
            VkWriteDescriptorSet& w = writes[nw++];
            w = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            w.dstSet = set;
            w.dstBinding = sh->activeUbos[k].binding;
            w.descriptorCount = 1;
            w.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
            w.pBufferInfo = &buffers[k];
        }
        vkUpdateDescriptorSets(R.device, nw, writes, 0, nullptr);
        out.set = set;
        return out;
    }
    // cached set: identified by its layout and contents (offsets are dynamic). Consecutive draws of a
    // stage mostly use the same textures and buffers: compare with the previous one before hashing
    struct LastSet {
        VkDescriptorSetLayout dsl = VK_NULL_HANDLE;
        uint32_t nt = 0, nb = 0;
        VkDescriptorImageInfo images[LATTE_NUM_MAX_TEX_UNITS];
        VkDescriptorBufferInfo buffers[LATTE_NUM_MAX_UNIFORM_BUFFERS + 1];
        VkDescriptorSet set = VK_NULL_HANDLE;
        uint64_t epoch = ~0ull;
    };
    constexpr uint32_t kLastSetSlots = 8;
    static LastSet lastSet[2][kLastSetSlots];
    static uint32_t lastSetCur[2] = {};
    static uint32_t lastSetNext[2] = {};
    const uint32_t stg = vertex ? 0u : 1u;
    bool setHit = false;
    {
        const LastSet& L = lastSet[stg][lastSetCur[stg]];
        if (L.epoch == g_set_cache_epoch && L.dsl == sh->dsl && L.nt == nt && L.nb == nb &&
            memcmp(L.images, images, nt * sizeof(VkDescriptorImageInfo)) == 0 &&
            memcmp(L.buffers, buffers, nb * sizeof(VkDescriptorBufferInfo)) == 0) {
            out.set = L.set;
            setHit = true;
        }
    }
    if (!setHit) {
        for (uint32_t s = 0; s < kLastSetSlots; s++) {
            if (s == lastSetCur[stg]) continue;
            const LastSet& L = lastSet[stg][s];
            if (L.epoch == g_set_cache_epoch && L.dsl == sh->dsl && L.nt == nt && L.nb == nb &&
                memcmp(L.images, images, nt * sizeof(VkDescriptorImageInfo)) == 0 &&
                memcmp(L.buffers, buffers, nb * sizeof(VkDescriptorBufferInfo)) == 0) {
                out.set = L.set;
                lastSetCur[stg] = s;
                setHit = true;
                break;
            }
        }
    }
    if (!setHit) {
        uint64_t key = fast_hash_bytes(&sh->dsl, sizeof(sh->dsl));
        for (uint32_t i = 0; i < nt; i++) key = fast_hash_bytes(&images[i], 2 * sizeof(void*) + sizeof(VkImageLayout), key);
        for (uint32_t i = 0; i < nb; i++) key = fast_hash_bytes(&buffers[i], sizeof(VkBuffer) + sizeof(VkDeviceSize) * 2, key);
        out.set = cached_descriptor_set_build(key, sh, images, nt, buffers, nb);
        const uint32_t idx = lastSetNext[stg]++ & (kLastSetSlots - 1);
        LastSet& L = lastSet[stg][idx];
        L.dsl = sh->dsl;
        L.nt = nt;
        L.nb = nb;
        memcpy(L.images, images, nt * sizeof(VkDescriptorImageInfo));
        memcpy(L.buffers, buffers, nb * sizeof(VkDescriptorBufferInfo));
        L.set = out.set;
        L.epoch = g_set_cache_epoch;
        lastSetCur[stg] = idx;
    }
    if (prof) g_dprof.recDesc += dprof_ns() - td0;
    return out;
}

// ---------------------------------------------------------------- render pass
static uint64_t g_pass_serial = 0;  // render passes begun by draws (the fast path stays within one)

static bool ensure_pass(Surface* const* colors, const uint32_t* colorSlices, Surface* depth, uint32_t depthSlice, uint32_t w,
                        uint32_t h, const PassFormats& pf, bool depthRead, bool depthWritten, uint32_t anew) {
    if (depth && depthWritten) {
        before_write(depth->img);
        if (depth == g_depth_copy.from) g_depth_copy.made = false;
    }
    if (g_color_copy.waits) {
        for (int i = 0; i < 8; i++)
            if (colors[i] && (colors[i] == g_color_copy.from || colors[i] == g_color_copy.to)) {
                make_color_copy();
                break;
            }
    }
    if (R.pass) {
        bool same = R.passDepth == depth && (!depth || R.passDepthSlice == depthSlice) && !(R.passDepthRead ? depthWritten : depthRead);
        for (int i = 0; i < 8 && same; i++)
            same = R.passColor[i] == colors[i] && (!colors[i] || R.passColorSlice[i] == colorSlices[i]);
        if (same) return true;
    }
    end_pass();
    depthRead |= depth && !depthWritten && g_depth_copy.waits && g_depth_copy.from == depth && depth_read_while_attached(depth->img.format);
    prefetch_pass_reads(colors, depth, w, h);
    // clears the game asked for that wait for this pass (Image::pendingClear) become its load ops
    VkClearValue clearValues[9] = {};
    uint32_t clears = anew * kAnew;
    {
        uint32_t k = 0;
        VkImageAspectFlags aspects;
        for (int i = 0; i < 8; i++)
            if (colors[i]) {
                if (take_pending_clear(colors[i]->img, colorSlices[i], w, h, aspects, clearValues[k])) clears |= 1u << i;
                k++;
            }
        if (depth && take_pending_clear(depth->img, depthSlice, w, h, aspects, clearValues[k])) {
            if (aspects & VK_IMAGE_ASPECT_DEPTH_BIT) clears |= kClearDepth;
            if (aspects & VK_IMAGE_ASPECT_STENCIL_BIT) clears |= kClearStencil;
        }
    }
    for (int i = 0; i < 8; i++)
        if (colors[i]) prepare(colors[i]->img, Use::COLOR);
    if (depthRead) clears |= kDepthRead;
    if (depth) prepare(depth->img, depthRead ? Use::DEPTH_READ : Use::DEPTH);
    VkImageView views[9];
    uint32_t n = 0;
    for (int i = 0; i < 8; i++)
        if (colors[i]) {
            views[n] = attachment_view(colors[i]->img, colorSlices[i]);
            if (!views[n]) return false;
            n++;
            mark_gpu_written(colors[i]);
        }
    if (depth) {
        views[n] = attachment_view(depth->img, depthSlice);
        if (!views[n]) return false;
        n++;
        mark_gpu_written(depth);
    }
    if (!n) return false;
    if (log_this_frame()) {  // pass boundaries in the capture log: what each pass loads, and whether it continues the previous one
        static const Surface* lastColor0 = nullptr;
        static const Surface* lastDepth = nullptr;
        DLOG("[pass] begin %ux%u color0 %08X depth %08X (slice %u) clears %03X%s", w, h, colors[0] ? colors[0]->addr : 0,
             depth ? depth->addr : 0, depthSlice, clears, (colors[0] == lastColor0 && depth == lastDepth) ? " CONTINUES the previous pass" : "");
        lastColor0 = colors[0];
        lastDepth = depth;
    }
    VkRenderPass rp = get_render_pass(pf, clears);
    VkRenderPassBeginInfo bi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    bi.renderPass = rp;
    bi.framebuffer = get_framebuffer(rp, views, n, w, h);
    bi.renderArea = {{0, 0}, {w, h}};
    if (clears) {
        bi.clearValueCount = n;
        bi.pClearValues = clearValues;
    }
    VkCommandBuffer cb = command_buffer();
    {
        VkFormat cf[8];
        uint32_t nc = 0;
        for (int i = 0; i < 8; i++)
            if (pf.color[i]) cf[nc++] = (VkFormat)pf.color[i];
        prof_pass_begin(w, h, cf, nc, (VkFormat)pf.depth, colors[0] ? colors[0]->addr : depth ? depth->addr : 0);
    }
    if (rec::enabled()) {
        const uint32_t pass = g_pass_stores.begin(R.cmdSerial, rec::next_command(), pf, clears);
        for (uint32_t i = 0; i < 8; i++)
            if (colors[i]) colors[i]->img.lastPass = {R.cmdSerial, pass, i, colorSlices[i]};
        if (depth) depth->img.lastPass = {R.cmdSerial, pass, kPassDepth, depthSlice};
    }
    vkCmdBeginRenderPass(cb, &bi, VK_SUBPASS_CONTENTS_INLINE);
    // Dynamic state and bindings recorded from here on are tracked again. Not valid until the first
    // draw has set all of it: Vulkan keeps the previous pass's values within a command buffer (and
    // leaves them undefined in a new one), so a first draw that wants a zero depth bias, stencil
    // reference or blend constant must still set it rather than match the zeroed cache.
    g_ds = DrawState{};
    g_pass_serial++;
    R.pass = rp;
    for (int i = 0; i < 8; i++) {
        R.passColor[i] = colors[i];
        R.passColorSlice[i] = colorSlices[i];
    }
    R.passDepth = depth;
    R.passDepthRead = depthRead;
    R.passDepthSlice = depthSlice;
    if (depth && depth->width == 1280 && depth->height == 720) R.mainDepthAddr = depth->addr;
    R.passWidth = w;
    R.passHeight = h;
    return true;
}

// ---------------------------------------------------------------- indices
static uint32_t guest_index(uint32_t indexType, uint32_t indexAddr, uint32_t i) {
    if (!indexAddr) return i;
    switch (indexType) {
    case 0: return ((const uint16_t*)mem::ptr(indexAddr))[i];
    case 1: return ((const uint32_t*)mem::ptr(indexAddr))[i];
    case 9: return ld32(indexAddr + 4 * i);
    default: return ld16(indexAddr + 2 * i);
    }
}

// Converts guest indices (possibly big-endian, possibly a primitive type Vulkan lacks or that
// mobile drivers handle poorly) into a 32-bit little-endian index list. Returns the topology.
static bool build_indices(uint32_t prim, uint32_t count, uint32_t indexType, uint32_t indexAddr, std::vector<uint32_t>& out,
                          VkPrimitiveTopology& type) {
    auto idx = [&](uint32_t i) { return guest_index(indexType, indexAddr, i); };
    out.clear();
    switch (prim) {
    case 1: type = VK_PRIMITIVE_TOPOLOGY_POINT_LIST; break;
    case 2: type = VK_PRIMITIVE_TOPOLOGY_LINE_LIST; break;
    case 3: type = VK_PRIMITIVE_TOPOLOGY_LINE_STRIP; break;
    case 4: type = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST; break;
    case 6: type = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP; break;
    case 5:  // triangle fan -> list
        type = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        for (uint32_t i = 2; i < count; i++) out.insert(out.end(), {idx(0), idx(i - 1), idx(i)});
        return true;
    case 0x13:  // quads -> list
        type = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        for (uint32_t q = 0; q + 3 < count; q += 4)
            out.insert(out.end(), {idx(q), idx(q + 1), idx(q + 2), idx(q), idx(q + 2), idx(q + 3)});
        return true;
    case 0x14:  // quad strip -> list
        type = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        for (uint32_t q = 0; q + 3 < count; q += 2)
            out.insert(out.end(), {idx(q), idx(q + 1), idx(q + 3), idx(q), idx(q + 3), idx(q + 2)});
        return true;
    case 0x12:  // line loop
        type = VK_PRIMITIVE_TOPOLOGY_LINE_STRIP;
        for (uint32_t i = 0; i < count; i++) out.push_back(idx(i));
        if (count) out.push_back(idx(0));
        return true;
    case 0x11:
        type = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        break;
    default:
        return false;
    }
    if (indexAddr) {  // the common case: lists and strips, converted in tight loops
        out.resize(count);
        uint32_t* o = out.data();
        const void* src = mem::ptr(indexAddr);
        switch (indexType) {
        case 0: { auto* s16 = (const uint16_t*)src; for (uint32_t i = 0; i < count; i++) o[i] = s16[i]; break; }
        case 1: memcpy(o, src, (size_t)count * 4); break;
        case 9: { auto* s32 = (const uint32_t*)src; for (uint32_t i = 0; i < count; i++) o[i] = __builtin_bswap32(s32[i]); break; }
        default: { auto* s16 = (const uint16_t*)src; for (uint32_t i = 0; i < count; i++) o[i] = __builtin_bswap16(s16[i]); break; }
        }
    }
    return true;
}

// Indices converted and uploaded once per submission for each (address, count, type, primitive),
// reused while the game hasn't written their pages (as copy_tracked): the same mesh drawn many
// times converts its indices once. n == 0: a non-indexed draw.
struct DrawIndices {
    Upload u;
    uint32_t n = 0;
    VkPrimitiveTopology type = VK_PRIMITIVE_TOPOLOGY_POINT_LIST;
    VkIndexType indexType = VK_INDEX_TYPE_UINT32;
    uint32_t elem = 4;
};
static uint64_t g_index_reused, g_index_built, g_index_kept;

namespace keepidx {
constexpr uint32_t kArenaBytes = 16u << 20, kPieceBytes = 2u << 20, kMinClass = 8;  // 256-byte blocks at least
struct Piece {
    VkBuffer buf = VK_NULL_HANDLE;
    VmaAllocation alloc = nullptr;
    uint8_t* ptr = nullptr;
};
struct Arena {
    Piece pieces[kArenaBytes / kPieceBytes];
    uint32_t top = 0;
    std::vector<uint32_t> free[32];  // free blocks by size class (log2 of their size)
    bool tried = false;
};
Arena A;
struct Kept { uint32_t off, cls, n; uint64_t gen; uint32_t prim, indexType; VkPrimitiveTopology type; uint64_t used; uint32_t elem = 4; };
struct Seen { uint64_t gen, frame; uint8_t drops; };
FlatTable<Kept> kept;
std::unordered_map<uint64_t, Seen> seen;
uint64_t lastSweep = 0;
const bool g_on = [] { const char* e = getenv("PAINTSPLASH_KEEP_INDICES"); return !e || atoi(e) != 0; }();
uint8_t* at(uint32_t off) { return A.pieces[off / kPieceBytes].ptr + off % kPieceBytes; }
Upload placed(uint32_t off) { return Upload{A.pieces[off / kPieceBytes].buf, off % kPieceBytes, at(off)}; }
bool have_piece(Piece& p) {
    if (p.buf) return true;
    if (A.tried) return false;
    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bi.size = kPieceBytes;
    bi.usage = VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
    VmaAllocationCreateInfo ai{};
    ai.usage = VMA_MEMORY_USAGE_AUTO;
    ai.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    ai.requiredFlags = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    ai.preferredFlags = VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
    VmaAllocationInfo info{};
    if (vmaCreateBuffer(R.vma, &bi, &ai, &p.buf, &p.alloc, &info) != VK_SUCCESS) {
        p.buf = VK_NULL_HANDLE;
        A.tried = true;
        LOG("[gfx] kept indices: no buffer");
        return false;
    }
    p.ptr = (uint8_t*)info.pMappedData;
    return true;
}
bool alloc(uint32_t bytes, uint32_t& off, uint32_t& cls) {
    cls = kMinClass;
    while ((1u << cls) < bytes) cls++;
    if (!A.free[cls].empty()) {
        off = A.free[cls].back();
        A.free[cls].pop_back();
        return true;
    }
    const uint32_t size = 1u << cls;
    uint32_t start = A.top;
    if (size > kPieceBytes) return false;
    if (start % kPieceBytes + size > kPieceBytes) start = (start / kPieceBytes + 1) * kPieceBytes;
    if (start + size > kArenaBytes || !have_piece(A.pieces[start / kPieceBytes])) return false;
    off = start;
    A.top = start + size;
    return true;
}
void release(const Kept& k) {  // once the GPU is done with the submissions that may still read it
    uint32_t off = k.off, cls = k.cls;
    on_complete([off, cls] { A.free[cls].push_back(off); });
}
}  // namespace keepidx

static bool build_indices_native(uint32_t prim, uint32_t count, uint32_t indexType, uint32_t indexAddr, std::vector<uint8_t>& out,
                                 VkPrimitiveTopology& type, VkIndexType& it) {
    switch (prim) {
    case 1: type = VK_PRIMITIVE_TOPOLOGY_POINT_LIST; break;
    case 2: type = VK_PRIMITIVE_TOPOLOGY_LINE_LIST; break;
    case 3: type = VK_PRIMITIVE_TOPOLOGY_LINE_STRIP; break;
    case 4: type = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST; break;
    case 6: type = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP; break;
    default: return false;
    }
    const void* src = mem::ptr(indexAddr);
    switch (indexType) {
    case 0:
    case 1: {
        const uint32_t elem = indexType ? 4 : 2;
        it = elem == 2 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32;
        out.resize((size_t)count * elem);
        memcpy(out.data(), src, (size_t)count * elem);
        return true;
    }
    default: return false;
    }
}

static bool draw_indices(uint32_t prim, uint32_t count, uint32_t indexType, uint32_t indexAddr, DrawIndices& out) {
    struct Entry { DrawIndices d; uint32_t prim, indexType; uint64_t gen; };
    static FlatTable<Entry> cache;
    static uint64_t serial = ~0ull;
    static std::vector<uint32_t> tmp;  // render thread; storage reused across draws
    static std::vector<uint8_t> tmpB;
    const bool native = indexAddr && (indexType == 0 || indexType == 1) && (prim == 1 || prim == 2 || prim == 3 || prim == 4 || prim == 6);
    command_buffer();
    if (R.cmdSerial != serial) {  // transient memory is only valid within one submission
        cache.clear();
        serial = R.cmdSerial;
    }
    const uint32_t bytes = count * (indexType == 1 || indexType == 9 ? 4 : 2);
    const bool cacheable = indexAddr && g_track_writes && indexAddr + (uint64_t)bytes <= 0x100000000ull;
    const uint64_t key = (uint64_t)indexAddr << 32 | count;
    if (cacheable) {
        Entry* it = cache.find(key);
        if (it && it->prim == prim && it->indexType == indexType && memw::unchanged_since(indexAddr, bytes, it->gen)) {
            g_index_reused++;
            out = it->d;
            return true;
        }
    }
    using namespace keepidx;
    if (cacheable && g_on) {
        if (R.frame - lastSweep >= 256) {  // unused for ~20 s: freed; old candidates forgotten
            lastSweep = R.frame;
            kept.erase_if([](uint64_t, const Kept& k) {
                const bool old = R.frame - k.used > 600;
                if (old) release(k);
                return old;
            });
            for (auto it = seen.begin(); it != seen.end();)
                it = R.frame - it->second.frame > 600 && it->second.drops < 2 ? seen.erase(it) : std::next(it);
        }
        if (Kept* k = kept.find(key); k && k->prim == prim && k->indexType == indexType) {
            Kept& e = *k;
            bool same = memw::unchanged_since(indexAddr, bytes, e.gen);
            if (same && e.used != R.frame && ((indexAddr >> 6) + R.frame) % 16 == 0) {  // compared now and then, as kept vertices
                const uint64_t gen = memw::now();
                VkPrimitiveTopology t;
                if (e.elem == 4) {
                    same = build_indices(prim, count, indexType, indexAddr, tmp, t) && tmp.size() == e.n &&
                           memcmp(at(e.off), tmp.data(), (size_t)e.n * 4) == 0;
                } else {
                    VkIndexType it;
                    same = build_indices_native(prim, count, indexType, indexAddr, tmpB, t, it) &&
                           tmpB.size() == (size_t)e.n * e.elem && memcmp(at(e.off), tmpB.data(), tmpB.size()) == 0;
                }
                if (!same) g_stale_reuses++;
                else e.gen = gen;
            }
            if (same) {
                e.used = R.frame;
                g_index_kept++;
                out = DrawIndices{placed(e.off), e.n, e.type,
                                  e.elem == 2 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32, e.elem};
                cache[key] = {out, prim, indexType, e.gen};
                return true;
            }
            release(e);  // rewritten: converted per submission again until it proves stable
            kept.erase(key);
            Seen& sn = seen[key];
            sn = {memw::now(), R.frame, (uint8_t)std::min(255, sn.drops + 1)};
        }
    }
    uint64_t gen = memw::now();  // before reading: a write during it makes the next use convert again
    const uint8_t* raw = nullptr;
    uint32_t rawBytes = 0;
    if (native) {
        if (!build_indices_native(prim, count, indexType, indexAddr, tmpB, out.type, out.indexType)) return false;
        out.elem = out.indexType == VK_INDEX_TYPE_UINT16 ? 2 : 4;
        out.n = count;
        raw = tmpB.data();
        rawBytes = (uint32_t)tmpB.size();
    } else {
        if (!build_indices(prim, count, indexType, indexAddr, tmp, out.type)) return false;
        out.indexType = VK_INDEX_TYPE_UINT32;
        out.elem = 4;
        out.n = (uint32_t)tmp.size();
        raw = (const uint8_t*)tmp.data();
        rawBytes = (uint32_t)(tmp.size() * 4);
    }
    g_index_built++;
    // unchanged since an earlier conversion: kept from now on
    if (cacheable && g_on && out.n) {
        auto sn = seen.find(key);
        if (sn == seen.end()) {
            seen[key] = {gen, R.frame, 0};
        } else if (sn->second.drops < 2 && memw::unchanged_since(indexAddr, bytes, sn->second.gen)) {
            uint32_t off, cls;
            if (const Kept* old = kept.find(key)) {  // (kept for another primitive type)
                release(*old);
                kept.erase(key);
            }
            if (alloc(rawBytes, off, cls)) {
                memcpy(at(off), raw, rawBytes);
                kept[key] = Kept{off, cls, out.n, gen, prim, indexType, out.type, R.frame, out.elem};
                seen.erase(sn);
                out.u = placed(off);
                cache[key] = {out, prim, indexType, gen};
                return true;
            }
        } else {
            sn->second.gen = gen;
            sn->second.frame = R.frame;
        }
    }
    out.u = out.n ? upload(raw, rawBytes, out.elem) : Upload{};
    if (cacheable) cache[key] = {out, prim, indexType, gen};
    return true;
}

namespace {
// kRecShaderLinked: a pixel shader translated for a vertex shader that leaves some of its inputs
// unfed (PsLink.unfed); the record ends with that vertex shader's output mask
constexpr uint32_t kRecShader = 1, kRecPipelineVk = 4, kRecShaderLinked = 5, kRecShaderAnyInputs = 6;
FILE* g_cache_out = nullptr;
bool g_cache_disabled = false;
std::mutex g_cache_write_m;
std::atomic<bool> g_cache_dirty{false};
std::atomic<bool> g_cache_write_failed{false};

struct PipelineRecipe {
    uint64_t vsKey, psKey, fsKey;
    PipelineState st;
    uint32_t strides[16];
};
std::vector<PipelineRecipe> g_pending_pipelines;

std::string cache_path() {
    if (const char* e = getenv("PAINTSPLASH_SHADER_CACHE")) return e;
    std::string dir = config::cache_dir.empty() ? "." : config::cache_dir;
    mkdir(dir.c_str(), 0755);
    return dir + "/shaders.bin";
}

// registers saved with a shader: everything except ALU constants and unused space
constexpr std::pair<uint32_t, uint32_t> kSavedRegs[] = {{0x2000, 0x4000}, {0xA000, 0xC000}, {0xE000, 0x10000}};

void cache_write_now(uint32_t type, const std::vector<uint8_t>& raw) {
    uLongf csize = compressBound(raw.size());
    std::vector<uint8_t> comp(csize);
    if (compress2(comp.data(), &csize, raw.data(), raw.size(), 6) != Z_OK) return;
    uint32_t hdr[3] = {type, (uint32_t)raw.size(), (uint32_t)csize};
    std::lock_guard lk(g_cache_write_m);
    if (!g_cache_out || g_cache_write_failed.load()) return;
    if (fwrite(hdr, sizeof hdr, 1, g_cache_out) != 1 || fwrite(comp.data(), 1, csize, g_cache_out) != csize) {
        g_cache_write_failed.store(true);
        return;
    }
    g_cache_dirty = true;
}

class CacheWriter {
public:
    void push(uint32_t type, std::vector<uint8_t> raw) {
        std::lock_guard<std::mutex> lk(m_);
        if (!started_) {
            started_ = true;
            std::thread([this] { run(); }).detach();
        }
        jobs_.push_back({type, std::move(raw)});
        work_.notify_one();
    }
    void finish() {
        std::unique_lock<std::mutex> lk(m_);
        idle_.wait_for(lk, std::chrono::seconds(2), [&] { return jobs_.empty() && !writing_; });
    }

private:
    void run() {
        platform::set_thread_name("shader records");
        platform::LowPriority low;
        std::unique_lock<std::mutex> lk(m_);
        for (;;) {
            work_.wait(lk, [&] { return !jobs_.empty(); });
            auto job = std::move(jobs_.front());
            jobs_.pop_front();
            writing_ = true;
            lk.unlock();
            cache_write_now(job.first, job.second);
            lk.lock();
            writing_ = false;
            if (jobs_.empty()) idle_.notify_all();
        }
    }
    std::mutex m_;
    std::condition_variable work_, idle_;
    std::deque<std::pair<uint32_t, std::vector<uint8_t>>> jobs_;
    bool started_ = false, writing_ = false;
};
CacheWriter& cache_writer() {
    static CacheWriter* writer = new CacheWriter();
    return *writer;
}
void cache_write(uint32_t type, std::vector<uint8_t> raw) { cache_writer().push(type, std::move(raw)); }

template <class T> void put(std::vector<uint8_t>& v, const T& x) {
    const uint8_t* p = (const uint8_t*)&x;
    v.insert(v.end(), p, p + sizeof(T));
}
template <class T> bool get(const uint8_t*& p, const uint8_t* end, T& x) {
    if (p + sizeof(T) > end) return false;
    memcpy(&x, p, sizeof(T));
    p += sizeof(T);
    return true;
}

uint32_t fetch_shader_size(const uint32_t* regs) {
    uint32_t prog = regs[mmSQ_PGM_START_FS] << 8;
    if (!prog) return 0;
    if (ld32(prog) == kFetchOurs) return 16 + ld32(prog + 4) * 16;
    return regs[mmSQ_PGM_START_FS + 1] << 3;
}
}  // namespace

void compile_journal_open_early() {
    std::string path = cache_path();
    if (path == "0") return;
    size_t slash = path.find_last_of('/');
    journal_open(slash == std::string::npos ? std::string(".") : path.substr(0, slash));
}

void shader_cache_flush() {
    cache_writer().finish();
    std::lock_guard lk(g_cache_write_m);
    if (!g_cache_dirty.load()) return;
    if (g_cache_out && fflush(g_cache_out) == 0) {
        fsync(fileno(g_cache_out));
        g_cache_dirty.store(false);
    }
}

static void cache_record_shader(const uint32_t* regs, bool vertex, const PsLink& link, bool anyInputs) {
    if (g_cache_replaying || !g_cache_out) return;
    uint32_t pgm = vertex ? mmSQ_PGM_START_VS : mmSQ_PGM_START_PS;
    uint32_t addr = regs[pgm] << 8, size = regs[pgm + 1] << 3;
    uint32_t fsAddr = vertex ? regs[mmSQ_PGM_START_FS] << 8 : 0, fsSize = vertex ? fetch_shader_size(regs) : 0;
    std::vector<uint8_t> v;
    put(v, (uint32_t)vertex);
    put(v, size);
    put(v, fsSize);
    std::vector<uint32_t> saved;
    saved.reserve(4096);
    for (auto [first, end] : kSavedRegs)
        for (uint32_t r = first; r < end; r++)
            if (regs[r]) { saved.push_back(r); saved.push_back(regs[r]); }
    put(v, (uint32_t)(saved.size() / 2));
    v.insert(v.end(), mem::ptr(addr), mem::ptr(addr) + size);
    if (fsSize) v.insert(v.end(), mem::ptr(fsAddr), mem::ptr(fsAddr) + fsSize);
    v.insert(v.end(), (const uint8_t*)saved.data(), (const uint8_t*)(saved.data() + saved.size()));
    const uint32_t type = anyInputs ? kRecShaderAnyInputs : !vertex && link.unfed ? kRecShaderLinked : kRecShader;
    if (type != kRecShader) put(v, link.vsMask);
    cache_write(type, std::move(v));
}

static PipelineRecipe make_recipe(const uint32_t* regs, Shader* vs, Shader* ps, uint64_t fsKey, const PipelineState& st) {
    PipelineRecipe r{};
    r.vsKey = vs->key;
    r.psKey = ps->key;
    r.fsKey = fsKey;
    r.st = st;
    for (int i = 0; i < 16; i++) r.strides[i] = regs[mmSQ_VTX_ATTRIBUTE_BLOCK_START + i * 7 + 2];
    return r;
}

static void cache_record_pipeline(const uint32_t* regs, Shader* vs, Shader* ps, uint64_t fsKey, const PipelineState& st) {
    if (g_cache_replaying || !g_cache_out) return;
    if (hud_cov_slot(st)) return;  // made from the module at draw time (coverage_module), never replayed
    std::vector<uint8_t> v;
    put(v, make_recipe(regs, vs, ps, fsKey, st));
    cache_write(kRecPipelineVk, std::move(v));
}

static uint64_t recipe_hash(const PipelineRecipe& r) {
    uint64_t h = 0x9E3779B97F4A7C15ull;
    h = hash_bytes(&r.vsKey, sizeof r.vsKey, h);
    h = hash_bytes(&r.psKey, sizeof r.psKey, h);
    h = hash_bytes(&r.fsKey, sizeof r.fsKey, h);
    h = hash_bytes(&r.st.pass, sizeof r.st.pass, h);
    h = hash_bytes(r.st.blend, sizeof r.st.blend, h);
    h = hash_bytes(&r.st.colorControl, sizeof r.st.colorControl, h);
    h = hash_bytes(&r.st.targetMask, sizeof r.st.targetMask, h);
    h = hash_bytes(&r.st.topology, sizeof r.st.topology, h);
    h = hash_bytes(&r.st.cull, sizeof r.st.cull, h);
    h = hash_bytes(&r.st.frontCCW, sizeof r.st.frontCCW, h);
    h = hash_bytes(&r.st.depthControl, sizeof r.st.depthControl, h);
    h = hash_bytes(&r.st.depthClamp, sizeof r.st.depthClamp, h);
    h = hash_bytes(&r.st.intTargets, sizeof r.st.intTargets, h);
    h = hash_bytes(r.strides, sizeof r.strides, h);
    return h;
}
static uint64_t recipe_hash(const uint32_t* regs, Shader* vs, Shader* ps, uint64_t fsKey, const PipelineState& st) {
    return recipe_hash(make_recipe(regs, vs, ps, fsKey, st));
}
static uint64_t cached_content(PipelineRecipe r, const Shader* vs, const Shader* ps) {
    r.vsKey = (r.st.depthClamp && !R.features.depthClamp && vs->clampMod ? vs->clampMod : vs->mod)->hash;
    r.psKey = pixel_module(ps, r.st)->hash;
    return recipe_hash(r);
}
static uint64_t cached_content(const uint32_t* regs, Shader* vs, Shader* ps, uint64_t fsKey, const PipelineState& st) {
    return cached_content(make_recipe(regs, vs, ps, fsKey, st), vs, ps);
}

// progress of cache_load for the app's loading screen (cache_progress): 0 not started, 1 loading,
// 2 done; bytes of the file read and its size; shader variants prepared
static std::atomic<int> g_cache_state{0};
static std::atomic<uint64_t> g_cache_done{0}, g_cache_total{0}, g_cache_shaders{0};
void cache_progress(uint64_t out[4]) {
    out[0] = (uint64_t)g_cache_state.load();
    out[1] = g_cache_done.load();
    out[2] = g_cache_total.load();
    out[3] = g_cache_shaders.load();
}

// load and replay the recipes; runs once on the render thread before the first draw
// Translate one recorded state: regs hold its registers; the program and the
// fetch shader go to guest memory so the normal translation path can read them. One host-only
// scratch buffer is reused: translation keeps no pointer into it, and a buffer per record would run
// out of guest memory for a large cache (100k+ variants). Null for a vertex shader without a usable
// fetch shader.
struct ReplaySetup {
    bool ok = false;  // false: a vertex shader without a usable fetch shader
    LatteFetchShader* fs = nullptr;
    uint64_t fsKey = 0, key = 0;
    PsLink link;
};
static ReplaySetup replay_setup(uint32_t* regs, bool vertex, const uint8_t* code, uint32_t size, const uint8_t* fsBytes,
                                uint32_t fsSize, bool linked, uint32_t vsMask) {
    static uint32_t scratch = 0, scratchSize = 0;
    uint32_t need = ((size + 0xFF) & ~0xFFu) + fsSize;
    if (need > scratchSize) {
        scratchSize = std::max<uint32_t>(need * 2, 0x10000);
        scratch = mem::host_alloc(scratchSize, 0x100);
    }
    uint32_t prog = scratch;
    memcpy(mem::ptr(prog), code, size);
    uint32_t fsProg = 0;
    if (fsSize) {
        fsProg = scratch + ((size + 0xFF) & ~0xFFu);
        memcpy(mem::ptr(fsProg), fsBytes, fsSize);
    }
    // program_hash remembers hashes by address within a frame: forget the scratch buffer's, or a
    // record whose program has the size of the previous one would get its hash (and the previous
    // program's key: a wrong shader for a live draw, e.g. a black sky)
    g_program_hashes.erase(prog);
    program_hot(prog).addr = 0;
    g_fetch_last.frame = ~0ull;
    if (fsSize) {
        g_program_hashes.erase(fsProg);
        program_hot(fsProg).addr = 0;
        g_fetch_addr[(fsProg >> 6) & 511u].frame = ~0ull;
    }
    regs[vertex ? mmSQ_PGM_START_VS : mmSQ_PGM_START_PS] = prog >> 8;
    if (fsSize) regs[mmSQ_PGM_START_FS] = fsProg >> 8;
    ReplaySetup r;
    r.fs = vertex ? get_fetch_shader(regs, &r.fsKey) : nullptr;
    if (vertex && !r.fs) return r;
    r.link = linked ? ps_link_mask(regs, vsMask) : PsLink{};
    r.key = shader_key(regs, vertex, r.fsKey, r.link);
    r.ok = true;
    return r;
}
namespace {
constexpr uint32_t kMaxCacheRecBytes = 32u << 20;

std::unordered_map<uint64_t, uint32_t> g_use;  // key -> the counted session it was last used in
uint32_t g_use_session = 0;                   // this session's number once it counts
std::string g_use_path;
size_t g_used_merged = 0;                     // g_used_keys entries in g_use
std::atomic<bool> g_use_writing{false};
double g_use_saved_at = 0, g_use_loaded_at = 0;
bool g_use_counted = false;

uint32_t cache_keep_sessions() {
    static const uint32_t n = getenv("PAINTSPLASH_CACHE_KEEP_SESSIONS") ? (uint32_t)atoi(getenv("PAINTSPLASH_CACHE_KEEP_SESSIONS")) : 6;
    return n;
}

// returns the sessions counted so far; g_use gets the keys used in the last cache_keep_sessions() of them
uint32_t shader_use_load(const std::string& path) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return 0;
    uint32_t hdr[4] = {};
    uint32_t sessions = 0;
    if (fread(hdr, sizeof hdr, 1, f) == 1 && !memcmp(hdr, "PSHU", 4) && hdr[1] == 1) {
        sessions = hdr[2];
        const uint32_t keep = cache_keep_sessions();
        std::vector<uint8_t> raw((size_t)hdr[3] * 12);
        if (fread(raw.data(), 1, raw.size(), f) == raw.size()) {
            g_use.reserve(hdr[3]);
            for (size_t i = 0; i < hdr[3]; i++) {
                uint64_t key;
                uint32_t last;
                memcpy(&key, &raw[i * 12], 8);
                memcpy(&last, &raw[i * 12 + 8], 4);
                if (!keep || last + keep > sessions) g_use[key] = last;
            }
        }
    }
    fclose(f);
    return sessions;
}

void shader_use_write(std::vector<uint8_t> data, std::string path) {
    std::string tmp = path + ".tmp";
    if (FILE* f = fopen(tmp.c_str(), "wb")) {
        bool ok = fwrite(data.data(), 1, data.size(), f) == data.size();
        ok = fclose(f) == 0 && ok;
        if (ok) rename(tmp.c_str(), path.c_str());
        else remove(tmp.c_str());
    }
    g_use_writing = false;
}
}  // namespace

static void shader_use_save() {
    if (g_use_path.empty() || g_use_writing) return;
    const double now = now_ms();
    static const double every = (getenv("PAINTSPLASH_CACHE_USE_SAVE_S") ? atof(getenv("PAINTSPLASH_CACHE_USE_SAVE_S")) : 30) * 1000;
    if (now - g_use_saved_at < every) return;
    const bool counts = now - g_use_loaded_at >= every * 10;
    if (g_used_merged == g_used_keys.size() && (g_use_counted || !counts || g_used_keys.empty())) return;
    g_use_counted = counts;
    g_use_saved_at = now;
    for (; g_used_merged < g_used_keys.size(); g_used_merged++) g_use[g_used_keys[g_used_merged]] = g_use_session;
    std::vector<uint8_t> data(16 + g_use.size() * 12);
    uint32_t hdr[4] = {0, 1, counts ? g_use_session : g_use_session - 1, (uint32_t)g_use.size()};
    memcpy(hdr, "PSHU", 4);
    memcpy(data.data(), hdr, 16);
    size_t at = 16;
    for (auto& [key, last] : g_use) {
        memcpy(&data[at], &key, 8);
        memcpy(&data[at + 8], &last, 4);
        at += 12;
    }
    g_use_writing = true;
    std::thread([](std::vector<uint8_t> file, std::string path) {
        platform::LowPriority low;
        shader_use_write(std::move(file), std::move(path));
    }, std::move(data), g_use_path).detach();
    LOG("[gfx] shader cache: %zu variants used this session, %zu in the last %u sessions", g_used_keys.size(), g_use.size(),
        cache_keep_sessions());
}

static size_t heap_used() {
#ifdef __APPLE__
    return 0;
#else
    return (size_t)mallinfo().uordblks;
#endif
}

struct CacheRecord {
    long at = 0;
    uint32_t hdr[3] = {};
    std::vector<uint8_t> packed, raw;
    bool whole = false;
};

static std::vector<CacheRecord> cache_records(FILE* f) {
    std::vector<CacheRecord> records;
    while (records.size() < 1024) {
        CacheRecord r;
        r.at = ftell(f);
        if (fread(r.hdr, sizeof r.hdr, 1, f) != 1 || r.hdr[1] > kMaxCacheRecBytes || r.hdr[2] > kMaxCacheRecBytes) break;
        r.packed.resize(r.hdr[2]);
        if (fread(r.packed.data(), 1, r.hdr[2], f) != r.hdr[2]) break;
        records.push_back(std::move(r));
    }
    std::atomic<size_t> next{0};
    on_cores([&] {
        for (size_t i; (i = next++) < records.size();) {
            CacheRecord& r = records[i];
            r.raw.resize(r.hdr[1]);
            uLongf size = r.hdr[1];
            r.whole = uncompress(r.raw.data(), &size, r.packed.data(), r.hdr[2]) == Z_OK && size == r.hdr[1];
        }
    });
    return records;
}

static size_t evict_pipelines(size_t keep, uint64_t minAge);

static void make_changed_pipelines() {
    struct Changed { const PipelineRecipe* r; Shader *vs, *ps; LatteFetchShader* fs; };
    std::vector<Changed> changed;
    std::unordered_set<uint64_t> seen;
    const bool renew = g_modules_new * 2 > g_modules.size();
    size_t fresh = 0;
    for (const PipelineRecipe& r : g_pending_pipelines) {
        auto& shaders = active_shaders();
        const auto vs = shaders.find(r.vsKey), ps = shaders.find(r.psKey);
        const auto fs = g_fetch.find(r.fsKey);
        if (vs == shaders.end() || ps == shaders.end() || fs == g_fetch.end() || !fs->second || !vs->second->mod || !ps->second->mod ||
            r.st.topology == 0x11)
            continue;
        const uint64_t content = cached_content(r, vs->second, ps->second);
        if (!seen.insert(content).second) continue;
        const bool known = pipeline_cached(content);
        fresh += !known;
        if (renew || !known) changed.push_back({&r, vs->second, ps->second, fs->second});
    }
    if (!fresh) return;
    const double t0 = now_ms();
    const VkPipelineCache old = renew ? renew_pipeline_cache() : VK_NULL_HANDLE;
    LOG("[gfx] shader cache: %zu of %zu pipelines and %zu of %zu modules are new to this device%s", fresh, seen.size(), g_modules_new,
        g_modules.size(), old ? ", the driver's cache starts again" : "");
    auto wait_until = [](int most) {
        while (g_compiles_in_flight > most) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    };
    static std::vector<uint32_t> regs(0x10000);
    const uint64_t loaded = g_cache_done, left = g_cache_total - loaded;
    double saved = t0;
    more_workers();
    g_cache_replaying = g_building_ahead = g_making_changed = true;
    for (size_t i = 0; i < changed.size(); i++) {
        const Changed& c = changed[i];
        wait_until(64);
        compile_deferred(c.vs);
        compile_deferred(c.ps);
        if (c.r->st.depthClamp && c.vs->clampMod) wait_until(0);
        for (int k = 0; k < 16; k++) regs[mmSQ_VTX_ATTRIBUTE_BLOCK_START + k * 7 + 2] = c.r->strides[k];
        get_pipeline(regs.data(), c.vs, c.ps, c.fs, c.r->fsKey, c.r->st);
        g_cache_done = loaded + left * i / changed.size();
        if (low_memory() && i % 256 == 255) {
            wait_until(0);
            evict_pipelines(0, 0);
        }
        if (now_ms() - saved > 10000) {
            request_cache_saves();
            saved = now_ms();
        }
    }
    wait_until(0);
    if (low_memory()) evict_pipelines(0, 0);
    g_cache_replaying = g_building_ahead = g_making_changed = false;
    request_cache_saves();
    if (old) vkDestroyPipelineCache(R.device, old, nullptr);
    LOG("[gfx] shader cache: %zu pipelines made before the game goes on (%.1f s)", changed.size(), (now_ms() - t0) / 1000);
}

static void cache_load() {
    struct Done { ~Done() { g_cache_state = 2; } } done;  // on every way out
    g_cache_state = 1;
    std::string path = cache_path();
    if (path == "0") { g_cache_disabled = true; return; }
    size_t slash = path.find_last_of('/');
    spirv_cache_open_local(slash == std::string::npos ? std::string(".") : path.substr(0, slash));
    const size_t heap0 = heap_used();
    double t0 = now_ms();
    g_use_saved_at = g_use_loaded_at = t0;
    g_use_path = path + ".use";
    const uint32_t sessions = shader_use_load(g_use_path);
    g_use_session = sessions + 1;
    spirv_cache_session(g_use_session);
    size_t shaders = 0, pipelines = 0;
    // compaction: the records to keep (offset, bytes), the variants they give, what was dropped
    const bool compact = cache_keep_sessions() && sessions >= cache_keep_sessions();
    struct Kept { long at; uint32_t bytes; };
    std::vector<Kept> kept;
    std::vector<std::pair<PipelineRecipe, Kept>> pipeRecs;
    std::unordered_set<uint64_t> keptKeys;
    size_t dropped = 0;
    uint64_t droppedBytes = 0, fileBytes = 0, fileSize = 0;
    if (FILE* f = fopen(path.c_str(), "rb")) {
        if (fseek(f, 0, SEEK_END) == 0) {
            long size = ftell(f);
            if (size > 0) g_cache_total = fileSize = (uint64_t)size;
            rewind(f);
        }
        static std::vector<uint32_t> regs(0x10000);
        g_cache_replaying = true;
        g_defer_compiles = true;
        long good = 0;
        std::vector<CacheRecord> records;
        for (size_t place = 0;; place++) {
            good = (long)fileBytes;
            if (place == records.size()) records = cache_records(f), place = 0;
            if (records.empty() || !records[place].whole) break;
            const auto& [recAt, hdr, packed, raw, whole] = records[place];
            const uint8_t* p = raw.data();
            const uint8_t* end = p + raw.size();
            const uint32_t recBytes = (uint32_t)sizeof hdr + hdr[2];
            fileBytes = (uint64_t)recAt + recBytes;
            if (hdr[0] == kRecPipelineVk) {
                PipelineRecipe r;
                if (raw.size() == sizeof r && get(p, end, r)) {
                    if (compact) pipeRecs.push_back({r, Kept{recAt, recBytes}});
                    else g_pending_pipelines.push_back(r);
                    pipelines++;
                }
                continue;
            }
            if (hdr[0] != kRecShader && hdr[0] != kRecShaderLinked && hdr[0] != kRecShaderAnyInputs) continue;
            const bool linked = hdr[0] != kRecShader, anyInputs = hdr[0] == kRecShaderAnyInputs;
            uint32_t vertex, size, fsSize, n;
            if (!get(p, end, vertex) || !get(p, end, size) || !get(p, end, fsSize) || !get(p, end, n)) break;
            if ((uint64_t)size + fsSize + (uint64_t)n * 8 + (linked ? 4 : 0) > (uint64_t)(end - p)) break;
            const uint8_t* code = p;
            const uint8_t* fsBytes = p + size;
            p += size + fsSize;
            std::fill(regs.begin(), regs.end(), 0);
            for (uint32_t i = 0; i < n; i++) {
                uint32_t r, val;
                get(p, end, r);
                get(p, end, val);
                if (r < regs.size()) regs[r] = val;
            }
            uint32_t mask = 0;
            if (linked) get(p, end, mask);
            ReplaySetup rs = replay_setup(regs.data(), vertex != 0, code, size, fsBytes, fsSize, linked, mask);
            if (!rs.ok) continue;
            if (anyInputs) rs.key ^= kAnyInputs;
            if (compact) {
                // not used lately, or a second record of a variant
                if (!rs.key || !g_use.count(rs.key) || !keptKeys.insert(rs.key).second) {
                    dropped++;
                    droppedBytes += recBytes;
                    continue;
                }
                kept.push_back({recAt, recBytes});
            }
            get_shader_uncached(regs.data(), vertex != 0, rs.fs, rs.fsKey, rs.link, anyInputs);
            shaders++;
            if (!g_cache_done && g_cache_total == fileSize && (g_modules_new || !cached_pipelines_known())) g_cache_total = fileSize * 5;
            if ((shaders & 255) == 0) {
                g_cache_shaders = shaders;
                g_cache_done = (uint64_t)recAt;
            }
        }
        if (good >= 0 && (uint64_t)good < fileSize && !ferror(f)) {
            LOG("[gfx] shader cache: %llu damaged bytes at the end removed", (unsigned long long)(fileSize - good));
            truncate(path.c_str(), good);
        }
        if (compact) {
            // pipelines: once each, and only with both shaders kept (or used lately)
            std::unordered_set<std::string> seen;
            size_t pipesKept = 0;
            for (auto& [r, rec] : pipeRecs) {
                auto usable = [&](uint64_t k) { return keptKeys.count(k) || g_use.count(k); };
                if (!usable(r.vsKey) || !usable(r.psKey) || !seen.insert(std::string((const char*)&r, sizeof r)).second) {
                    droppedBytes += rec.bytes;
                    continue;
                }
                g_pending_pipelines.push_back(r);
                kept.push_back(rec);
                pipesKept++;
            }
            LOG("[gfx] shader cache: %zu variants kept (used in the last %u sessions), %zu dropped; %zu of %zu pipeline records "
                "kept", keptKeys.size(), cache_keep_sessions(), dropped, pipesKept, pipeRecs.size());
            pipeRecs = {};
            // rewrite the file without the dropped records once they're worth it
            if (droppedBytes >= (16u << 20) || droppedBytes * 5 >= fileBytes) {
                double tc = now_ms();
                std::string tmp = path + ".tmp";
                bool ok = false;
                uint64_t newBytes = 0;
                if (FILE* o = fopen(tmp.c_str(), "wb")) {
                    std::sort(kept.begin(), kept.end(), [](const Kept& a, const Kept& b) { return a.at < b.at; });
                    std::vector<uint8_t> buf;
                    ok = true;
                    for (auto& k : kept) {
                        buf.resize(k.bytes);
                        if (fseek(f, k.at, SEEK_SET) != 0 || fread(buf.data(), 1, k.bytes, f) != k.bytes ||
                            fwrite(buf.data(), 1, k.bytes, o) != k.bytes) { ok = false; break; }
                        newBytes += k.bytes;
                    }
                    ok = ok && fflush(o) == 0 && fsync(fileno(o)) == 0;
                    ok = fclose(o) == 0 && ok;
                }
                fclose(f);
                f = nullptr;
                if (ok && rename(tmp.c_str(), path.c_str()) == 0)
                    LOG("[gfx] shader cache compacted: %.1f -> %.1f MB (%.0f ms)", fileBytes / 1048576.0, newBytes / 1048576.0,
                        now_ms() - tc);
                else {
                    remove(tmp.c_str());
                    LOG("[gfx] shader cache: compacting failed, the file stays as it was");
                }
            }
        }
        if (f) fclose(f);
        g_cache_replaying = false;
        g_defer_compiles = false;
    }
    make_changed_pipelines();
    if (low_memory() && !g_pending_pipelines.empty()) {  // no pipelines made ahead (the shaders are)
        LOG("[gfx] low memory device: %zu cached pipelines made when first drawn, not ahead", g_pending_pipelines.size());
        g_pending_pipelines = {};
    }
    g_cache_state = 1;
    g_cache_out = fopen(path.c_str(), "ab");
    if (shaders || pipelines)
        LOG("[gfx] shader cache: replayed %zu shaders, %zu pipelines queued (%.0f ms) from %s", shaders, pipelines,
            now_ms() - t0, path.c_str());
    if (getenv("PAINTSPLASH_MEM_LOG")) {
        std::unordered_set<const LatteDecompilerShader*> decs;
        size_t bindings = 0;
        auto& shaders = active_shaders();
        for (auto& [key, sh] : shaders) {
            if (sh->dec) decs.insert(sh->dec);
            bindings += sh->bindings.capacity() * sizeof(VkDescriptorSetLayoutBinding);
        }
        LOG("[mem] shader cache replay: native heap +%zu MB; %zu shaders (%zu B each, bindings %zu MB), %zu translations "
            "(LatteDecompilerShader %zu B each), %zu modules, g_shaders buckets %zu",
            (heap_used() - heap0) >> 20, shaders.size(), sizeof(Shader), bindings >> 20, decs.size(),
            sizeof(LatteDecompilerShader), g_modules.size(), shaders.bucket_count());
    }
}

// build queued pipelines whose shaders have finished compiling, at most `budget` of them and only
// while fewer than `maxInFlight` compiles are running; recipes that can't be resolved are dropped
static size_t g_recipes_built, g_recipes_dropped;
// Each call checks at most kChecksPerCall recipes and resumes from a
// cursor on the next: the queue holds hundreds of thousands at startup, and walking all of it every
// frame (three lookups each) was most of the render thread's time (from the original project).
static void build_pending_pipelines(int budget, int maxInFlight) {
    if (g_pending_pipelines.empty()) return;
    static std::vector<uint32_t> regs(0x10000);
    static size_t cursor = 0;
    constexpr size_t kChecksPerCall = 2048;
    size_t checks = kChecksPerCall;
    g_cache_replaying = true;
    g_building_ahead = true;
    if (cursor >= g_pending_pipelines.size()) cursor = 0;
    for (size_t i = cursor; !g_pending_pipelines.empty() && checks > 0 && budget > 0 && g_compiles_in_flight < maxInFlight;
         checks--) {
        if (i >= g_pending_pipelines.size()) i = 0;  // wrap around to the start
        cursor = i;
        PipelineRecipe& r = g_pending_pipelines[i];
        auto& shaders = active_shaders();
        auto vi = shaders.find(r.vsKey), pi = shaders.find(r.psKey);
        auto fi = g_fetch.find(r.fsKey);
        if (vi == shaders.end() || pi == shaders.end() || fi == g_fetch.end() || !fi->second ||
            shader_state(vi->second) == CS_FAILED || shader_state(pi->second) == CS_FAILED || r.st.topology == 0x11) {
            g_pending_pipelines[i] = g_pending_pipelines.back();  // unusable recipe
            g_pending_pipelines.pop_back();
            g_recipes_dropped++;
            continue;
        }
        compile_deferred(vi->second);
        compile_deferred(pi->second);
        if (shader_state(vi->second) != CS_READY || shader_state(pi->second) != CS_READY) { i++; continue; }
        for (int k = 0; k < 16; k++) regs[mmSQ_VTX_ATTRIBUTE_BLOCK_START + k * 7 + 2] = r.strides[k];
        get_pipeline(regs.data(), vi->second, pi->second, fi->second, r.fsKey, r.st);
        g_pending_pipelines[i] = g_pending_pipelines.back();
        g_pending_pipelines.pop_back();
        g_recipes_built++;
        budget--;
    }
    g_building_ahead = false;
    g_cache_replaying = false;
}

// the game holds without frames (gx2::warm_while_held, every ~20 ms): the startup warming with
// every compile thread busy, nothing of the game's to keep smooth
void cache_warm_held() {
    static const int maxInFlight = 16;
    g_cache_replaying = true;
    for (int n = 0; n < 16 && !g_deferred_modules.empty() && g_compiles_in_flight < maxInFlight;) {
        Module* m = g_deferred_modules.back();
        g_deferred_modules.pop_back();
        if (m->state == CS_DEFERRED) { start_module(m); n++; }
    }
    g_cache_replaying = false;
    build_pending_pipelines(16, maxInFlight);
    static double t0 = now_ms();
    static bool logged = false;
    if (!logged && g_pending_pipelines.empty() && g_deferred_modules.empty() && g_compiles_in_flight == 0) {
        logged = true;
        LOG("[gfx] shader cache warmed while the game waited: %zu pipelines built, %zu unresolved, %.1f s", g_recipes_built,
            g_recipes_dropped, (now_ms() - t0) / 1000.0);
    }
}

// build cached pipelines whose shaders have finished compiling; a few per frame
static void pipeline_budget_step();

static std::atomic<int> g_mem_headroom{-1};
void set_memory_headroom(int mb) { g_mem_headroom = mb; }
int memory_headroom() { return g_mem_headroom.load(std::memory_order_relaxed); }
void cache_warm_step() {
    static const bool few = std::thread::hardware_concurrency() <= 4;
    const int maxInFlight = !few ? std::max(1, (int)compile_threads() - 1) : g_game_waiting > 0 ? 0 : 1;
    static bool queued = false;
    if (!g_pending_pipelines.empty()) queued = true;
    const double t0 = platform::detailed_log() ? now_ms() : 0;
    build_pending_pipelines(8, maxInFlight);
    g_cache_replaying = true;
    for (int n = 0; n < 8 && !g_deferred_modules.empty() && g_compiles_in_flight < maxInFlight;) {
        Module* m = g_deferred_modules.back();
        g_deferred_modules.pop_back();
        if (m->state == CS_DEFERRED) { start_module(m); n++; }
    }
    g_cache_replaying = false;
    if (t0) g_t_warm += now_ms() - t0;
    if ((R.frame & 255) == 0) shader_use_save();
    if (g_pending_pipelines.empty()) free_modules();
    pipeline_budget_step();
    if (queued && g_pending_pipelines.empty()) {
        queued = false;
        LOG("[gfx] background pipelines done by frame %llu: %zu built, %zu unresolved", (unsigned long long)R.frame,
            g_recipes_built, g_recipes_dropped);
    }
}

enum Skip { SK_GS, SK_RASTER_KILL, SK_NO_FETCH, SK_NO_SHADER, SK_NO_TARGET, SK_PRIM, SK_PASS, SK_PIPELINE, SK_CULL, SK_SCISSOR, SK_COMPILING,
            SK_DROPPED_DEPTH, SK_DROPPED_COLOR, SK_PIPE_COMPILING, SK_SHADOW, SK_EFFECT_OFF, SK_COUNT };
static uint64_t g_skip[SK_COUNT];
uint64_t g_draws_left_out = 0;
static uint64_t g_any_input_draws = 0;
static const char* kSkipNames[SK_COUNT] = {"geometry-shader", "raster-kill", "no-fetch-shader", "shader-failed", "no-target",
                                           "unsupported-prim", "no-pass", "pipeline-failed", "cull-all", "empty-scissor",
                                           "compiling", "dropped-depth", "dropped-color", "pipeline-compiling", "shadow", "effect-off"};

void report_stats(double frames) {
    char buf[512];
    int n = 0;
    for (int i = 0; i < SK_COUNT; i++)
        if (g_skip[i]) n += snprintf(buf + n, sizeof buf - n, " %s=%llu", kSkipNames[i], (unsigned long long)g_skip[i]);
    if (n) LOG("[gfx] skipped draws:%s", buf);
    if (platform::detailed_log()) LOG("[gfx] last %.0f frames, draws/frame without assumptions: %.2f", frames, g_any_input_draws / frames);
    g_any_input_draws = 0;
    if (g_waited_n) LOG("[gfx] waited for compiles: %llu draws %.0f ms", (unsigned long long)g_waited_n, g_waited_ms);
    if (g_slow_pipelines.on()) {
        std::lock_guard<std::mutex> lk(g_recording_waited_m);
        LOG("[gfx] slow pipelines: new ones take %.0f ms; the recording waited for %llu of them, %.0f ms; %zu not made twice",
            g_slow_pipelines.average(), (unsigned long long)g_recording_waited_n, g_recording_waited_ms, g_pipelines_shared);
    }
    {
        static const char* const names[kBuiltKinds] = {"with a new shader", "new pairs of known shaders", "known pairs in a new state"};
        std::string line;
        for (int i = 0; i < kBuiltKinds; i++) {
            const BuildTimes& b = g_built[i];
            char part[160];
            snprintf(part, sizeof part, "%s%llu %s: %.0f ms (%llu over 5 ms, longest %.0f)", i ? "; " : "", (unsigned long long)b.n, names[i],
                     b.us / 1000.0, (unsigned long long)b.slow, b.most / 1000.0);
            line += part;
        }
        LOG("[gfx] pipelines built: %s", line.c_str());
    }
    LOG("[gfx] %zu shaders (%zu distinct modules, %zu SPIR-V from disk, %zu freed, %zu made again), %zu pipelines; ms decompile "
        "%.0f, spirv %.0f, pipeline %.0f",
        active_shaders().size(), g_modules.size(), g_spv_disk_hits.load(), g_modules_freed, g_modules_remade, g_pipelines.size(), g_t_decompile,
        g_t_spirv_us / 1000.0,
        g_t_pipeline_us / 1000.0);
    {  // where compile stutter comes from: the game's compiles waiting in the queue, or render thread time
        static double lastDecompile = 0, lastWarm = 0;
        static uint64_t lastTranslations = 0;
        uint64_t jobs = g_game_jobs.exchange(0), wait = g_game_wait_us.exchange(0), run = g_game_run_us.exchange(0);
        uint64_t waitMax = g_game_wait_max_us.exchange(0), runMax = g_game_run_max_us.exchange(0);
        LOG("[gfx] last %.0f frames, game compiles: %llu (queue wait avg %.1f max %.1f ms, compile avg %.1f max %.1f ms); render "
            "thread: translating %llu shaders %.2f ms/frame, background warm-up %.2f ms/frame; narrow keys (mode %d): %llu "
            "translations reused, %llu checked, %llu differ", frames,
            (unsigned long long)jobs, jobs ? wait / 1000.0 / jobs : 0.0, waitMax / 1000.0, jobs ? run / 1000.0 / jobs : 0.0,
            runMax / 1000.0, (unsigned long long)(g_translations - lastTranslations), (g_t_decompile - lastDecompile) / frames,
            (g_t_warm - lastWarm) / frames, g_narrow_mode, (unsigned long long)g_narrow_reused, (unsigned long long)g_narrow_checked,
            (unsigned long long)g_narrow_differ);
        lastDecompile = g_t_decompile;
        lastWarm = g_t_warm;
        lastTranslations = g_translations;
        if (!g_narrow_diff.empty()) {  // (cumulative) parts that tell same-translation variants apart
            std::vector<std::pair<uint64_t, std::string>> v;
            for (auto& [name, count] : g_narrow_diff) v.push_back({count, name});
            std::sort(v.rbegin(), v.rend());
            std::string line;
            for (size_t i = 0; i < v.size() && i < 12; i++) line += " " + v[i].second + "=" + std::to_string(v[i].first);
            LOG("[gfx] narrow key check, same translation but differing:%s", line.c_str());
        }
    }
    extern uint64_t g_stat_full_checks, g_stat_uploads, g_stat_invalidates, g_stat_invalidated_surfaces, g_stat_texture_stale;
    LOG("[gfx] last %.0f frames: %llu full texture checks, %llu uploads, %llu invalidates marking %llu surfaces; %llu texture "
        "changes the write tracking missed", frames,
        (unsigned long long)g_stat_full_checks, (unsigned long long)g_stat_uploads, (unsigned long long)g_stat_invalidates,
        (unsigned long long)g_stat_invalidated_surfaces, (unsigned long long)g_stat_texture_stale);
    g_stat_full_checks = g_stat_uploads = g_stat_invalidates = g_stat_invalidated_surfaces = g_stat_texture_stale = 0;
    LOG("[gfx] last %.0f frames, KiB/frame copied: vertices %.0f (+%.0f large, once per submission; %.0f reused), uniform blocks %.0f "
        "(%.0f reused), uniform vars %.0f", frames,
        g_bytes_vtx / frames / 1024, g_bytes_vtx_shared / frames / 1024, g_bytes_vtx_reused / frames / 1024, g_bytes_ubo / frames / 1024,
        g_bytes_ubo_reused / frames / 1024, g_bytes_vars / frames / 1024);
    g_bytes_vtx = g_bytes_vtx_shared = g_bytes_ubo = g_bytes_vars = g_bytes_vtx_reused = g_bytes_ubo_reused = 0;
    LOG("[gfx] last %.0f frames, draws/frame: %.0f with state reused, %.0f resolved; indices %.0f reused, %.0f kept, %.0f built "
        "(%zu kept, %u KiB of the buffer)", frames,
        g_fast_draws / frames, g_slow_draws / frames, g_index_reused / frames, g_index_kept / frames, g_index_built / frames,
        keepidx::kept.size(), keepidx::A.top / 1024);
    g_index_reused = g_index_built = g_index_kept = 0;
    if (g_draw_prof) {
        const double inv = 1.0 / (frames * 1e6);
        LOG("[gfx] draw cpu ms/frame: slowSh %.2f slowTgt %.2f idx %.2f recState+vb %.2f vars %.2f ubo %.2f desc %.2f cmd %.2f",
            g_dprof.slowSh * inv, g_dprof.slowTgt * inv, g_dprof.indices * inv, g_dprof.recState * inv,
            g_dprof.recVars * inv, g_dprof.recUbo * inv, g_dprof.recDesc * inv, g_dprof.recCmd * inv);
        LOG("[gfx] cache/f: postSh hit=%.0f noPass=%.0f cond=%.0f key=%.0f tgt=%.0f tex=%.0f | varsMemo hit=%.0f miss=%.0f off=%.0f | texCache hit=%.0f miss=%.0f skip=%.0f",
            g_dprof.psHit / frames, g_dprof.psNoPass / frames, g_dprof.psCond / frames, g_dprof.psMissKey / frames,
            g_dprof.psMissTgt / frames, g_dprof.psTexFail / frames, g_dprof.vmHit / frames, g_dprof.vmMiss / frames,
            g_dprof.vmNoMemo / frames, g_dprof.tcHit / frames, g_dprof.tcMiss / frames, g_dprof.tcSkip / frames);
        g_dprof = {};
    }
    {
        static uint64_t passes0 = 0;
        LOG("[gfx] last %.0f frames, render passes/frame: %.1f begun by draws; %.1f textures made ready before their pass, %.1f "
            "first read inside one (ended it)", frames, (g_pass_serial - passes0) / frames, g_pass_prefetched / frames, g_pass_splits_seen / frames);
        passes0 = g_pass_serial;
        g_pass_prefetched = g_pass_splits_seen = 0;
    }
    LOG("[gfx] last %.0f frames, program hashes/frame: %.0f looked up, %.0f from the map (%zu addresses); %llu changed unannounced", frames,
        g_program_lookups / frames, g_program_map_lookups / frames, g_program_hashes.size(), (unsigned long long)g_program_stale);
    g_program_lookups = g_program_map_lookups = g_program_stale = 0;
    LOG("[gfx] last %.0f frames, shader keys/frame: %.0f looked up, %.0f from the map", frames, g_shader_lookups / frames, g_shader_map_lookups / frames);
    g_shader_lookups = g_shader_map_lookups = 0;
    LOG("[gfx] kept vertex buffers: %llu (%.1f MiB), %.0f KiB/frame reused", (unsigned long long)g_keep_count, g_keep_bytes / 1048576.0,
        g_keep_reused / frames / 1024);
    g_keep_reused = 0;
    if (g_stale_reuses) LOG("[gfx] write tracking: %llu reuses were outdated (written without a flush)", (unsigned long long)g_stale_reuses);
    g_stale_reuses = 0;
    g_fast_draws = g_slow_draws = 0;
}

static const bool g_keep_vertices = g_track_writes && (!getenv("PAINTSPLASH_KEEP_VERTICES") || atoi(getenv("PAINTSPLASH_KEEP_VERTICES")) != 0);
namespace keepvtx {
struct Kept { VkBuffer buf; VmaAllocation alloc; uint8_t* ptr; uint64_t gen, used, srcHash; uint32_t size; bool isSwapped; };
struct Seen { uint64_t gen, frame; uint8_t drops; };
FlatTable<Kept> kept;
std::unordered_map<uint64_t, Seen> seen;
void drop(const Kept& k) {  // (the caller updates the counts)
    VkBuffer b = k.buf;
    VmaAllocation a = k.alloc;
    on_complete([b, a] { vmaDestroyBuffer(R.vma, b, a); });
}
}  // namespace keepvtx

static Upload kept_vertex_buffer(uint32_t addr, uint32_t size, const SwapVertices* swap, bool& handled) {
    handled = false;
    const bool on = g_keep_vertices;
    if (!on || size < 1024) return {};
    using namespace keepvtx;
    static uint64_t lastSweep = 0;
    constexpr uint64_t kMaxBytes = 96ull << 20;
    if (R.frame - lastSweep >= 256) {  // unused for ~20 s: freed; old candidates forgotten
        lastSweep = R.frame;
        kept.erase_if([](uint64_t, const Kept& k) {
            if (R.frame - k.used <= 600) return false;
            g_keep_bytes -= k.size;
            g_keep_count--;
            drop(k);
            return true;
        });
        for (auto it = seen.begin(); it != seen.end();)
            it = R.frame - it->second.frame > 600 && it->second.drops < 2 ? seen.erase(it) : std::next(it);
    }
    uint64_t key = (uint64_t)addr << 32 | size;
    if (swap) key = FlatTable<Kept>::mix(key ^ swap->sig);
    if (Kept* k = kept.find(key)) {
        bool same = memw::unchanged_since(addr, size, k->gen);
        if (same && R.uploadCached && k->used != R.frame && (((addr >> 6) + R.frame) & 255) == 0) {
            const uint64_t gen = memw::now();
            const bool diff = k->isSwapped ? content_hash(mem::ptr(addr), size) != k->srcHash
                                           : memcmp(k->ptr, mem::ptr(addr), size) != 0;
            if (diff) {
                g_stale_reuses++;
                same = false;
            } else {
                k->gen = gen;
            }
        }
        if (same) {
            k->used = R.frame;
            g_keep_reused += size;
            handled = true;
            return Upload{k->buf, 0, k->ptr};
        }
        drop(*k);  // rewritten: transient copies again until it proves stable
        g_keep_bytes -= k->size;
        g_keep_count--;
        kept.erase(key);
        Seen& s = seen[key];
        s = {memw::now(), R.frame, (uint8_t)std::min(255, s.drops + 1)};
        return {};
    }
    auto s = seen.find(key);
    if (s == seen.end()) {
        seen[key] = {memw::now(), R.frame, 0};
        return {};
    }
    if (s->second.drops >= 2 || !memw::unchanged_since(addr, size, s->second.gen) || g_keep_bytes + size > kMaxBytes) {
        s->second.gen = memw::now();
        s->second.frame = R.frame;
        return {};
    }
    // unchanged since an earlier copy: keep this one
    Kept n{};
    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bi.size = size;
    bi.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
    VmaAllocationCreateInfo ai{};
    ai.usage = VMA_MEMORY_USAGE_AUTO;
    ai.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    ai.requiredFlags = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    ai.preferredFlags = VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
    VmaAllocationInfo info{};
    if (vmaCreateBuffer(R.vma, &bi, &ai, &n.buf, &n.alloc, &info) != VK_SUCCESS) return {};
    n.ptr = (uint8_t*)info.pMappedData;
    n.size = size;
    n.isSwapped = swap != nullptr;
    n.gen = memw::now();  // before the copy: a write during it makes the next use copy again
    if (swap) {
        n.srcHash = R.uploadCached ? content_hash(mem::ptr(addr), size) : 0;
        swap->copy_and_apply(mem::ptr(addr), size, n.ptr);
    } else {
        memcpy(n.ptr, mem::ptr(addr), size);
    }
    n.used = R.frame;
    g_bytes_vtx += size;
    g_keep_bytes += size;
    g_keep_count++;
    kept[key] = n;
    seen.erase(s);
    handled = true;
    return Upload{n.buf, 0, n.ptr};
}

static Upload wide_vertex_buffer(WideVertices& w, uint32_t addr, uint32_t size, bool spare) {
    command_buffer();
    SubmissionCopies& copies = w.copies[spare];
    if (R.cmdSerial != copies.serial) {
        copies.map.clear();
        copies.serial = R.cmdSerial;
    }
    const uint64_t key = (uint64_t)addr << 32 | size;
    SubmissionCopies::Copy* it = copies.map.find(key);
    if (g_track_writes && it && memw::unchanged_since(addr, size, it->gen)) return it->u;
    const uint64_t gen = memw::now();
    Upload u = upload_alloc((uint64_t)(size + w.stride - 1) / w.stride * w.wideStride, 16);
    w.convert(mem::ptr(addr), size, (uint8_t*)u.ptr, spare);
    copies.map[key] = {u, gen};
    return u;
}

static Upload vertex_buffer(uint32_t addr, uint32_t size, const SwapVertices* swap = nullptr) {
    struct Shared { Upload u; uint64_t gen; };
    static std::unordered_map<uint64_t, Shared> shared;
    static uint64_t sharedSerial = ~0ull;
    bool kept;
    Upload ku = kept_vertex_buffer(addr, size, swap, kept);
    if (kept) return ku;
    if (!swap && size < 64 * 1024) {
        static SubmissionCopies small;
        if (g_track_writes) return copy_tracked(small, addr, size, 16, g_bytes_vtx, g_bytes_vtx_reused);
        return copy_deduped(small, mem::ptr(addr), addr, size, 16, g_bytes_vtx, g_bytes_vtx_reused);
    }
    command_buffer();
    if (swap && size < 64 * 1024) {
        static SubmissionCopies smallSwapped;
        if (R.cmdSerial != smallSwapped.serial) {
            smallSwapped.map.clear();
            smallSwapped.serial = R.cmdSerial;
        }
        const uint64_t key = FlatTable<SubmissionCopies::Copy>::mix(((uint64_t)addr << 32 | size) ^ swap->sig);
        if (g_track_writes) {
            if (SubmissionCopies::Copy* it = smallSwapped.map.find(key); it && memw::unchanged_since(addr, size, it->gen)) {
                g_bytes_vtx_reused += size;
                return it->u;
            }
        }
        const uint64_t gen = memw::now();
        Upload u = upload_alloc(size, 16);
        swap->copy_and_apply(mem::ptr(addr), size, (uint8_t*)u.ptr);
        g_bytes_vtx += size;
        smallSwapped.map[key] = {u, gen};
        return u;
    }
    if (R.cmdSerial != sharedSerial) {  // transient memory is only valid within one submission
        shared.clear();
        sharedSerial = R.cmdSerial;
    }
    uint64_t key = (uint64_t)addr << 32 | size;
    if (swap) key = FlatTable<SubmissionCopies::Copy>::mix(key ^ swap->sig);
    auto it = shared.find(key);
    if (it != shared.end()) {
        bool same = g_track_writes ? memw::unchanged_since(addr, size, it->second.gen)
                                   : !swap && R.uploadCached && memcmp(it->second.u.ptr, mem::ptr(addr), size) == 0;
        if (same) return it->second.u;
    }
    uint64_t gen = memw::now();  // before the copy: a write during it makes the next use copy again
    Upload u;
    if (swap) {
        u = upload_alloc(size, 16);
        swap->copy_and_apply(mem::ptr(addr), size, (uint8_t*)u.ptr);
    } else {
        u = upload(mem::ptr(addr), size, 16);
    }
    g_bytes_vtx_shared += size;
    shared[key] = {u, gen};
    return u;
}

// ---------------------------------------------------------------- draws
// What a draw resolved (shaders, targets, textures, pipeline, viewport limits): reused by the next
// draws while only data registers change (see the fast path in draw)
struct Prepared {
    LatteFetchShader* fs = nullptr;
    Shader* vs = nullptr;
    Shader* ps = nullptr;
    Surface* colors[8] = {};
    Surface* depth = nullptr;
    uint32_t depthSlice = 0, w = 0, h = 0, sx = 0, sy = 0, ex = 0, ey = 0, depthControl = 0;
    float targetScale = 1.0f, k = 1.0f;     // x: image pixels per guest pixel
    float targetScaleY = 1.0f, ky = 1.0f;   // y (the image sizes are rounded)
    StageTextures vtex, ptex;
    Pipeline* pipe = nullptr;
    bool anyMesh = false;  // holds for another mesh with the same vertex layout, too
};
static Prepared g_prep;
static struct PrepKey {
    uint64_t gen, shaderGen, frame, writeSeq;
    size_t surfaces;
    uint64_t pass, kept;
    uint32_t prim, layout;
    bool occlusion, fast, valid;
} g_prep_key{};
static struct TargetCache {
    uint64_t targetGen = 0, frame = ~0ull, writeSeq = ~0ull, swapGen = ~0ull;
    size_t surfaces = 0;
    uint8_t psMask = 0, mask = 0;
    Surface* colors[8] = {};
    uint32_t colorSlices[8] = {};
    Surface* depth = nullptr;
    uint32_t depthSlice = 0;
    bool valid = false;
} g_target_cache;
static void prep_invalidate() {
    g_prep_key.valid = false;
    g_target_cache.valid = false;
}
// ---- pipelines freed: the least recently used, unused for minAge frames, until at most `keep` remain;
// only with no compile running (a background build writes its pipeline). Made again when a draw needs
// one (from the driver's pipeline cache: a few ms). The frame's prepared draw and the hot table may
// point to a freed one: both are dropped.
static size_t g_pipes_evicted;
static size_t evict_pipelines(size_t keep, uint64_t minAge) {
    if (g_compiles_in_flight != 0 || g_pipelines.size() <= keep) return 0;
    std::vector<std::pair<uint64_t, uint64_t>> old;  // last use, key
    for (auto& [h, pl] : g_pipelines)
        if (pl->status.load(std::memory_order_acquire) == CS_READY && R.frame >= pl->lastUse + minAge) old.push_back({pl->lastUse, h});
    size_t n = std::min(old.size(), g_pipelines.size() - keep);
    if (!n) return 0;
    std::partial_sort(old.begin(), old.begin() + n, old.end());
    for (size_t i = 0; i < n; i++) {
        auto it = g_pipelines.find(old[i].second);
        drop_pipeline(it->second);
        g_pipelines.erase(it);
        g_pipes_freed.insert(old[i].second);
    }
    g_pipe_hot.clear();
    g_prep_key.valid = false;
    g_pipes_evicted += n;
    return n;
}

static std::atomic<bool> g_trim{false};
void trim_memory() { g_trim = true; }

void give_back_made_again() {
    evict_unused_textures(true);
    keepvtx::kept.erase_if([](uint64_t, const keepvtx::Kept& k) { keepvtx::drop(k); return true; });
    g_keep_bytes = g_keep_count = 0;
}

void give_back_kept_buffers() {
    keepvtx::kept.erase_if([](uint64_t, const keepvtx::Kept& k) { vmaDestroyBuffer(R.vma, k.buf, k.alloc); return true; });
    keepvtx::seen.clear();
    g_keep_bytes = g_keep_count = 0;
    keepidx::kept.erase_if([](uint64_t, const keepidx::Kept&) { return true; });
    keepidx::seen.clear();
    for (auto& f : keepidx::A.free) f.clear();
    keepidx::A.top = 0;
    keepidx::A.tried = false;
    for (auto& p : keepidx::A.pieces) {
        if (p.buf) {
            vmaDestroyBuffer(R.vma, p.buf, p.alloc);
            p = {};
        }
    }
}

static void pipeline_budget_step() {
    static const size_t budget = getenv("PAINTSPLASH_PIPELINE_BUDGET") ? (size_t)atoi(getenv("PAINTSPLASH_PIPELINE_BUDGET")) : 3000;
    if (g_trim && g_compiles_in_flight == 0) {
        g_trim = false;
        const int headroom = memory_headroom();
        const bool critical = headroom >= 0 && headroom < 64;
        const size_t keep = critical ? 0 : (low_memory() ? 750 : 1500);
        const uint64_t age = critical ? 300 : 900;
        size_t n = evict_pipelines(keep, age);
        LOG("[gfx] memory low: %zu pipelines freed (keep %zu), %zu kept", n, keep, g_pipelines.size());
        return;
    }
    if (!low_memory() || R.frame % 300 != 0) return;
    if (size_t n = evict_pipelines(budget, 900))
        LOG("[gfx] pipeline budget: %zu unused for 30 s freed, %zu kept (%zu freed so far)", n, g_pipelines.size(), g_pipes_evicted);
}

static VkViewport guest_viewport(const uint32_t* regs, float k, float ky) {
    LATTE_PA_CL_CLIP_CNTL clipCntl;
    uint32_t clipRaw = regs[REGADDR::PA_CL_CLIP_CNTL];
    memcpy(&clipCntl, &clipRaw, 4);
    float xs = gx2::bitsf(regs[REGADDR::PA_CL_VPORT_XSCALE]), xo = gx2::bitsf(regs[REGADDR::PA_CL_VPORT_XOFFSET]);
    float ys = gx2::bitsf(regs[REGADDR::PA_CL_VPORT_YSCALE]), yo = gx2::bitsf(regs[REGADDR::PA_CL_VPORT_YOFFSET]);
    float zs = gx2::bitsf(regs[REGADDR::PA_CL_VPORT_ZSCALE]), zo = gx2::bitsf(regs[REGADDR::PA_CL_VPORT_ZOFFSET]);
    bool halfZ = clipCntl.get_DX_CLIP_SPACE_DEF();
    VkViewport vp{(xo - xs) * k, (yo - ys) * ky, xs * 2.0f * k, ys * 2.0f * ky, halfZ ? zo : zo - zs, zs + zo};
    if (vp.height == 0) vp.height = 1;  // Vulkan forbids an empty viewport
    if (vp.width <= 0) { vp.x += vp.width; vp.width = std::max(-vp.width, 1.0f); }
    vp.minDepth = std::clamp(vp.minDepth, 0.0f, 1.0f);
    vp.maxDepth = std::clamp(vp.maxDepth, 0.0f, 1.0f);
    return vp;
}

static float line_width(uint32_t cntl, float scale) {
    if (!R.features.wideLines) return 1.0f;
    const float* range = R.props.limits.lineWidthRange;
    return std::clamp(std::max((cntl & 0xFFFF) / 8.0f, 1.0f) * scale, range[0], range[1]);
}

static bool quad_corners(const uint32_t* regs, Shader* vs, const LatteFetchShader* fs, uint32_t indexType, uint32_t indexAddr,
                         uint32_t baseVertex, uint32_t count, float (&out)[4][4]) {
    if (!vs->positionTraced) {
        vs->positionTraced = true;
        vs->position = trace_position((const uint32_t*)mem::ptr(regs[mmSQ_PGM_START_VS] << 8), regs[mmSQ_PGM_START_VS + 1] * 2);
    }
    for (int c = 0; c < 4; c++) {
        const ShaderValue& v = vs->position[c];
        if (v.kind == ShaderValue::Unknown) return false;
        if (v.kind == ShaderValue::Constant) {
            for (auto& vertex : out) vertex[c] = v.value;
            continue;
        }
        if (v.kind == ShaderValue::PerVertex) {
            for (uint32_t i = 0; i < count; i++) {
                const uint64_t at = v.reg + (uint64_t)guest_index(indexType, indexAddr, i) + baseVertex;
                if (at > 255) return false;
                out[i][c] = gx2::bitsf(regs[mmSQ_ALU_CONSTANT0_0 + 0x400 + at * 4 + v.chan]);
            }
            continue;
        }
        if (v.reg < 1 || v.reg > 32) return false;
        const uint32_t* semantics = &regs[mmSQ_VTX_SEMANTIC_0];
        const uint32_t semantic = semantics[v.reg - 1];
        if (std::count(semantics, semantics + 32, semantic) != 1) return false;
        const LatteParsedFetchShaderAttribute* attribute = nullptr;
        for (auto* groups : {&fs->bufferGroups, &fs->bufferGroupsInvalid})
            for (auto& g : *groups)
                for (int j = 0; j < g.attribCount; j++) {
                    if (g.attrib[j].semanticId != semantic) continue;
                    if (attribute || groups != &fs->bufferGroups) return false;
                    attribute = &g.attrib[j];
                }
        if (!attribute || attribute->nfa != 2 || attribute->fetchType != LatteConst::VertexFetchType2::VERTEX_DATA ||
            attribute->endianSwap != LatteConst::VertexFetchEndianMode::SWAP_U32)
            return false;
        const uint32_t held = attribute->format == Latte::E_HWFMT::HWFMT_32_32_FLOAT         ? 2
                              : attribute->format == Latte::E_HWFMT::HWFMT_32_32_32_FLOAT    ? 3
                              : attribute->format == Latte::E_HWFMT::HWFMT_32_32_32_32_FLOAT ? 4
                                                                                             : 0;
        const uint32_t select = attribute->ds[v.chan];
        if (!held || select > 5) return false;
        const uint32_t* buffer = &regs[mmSQ_VTX_ATTRIBUTE_BLOCK_START + attribute->attributeBufferIndex * 7];
        const uint64_t size = (uint64_t)buffer[1] + 1, stride = (buffer[2] >> 11) & 0xFFFF;
        if (!buffer[0] || buffer[0] + size > 0x100000000ull) return false;
        for (uint32_t i = 0; i < count; i++) {
            if (select >= held) {
                out[i][c] = select == 5 ? 1.0f : 0.0f;
                continue;
            }
            const uint64_t at = (uint64_t)(guest_index(indexType, indexAddr, i) + baseVertex) * stride + attribute->offset + select * 4;
            if (at + 4 > size) return false;
            out[i][c] = gx2::bitsf(ld32(buffer[0] + (uint32_t)at));
        }
    }
    return true;
}

static uint32_t units_reading(const uint32_t* regs, const Shader* sh, bool vertex, uint32_t addr) {
    const uint32_t texBase = vertex ? REGADDR::SQ_TEX_RESOURCE_WORD0_N_VS : REGADDR::SQ_TEX_RESOURCE_WORD0_N_PS;
    auto& rm = sh->dec->resourceMapping;
    uint32_t n = 0;
    for (sint32 i = 0; i < rm.getTextureCount(); i++) {
        const sint32 unit = rm.getRelativeTextureUnitFromRelativeBindingPoint(i);
        n += unit >= 0 && ((regs[texBase + unit * 7 + 2] ^ (addr >> 8)) & ~7u) == 0;
    }
    return n;
}

static uint32_t replaced_targets(const uint32_t* regs, uint32_t coverKind, Shader* vs, const Shader* ps, const LatteFetchShader* fs, uint32_t indexType,
                                 uint32_t indexAddr, uint32_t baseVertex, Surface* const* colors, uint32_t targetMask, uint32_t w,
                                 uint32_t h, float k, float ky, bool traced = true) {
    const uint32_t colorControl = regs[REGADDR::CB_COLOR_CONTROL];
    if (ps->discards || !R.features.independentBlend || (colorControl & 0x70) || ((colorControl >> 16) & 0xFF) != 0xCC ||
        (regs[REGADDR::PA_CL_VTE_CNTL] & 0x3F) != 0x3F)
        return 0;
    uint32_t replaced = 0;
    for (uint32_t i = 0; i < 8; i++) {
        if (!colors[i]) continue;
        if (((targetMask >> (4 * i)) & 0xF) == 0xF && !(colorControl & (0x100u << i))) replaced |= 1u << i;
    }
    for (uint32_t i = 0; i < 8; i++) {
        if (!((replaced >> i) & 1)) continue;
        const uint32_t readers = units_reading(regs, vs, true, colors[i]->addr) + units_reading(regs, ps, false, colors[i]->addr);
        if (readers > 1) replaced &= ~(1u << i);
        if (!readers) replaced |= 0x100u << i;
    }
    if (!replaced) return 0;
    const VkViewport vp = guest_viewport(regs, k, ky);
    const float top = std::min(vp.y, vp.y + vp.height), bottom = std::max(vp.y, vp.y + vp.height);
    if (!(vp.x <= 0 && vp.x + vp.width >= (float)w && top <= 0 && bottom >= (float)h)) return 0;
    if (!traced) return replaced;
    float corners[4][4];
    if (!quad_corners(regs, vs, fs, indexType, indexAddr, baseVertex, coverKind == 1 ? 3 : 4, corners)) return 0;
    const bool covers = coverKind == 1 ? rect_covers_clip_space(corners)
                      : coverKind == 2 ? strip_covers_clip_space(corners)
                                       : quad_covers_clip_space(corners);
    return covers ? replaced : 0;
}

static void note_title_text(const uint32_t* regs, const Shader* ps, const StageTextures& textures) {
    const int which = std::exchange(title_texts::g_which, -1);
    const bool read = std::exchange(title_texts::g_alpha_read, false);
    if (which < 0) return;
    title_texts::Drawn& d = title_texts::g_drawn[which];
    d.draws++;
    if (read) d.alpha.add(title_texts::g_alpha);
    const int unit = textures.count ? ps->dec->resourceMapping.getRelativeTextureUnitFromRelativeBindingPoint(0) : -1;
    if (unit < 0) return;
    const uint32_t* words = &regs[REGADDR::SQ_TEX_RESOURCE_WORD0_N_PS + unit * 7];
    Latte::LATTE_SQ_TEX_RESOURCE_WORD0_N w0;
    Latte::LATTE_SQ_TEX_RESOURCE_WORD1_N w1;
    memcpy(&w0, &words[0], 4);
    memcpy(&w1, &words[1], 4);
    const Surface* s = textures.surf[0];
    d.address = words[2] << 8;
    d.wantedWidth = w0.get_WIDTH() + 1;
    d.wantedHeight = w1.get_HEIGHT() + 1;
    d.width = s ? s->width : 0;
    d.height = s ? s->height : 0;
    d.format = s ? s->format : 0;
    d.gpu = s && s->gpuWritten;
}

namespace moving {
namespace {
constexpr uint32_t kMost = 250;
constexpr float kFar = 4;
constexpr uint32_t kCamera = kCameraBlock, kCameraSize = 112;

struct Maker {
    std::atomic<int> state{CS_PENDING};
    const Shader* vs = nullptr;
    std::string ids, picture;
    PipelineDesc desc;
    VkDescriptorSetLayout set = VK_NULL_HANDLE;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    VkPipeline idPipe = VK_NULL_HANDLE, picturePipe = VK_NULL_HANDLE;
    bool cast = false, solid = false;
    bool wanted = false;
};

struct Measured {
    Box box{{-12, -12, -12}, {12, 12, 12}};
    bool sure = false;
    uint64_t gen = 0;
};

struct Thing {
    struct Vertices { uint32_t slot, addr, size, stride; };
    const LatteFetchShader* fs = nullptr;
    Maker* maker = nullptr;
    Measured* shape = nullptr;
    uint64_t mesh = 0;
    uint32_t prim = 0, count = 0, indexType = 0, indexAddr = 0, baseVertex = 0, instances = 0, depth = 0;
    uint32_t vars = 0, varsSize = 0, blocks = 0, vertexBuffers = 0;
    VkViewport view{};
    float away = 0, place[3] = {}, goes[2][3] = {};
    Box body{{1e9f, 1e9f, 1e9f}, {-1e9f, -1e9f, -1e9f}};
    std::vector<Box> parts;
    bool known[2] = {false, false};
    bool slow = false, solid = false, figure = false, bones = false;
    Block block[LATTE_NUM_MAX_UNIFORM_BUFFERS];
    uint8_t slot[LATTE_NUM_MAX_UNIFORM_BUFFERS]{};
    Vertices vertices[8];
    VkDescriptorSet sets[2]{};
};

Passes g_passes;
FlatTable<Maker*> g_makers;
std::chrono::steady_clock::time_point g_begun;
uint64_t g_late = 0;
struct Drawn {
    uint64_t mesh;
    Measured* shape;
    Maker* maker;
    const Module* mod;
    const LatteFetchShader* fs;
    uint32_t how;
};
struct Order {
    std::vector<Drawn> now, before;
    size_t at = 0;
    void begin() {
        now.swap(before);
        now.clear();
        at = 0;
    }
    const Drawn* find(uint64_t mesh) {
        for (size_t n = at; n < std::min(at + 8, before.size()); n++)
            if (before[n].mesh == mesh) return at = n + 1, &before[n];
        return nullptr;
    }
} g_order[3];
Held g_now, g_before;
std::vector<Thing> g_things, g_casters[2];
std::vector<Thing*> g_found, g_cast[2];
struct Sun {
    game_effects::ShadowMaps maps;
    Surface* map[2] = {};
    uint32_t camera[2] = {};
    float way[3] = {}, dark[3] = {}, reach[2] = {};
    uint64_t frame = ~0ull;
} g_sun;
struct Contact {
    uint32_t addr = 0, at = 0;
};
std::vector<Contact> g_contacts;
Surface* g_lit[3] = {};
constexpr uint64_t kContact = 0x636F6E74616374ull;
constexpr uint32_t kContactBlock = 9, kContactSize = 256, kSunBlockSize = 560;
FlatTable<uint32_t> g_kept;
size_t g_done = 0;
uint32_t g_done_depth = 0;
bool g_uncleared = false;

std::string source_again(const uint32_t* regs, const Shader* vs, LatteFetchShader* fs) {
    LatteShader_UpdatePSInputs((uint32*)regs);
    LatteDecompilerOutput_t out{};
    LatteDecompilerOptions opt = translate_options();
    LatteDecompiler_DecompileVertexShader(vs->key, (uint32*)regs, mem::ptr(regs[mmSQ_PGM_START_VS] << 8), regs[mmSQ_PGM_START_VS + 1] << 3, fs, opt, &out);
    if (!out.shader || out.shader->hasError || !out.shader->strBuf_shaderSource) return {};
    LatteDecompilerShader* dec = FinishDecompiledShader(out);
    if (vs->spareBones) spare_bones(dec->strBuf_shaderSource, fs);
    std::string src = dec->strBuf_shaderSource->c_str();
    delete dec->strBuf_shaderSource;
    delete dec;
    return split_attributes(vs, src) ? src : std::string();
}

VkShaderModule compiled(const std::string& src, bool vertex) {
    const uint64_t hash = hash_bytes(src.data(), src.size(), vertex ? 0x4D56ull : 0x4D50ull) ^ src.size();
    if (compile_journal::left_out(compile_journal::kModule, hash)) return VK_NULL_HANDLE;
    std::vector<uint32_t> spirv;
    if (!spirv_cache_read(hash, spirv)) {
        std::string log;
        spirv.clear();
        if (!compile_glsl(src.c_str(), vertex, spirv, log)) {
            report_compile_error(src, hash, log);
            return VK_NULL_HANDLE;
        }
        spirv_cache_store(hash, vertex, spirv);
    }
    VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    ci.codeSize = spirv.size() * 4;
    ci.pCode = spirv.data();
    VkShaderModule m = VK_NULL_HANDLE;
    compile_journal::Scope journal(compile_journal::kModule, hash);
    return vkCreateShaderModule(R.device, &ci, nullptr, &m) == VK_SUCCESS ? m : VK_NULL_HANDLE;
}

VkPipeline make(Maker& k, const std::string& vertex, const char* fragment, VkRenderPass pass, bool ordered, bool layered) {
    VkShaderModule mods[2] = {compiled(vertex, true), k.solid ? VK_NULL_HANDLE : compiled(fragment, false)};
    VkPipeline pipe = VK_NULL_HANDLE;
    if (mods[0] && (mods[1] || k.solid)) {
        PipelineDesc& d = k.desc;
        for (int i = 0; i < 2; i++) d.stages[i] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, i ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_VERTEX_BIT, mods[i], "main", nullptr};
        describe_vertex_input(d);
        d.vp.viewportCount = d.vp.scissorCount = 1;
        d.rs.polygonMode = VK_POLYGON_MODE_FILL;
        d.rs.lineWidth = 1;
        d.ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        d.ds.depthTestEnable = d.ds.depthWriteEnable = ordered;
        d.ds.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
        d.blend[0] = {layered, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_OP_ADD, VK_BLEND_FACTOR_ONE, VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA, VK_BLEND_OP_ADD, 15};
        d.cb.attachmentCount = k.cast ? 0 : 1;
        d.cb.pAttachments = d.blend;
        d.dyn[0] = VK_DYNAMIC_STATE_VIEWPORT;
        d.dyn[1] = VK_DYNAMIC_STATE_SCISSOR;
        d.dy.dynamicStateCount = 2;
        d.dy.pDynamicStates = d.dyn;
        d.pi.stageCount = k.solid ? 1 : 2;
        d.pi.pStages = d.stages;
        d.pi.pVertexInputState = &d.vi;
        d.pi.pInputAssemblyState = &d.ia;
        d.pi.pViewportState = &d.vp;
        d.pi.pRasterizationState = &d.rs;
        d.pi.pMultisampleState = &d.ms;
        d.pi.pDepthStencilState = &d.ds;
        d.pi.pColorBlendState = &d.cb;
        d.pi.pDynamicState = &d.dy;
        d.pi.layout = k.layout;
        d.pi.renderPass = pass;
        const uint64_t ids[2] = {hash_bytes(vertex.data(), vertex.size()), (uint64_t)ordered + 2 * (ordered != layered) + 4 * k.solid};
        const uint64_t journalId = compile_journal::pipeline_id(ids, 2);
        if (!compile_journal::left_out(compile_journal::kPipeline, journalId)) {
            compile_journal::Scope journal(compile_journal::kPipeline, journalId);
            if (create_graphics_pipeline(&d.pi, &pipe) != VK_SUCCESS) pipe = VK_NULL_HANDLE;
        }
    }
    for (VkShaderModule m : mods)
        if (m) vkDestroyShaderModule(R.device, m, nullptr);
    return pipe;
}

float from_half(uint16_t h) {
    const float v = (h & 0x7C00) ? std::ldexp((float)((h & 0x3FF) | 0x400), (h >> 10 & 31) - 25) : std::ldexp((float)(h & 0x3FF), -24);
    return h & 0x8000 ? -v : v;
}

FlatTable<Measured*> g_measured;
std::deque<Measured> g_measures;

Measured& measured(const Thing& t, bool anew) {
    bool fresh;
    Measured*& known = g_measured.put(t.mesh, fresh);
    if (fresh) known = &g_measures.emplace_back();
    Measured& m = *known;
    if ((!fresh && !anew) || !t.vertexBuffers) return m;
    m.sure = false;
    m.gen = memw::now();
    const auto& v = t.vertices[0];
    const LatteParsedFetchShaderAttribute* place = nullptr;
    for (auto& g : t.fs->bufferGroups)
        for (int j = 0; j < g.attribCount && (uint32_t)g.attributeBufferIndex == v.slot; j++)
            if (g.attrib[j].offset == 0) place = &g.attrib[j];
    if (!place) return m;
    const bool whole = place->format == Latte::E_HWFMT::HWFMT_32_32_32_FLOAT && place->endianSwap == LatteConst::VertexFetchEndianMode::SWAP_U32;
    const bool half = place->format == Latte::E_HWFMT::HWFMT_16_16_16_16_FLOAT && place->endianSwap == LatteConst::VertexFetchEndianMode::SWAP_U16;
    if ((!whole && !half) || v.stride < 8) return m;
    Box b{{1e9f, 1e9f, 1e9f}, {-1e9f, -1e9f, -1e9f}};
    const uint32_t count = v.size / v.stride;
    for (uint32_t n = 0; n < count; n++)
        for (int c = 0; c < 3; c++) {
            const uint32_t from = v.addr + n * v.stride;
            const float at = whole ? gx2::bitsf(ld32(from + 4 * c)) : from_half(ld16(from + 2 * c));
            if (!std::isfinite(at) || std::abs(at) > 1e4f) return m;
            b.low[c] = std::min(b.low[c], at);
            b.high[c] = std::max(b.high[c], at);
        }
    if (count) m.box = b, m.sure = true;
    return m;
}

const Box& box_of(const Thing& t) { return t.shape->box; }

bool box_holds(const Thing& t) {
    const Measured& m = *t.shape;
    if (!m.sure || !g_track_writes || memw::unchanged_since(t.vertices[0].addr, t.vertices[0].size, m.gen)) return m.sure;
    return measured(t, true).sure;
}

bool may_make(bool first, bool cast) {
    static const bool few = std::thread::hardware_concurrency() <= 4;
    static uint64_t last[2] = {~0ull, ~0ull};
    if (last[cast] == R.frame || (cast && last[0] + 1 == R.frame)) return false;
    if (few && (g_compiles_in_flight > 0 || g_game_waiting > 0 || (cast && !rp::affordable()) || (!first && R.frame - g_late < 8))) return false;
    last[cast] = R.frame;
    return true;
}

Maker* maker_for(const uint32_t* regs, const Prepared& P, uint32_t prim, VkPrimitiveTopology topology, bool figure, bool cast, bool solid, const Drawn* before, Drawn& drawn) {
    const uint32_t sides = figure ? 0 : regs[REGADDR::PA_SU_SC_MODE_CNTL] & 7;
    const uint32_t how = topology * 32 + sides + 8 * cast + 16 * solid;
    drawn.mod = P.vs->mod, drawn.fs = P.fs, drawn.how = how;
    drawn.maker = before && before->mod == drawn.mod && before->fs == drawn.fs && before->how == how ? before->maker : nullptr;
    if (!drawn.maker) {
        const uint64_t key = ((hash_bytes(&P.vs->mod, sizeof P.vs->mod) ^ (uint64_t)(uintptr_t)P.fs) * 31 + topology) * 32 + sides + 8 * cast + 16 * solid;
        Maker*& known = g_makers[key];
        if (!known) {
            known = new Maker();
            known->state = CS_DEFERRED;
        }
        drawn.maker = known;
    }
    Maker* k = drawn.maker;
    if (k->state.load(std::memory_order_acquire) != CS_DEFERRED || !may_make(figure || k->wanted, cast)) return k;
    k->state = CS_PENDING;
    const auto& rm = P.vs->dec->resourceMapping;
    const std::string src = prim == 0x11 ? std::string() : source_again(regs, P.vs, P.fs);
    const int bones = rm.uniformBuffersBindingPoint[kBones], shape = rm.uniformBuffersBindingPoint[kShape];
    if (src.empty() || !two_places(src, bones, shape, rm.uniformVarsBufferBindingPoint, false, cast, k->ids) ||
        !two_places(src, bones, shape, rm.uniformVarsBufferBindingPoint, true, cast, k->picture)) {
        k->state = CS_FAILED;
        return k;
    }
    k->vs = P.vs;
    k->cast = cast;
    k->solid = solid;
    std::vector<VkDescriptorSetLayoutBinding> b;
    auto add = [&](int at, bool twice) {
        if (at < 0) return;
        b.push_back({(uint32_t)at, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr});
        if (twice) b.push_back({(uint32_t)at + kOther, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr});
    };
    add(rm.uniformVarsBufferBindingPoint, true);
    for (uint32_t i = 0; i < LATTE_NUM_MAX_UNIFORM_BUFFERS; i++) add(rm.uniformBuffersBindingPoint[i], i == kBones || i == kShape);
    VkDescriptorSetLayoutCreateInfo dci{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    dci.bindingCount = (uint32_t)b.size();
    dci.pBindings = b.data();
    VK_CHECK(vkCreateDescriptorSetLayout(R.device, &dci, nullptr, &k->set));
    const VkDescriptorSetLayout sets[2] = {k->set, g_passes.inputs};
    const VkPushConstantRange push{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Push)};
    VkPipelineLayoutCreateInfo lci{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    lci.setLayoutCount = 2;
    lci.pSetLayouts = sets;
    lci.pushConstantRangeCount = 1;
    lci.pPushConstantRanges = &push;
    VK_CHECK(vkCreatePipelineLayout(R.device, &lci, nullptr, &k->layout));
    add_vertex_input(k->desc, regs, P.vs, P.fs);
    k->desc.ia.topology = topology;
    k->desc.rs.cullMode = sides & 3;
    k->desc.rs.frontFace = sides & 4 ? VK_FRONT_FACE_CLOCKWISE : VK_FRONT_FACE_COUNTER_CLOCKWISE;
    g_compiles_in_flight++;
    push_job([k, passes = g_passes] {
        k->idPipe = make(*k, k->ids, k->cast ? passes.castShader : passes.idShader, k->cast ? passes.cast : passes.ids, k->cast, false);
        k->picturePipe = make(*k, k->picture, k->cast ? passes.castAgainShader : passes.pictureShader, k->cast ? passes.cast : passes.picture, true, !k->cast);
        k->ids = k->picture = std::string();
        k->state.store(k->idPipe && k->picturePipe ? CS_READY : CS_FAILED, std::memory_order_release);
        g_compiles_in_flight--;
        compile_done();
    }, k, false, false);
    return k;
}

uint32_t keep_bones(const Block& b) {
    static Block last;
    static uint64_t frame = ~0ull;
    if (frame != R.frame || last.addr != b.addr || last.size != b.size || std::memcmp(g_now.bytes.data() + last.at, mem::ptr(b.addr), b.size)) last = {b.addr, b.size, g_now.keep(mem::ptr(b.addr), b.size)};
    frame = R.frame;
    return last.at;
}

uint32_t keep_shared(uint32_t addr, uint32_t size) {
    const uint64_t key = (uint64_t)addr << 32 | size;
    const uint8_t* from = shadow_blocks::read(addr, size);
    bool fresh;
    uint32_t& at = g_kept.put(key, fresh);
    if (fresh || std::memcmp(g_now.bytes.data() + at, from, size)) at = g_now.keep(from, size);
    return at;
}

const float* floats_at(uint32_t addr, uint32_t size) { return addr && addr + (uint64_t)size <= 0x100000000ull ? (const float*)mem::ptr(addr) : nullptr; }

void note_sun(const uint32_t* regs, const Prepared& P) {
    using Maps = game_effects::ShadowMaps;
    g_lit[0] = P.colors[0], g_lit[1] = P.colors[2], g_lit[2] = P.colors[3];
    if (g_sun.frame == R.frame) return;
    uint32_t units = 0;
    for (uint8_t i = 0; i < P.ps->dec->textureUnitListCount; i++) units |= 1u << P.ps->dec->textureUnitList[i];
    if (!(units >> Maps::kNearUnit & 1) || !(units >> Maps::kFarUnit & 1)) return;
    const uint32_t* textures = &regs[REGADDR::SQ_TEX_RESOURCE_WORD0_N_PS];
    g_sun.maps.learn(&textures[Maps::kNearUnit * 7], &textures[Maps::kFarUnit * 7]);
    const float* sun = floats_at(regs[mmSQ_PS_UNIFORM_BLOCK_START + Maps::kSunBlock * 7], kSunBlockSize);
    if (!sun) return;
    std::copy_n(sun, 3, g_sun.way);
    std::copy_n(sun + 12, 3, g_sun.dark);
    g_sun.reach[0] = sun[135], g_sun.reach[1] = sun[136];
    g_sun.frame = R.frame;
}

void note_contact(const uint32_t* regs) {
    const uint32_t addr = regs[mmSQ_PS_UNIFORM_BLOCK_START + kContactBlock * 7];
    if (!floats_at(addr, kContactSize) || g_contacts.size() >= 64) return;
    bool fresh;
    Kept& kept = g_now.put(kContact, addr, fresh);
    if (!fresh) return;
    kept.at = g_now.keep(mem::ptr(addr), kContactSize), kept.size = kContactSize;
    g_contacts.push_back({addr, kept.at});
}

bool fill(Thing& t, int map, const uint32_t* regs, const Prepared& P, uint32_t prim, uint32_t count, uint32_t indexType, uint32_t indexAddr, uint32_t baseVertex,
          uint32_t instances, VkPrimitiveTopology topology, const VkViewport& view, const std::vector<uint8_t>& vars) {
    Shader* vs = P.vs;
    const auto& rm = vs->dec->resourceMapping;
    t.varsSize = rm.uniformVarsBufferBindingPoint >= 0 ? vs->varsRange : 0;
    if (vars.size() < t.varsSize) return false;
    bool own = false, whole = true;
    auto take = [&](uint32_t i) {
        for (uint32_t k = 0; k < t.blocks; k++)
            if (t.slot[k] == i) return;
        const uint32_t addr = regs[mmSQ_VTX_UNIFORM_BLOCK_START + i * 7], game = regs[mmSQ_VTX_UNIFORM_BLOCK_START + i * 7 + 1] + 1;
        const bool moving = i == kBones || i == kShape;
        uint32_t size = vs->blockRange[i];
        if (rm.uniformBuffersBindingPoint[i] < 0 || moving) size = game;
        else if (game > 16 && game < size) size = std::min(size, std::bit_ceil(std::max(game, 256u)));
        if (!addr || size < (moving ? kMatrix : 1) || size > 0x10000 || addr + (uint64_t)size > 0x100000000ull) {
            whole = false;
            return;
        }
        t.slot[t.blocks] = (uint8_t)i;
        t.block[t.blocks++] = {addr, size, 0};
        own |= moving;
    };
    for (uint32_t i = 0; i < LATTE_NUM_MAX_UNIFORM_BUFFERS; i++)
        if (rm.uniformBuffersBindingPoint[i] >= 0) take(i);
    for (auto& g : vs->dec->list_remappedUniformEntries_bufferGroups)
        if (uint32_t i = g.kcacheBankIdOffset / 28; i == kBones || i == kShape) take(i);
    if (!own || !whole) return false;
    t.fs = P.fs;
    t.mesh = ((uint64_t)indexAddr << 32 | count) * 0x9E3779B97F4A7C15ull;
    for (auto& g : P.fs->bufferGroups) {
        const uint32_t slot = (uint32_t)g.attributeBufferIndex, addr = regs[mmSQ_VTX_ATTRIBUTE_BLOCK_START + slot * 7], size = regs[mmSQ_VTX_ATTRIBUTE_BLOCK_START + slot * 7 + 1] + 1;
        if (!addr || addr + (uint64_t)size > 0x100000000ull || t.vertexBuffers == std::size(t.vertices)) return false;
        if (!t.vertexBuffers) t.mesh = (t.mesh ^ addr) * 0x9E3779B97F4A7C15ull;
        t.vertices[t.vertexBuffers++] = {slot, addr, size, (regs[mmSQ_VTX_ATTRIBUTE_BLOCK_START + slot * 7 + 2] >> 11) & 0xFFFF};
    }
    Order& order = g_order[map + 1];
    const Drawn* before = order.find(t.mesh);
    Drawn drawn{t.mesh, before ? before->shape : &measured(t, false)};
    t.shape = drawn.shape;
    const Box& box = box_of(t);
    t.solid = map >= 0 && !P.ps->dec->textureUnitListCount;
    t.figure = std::count(t.slot, t.slot + t.blocks, kBones) && box.high[2] - box.low[2] < 1e-3f;
    t.maker = maker_for(regs, P, prim, topology, t.figure, map >= 0, t.solid, before, drawn);
    order.now.push_back(drawn);
    if (t.maker->state.load(std::memory_order_acquire) == CS_FAILED) return false;
    for (uint32_t k = 0; k < t.blocks; k++) {
        Block& b = t.block[k];
        if (t.slot[k] != kBones && t.slot[k] != kShape) continue;
        bool fresh;
        Kept& kept = g_now.put(t.mesh + t.slot[k], b.addr, fresh);
        if (fresh) kept.at = t.slot[k] == kBones ? keep_bones(b) : g_now.keep(mem::ptr(b.addr), b.size), kept.size = b.size;
        if (kept.size != b.size) return false;
        b.at = kept.at;
    }
    for (uint32_t k = 0; k < t.blocks; k++)
        if (t.slot[k] != kBones && t.slot[k] != kShape) t.block[k].at = keep_shared(t.block[k].addr, t.block[k].size);
    if (t.varsSize) t.vars = g_now.keep(vars.data(), t.varsSize);
    t.prim = prim, t.count = count, t.indexType = indexType, t.indexAddr = indexAddr, t.baseVertex = baseVertex, t.instances = instances;
    t.depth = P.depth->addr;
    t.view = view;
    if (map >= 0) {
        g_sun.map[map] = P.colors[0];
        const uint32_t camera = regs[mmSQ_VTX_UNIFORM_BLOCK_START + kCamera * 7];
        g_sun.camera[map] = floats_at(camera, kCameraSize) ? keep_shared(camera, kCameraSize) + 1 : 0;
    }
    return true;
}

void note(const uint32_t* regs, const Prepared& P, uint32_t prim, uint32_t count, uint32_t indexType, uint32_t indexAddr, uint32_t baseVertex,
          uint32_t instances, VkPrimitiveTopology topology, const VkViewport& view, const std::vector<uint8_t>& vars) {
    if (!g_passes.ids || !P.depth || !P.colors[0]) return;
    const bool contact = P.ps->effect == game_effects::CONTACT_SHADOW, scene = P.depth->addr == R.mainDepthAddr && P.w == P.depth->img.width && P.h == P.depth->img.height;
    const int map = P.colors[0]->addr == g_sun.maps.nearMap ? 0 : P.colors[0]->addr == g_sun.maps.farMap ? 1 : -1;
    std::vector<Thing>& things = map < 0 ? g_things : g_casters[map];
    if ((!scene && map < 0) || (!contact && (P.depthControl & 6) != 6) || things.size() >= 4096) return;
    if ((map >= 0 || contact) && !rp::affordable()) return;
    if (g_now.frame != R.frame) {
        const auto now = std::chrono::steady_clock::now();
        if (now - std::exchange(g_begun, now) > std::chrono::duration<double>(1.2 / real60::pictures(30))) g_late = R.frame;
        std::swap(g_now, g_before);
        g_now.begin(R.frame);
        g_kept.clear();
        for (Order& order : g_order) order.begin();
        if (g_measures.size() > 4096) {
            g_measured.clear(), g_measures.clear();
            for (Order& order : g_order) order.before.clear();
        }
        for (auto* list : {&g_things, &g_casters[0], &g_casters[1]}) list->clear();
        g_contacts.clear();
        std::fill_n(g_lit, 3, nullptr);
        g_done = 0;
    }
    if (g_done) return;
    if (contact) return note_contact(regs);
    if (map < 0 && P.colors[2] && P.colors[3]) note_sun(regs, P);
    if (!fill(things.emplace_back(), map, regs, P, prim, count, indexType, indexAddr, baseVertex, instances, topology, view, vars)) things.pop_back();
}

void write(VkWriteDescriptorSet* w, VkDescriptorBufferInfo* infos, uint32_t& n, VkDescriptorSet set, uint32_t at, const Upload& u, uint32_t size) {
    infos[n] = {u.buf, u.offset, size};
    w[n] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, set, at, 0, 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, nullptr, &infos[n], nullptr};
    n++;
}
}

void use(const Passes& p) { g_passes = p; }

void scene_done(uint32_t depth, bool uncleared) {
    if (g_now.frame != R.frame) return;
    g_uncleared = uncleared;
    g_done = g_things.size();
    g_done_depth = depth;
}

using Uploads = std::unordered_map<uint32_t, Upload>;

static uint32_t bones_of(const Thing& t) {
    uint32_t bones = 1;
    const uint8_t *end = t.slot + t.blocks, *at = std::find(t.slot, end, kShape);
    if (at != end && t.block[at - t.slot].size >= kMatrix + sizeof bones) std::memcpy(&bones, g_now.bytes.data() + t.block[at - t.slot].at + kMatrix, sizeof bones);
    return bones;
}

static bool boneless(const Thing& t) { return !bones_of(t); }

static void bind_poses(Thing& t, int ways, const bool moves[2], std::vector<uint8_t> (&other)[2][2], Uploads& uploads) {
    const VkDeviceSize align = std::max<VkDeviceSize>(R.props.limits.minUniformBufferOffsetAlignment, 16);
    const auto& rm = t.maker->vs->dec->resourceMapping;
    auto kept = [&](uint32_t at, uint32_t size) {
        auto [it, fresh] = uploads.emplace(at, Upload{});
        if (fresh) it->second = upload(g_now.bytes.data() + at, size, align);
        return it->second;
    };
    std::vector<uint8_t> vars;
    for (int way = 0; way < ways; way++) {
        VkWriteDescriptorSet w[2 * LATTE_NUM_MAX_UNIFORM_BUFFERS + 2];
        VkDescriptorBufferInfo infos[2 * LATTE_NUM_MAX_UNIFORM_BUFFERS + 2];
        uint32_t count = 0;
        VkDescriptorSet set = t.sets[way] = alloc_descriptor_set(t.maker->set);
        for (uint32_t k = 0; k < t.blocks; k++) {
            const int at = rm.uniformBuffersBindingPoint[t.slot[k]];
            if (at < 0) continue;
            const Upload now = kept(t.block[k].at, t.block[k].size);
            write(w, infos, count, set, (uint32_t)at, now, t.block[k].size);
            for (int which = 0; which < 2; which++)
                if (t.slot[k] == (which ? kShape : kBones))
                    write(w, infos, count, set, (uint32_t)at + kOther, moves[way] ? upload(other[way][which].data(), t.block[k].size, align) : now, t.block[k].size);
        }
        if (t.varsSize) {
            const Upload now = kept(t.vars, t.varsSize);
            write(w, infos, count, set, (uint32_t)rm.uniformVarsBufferBindingPoint, now, t.varsSize);
            const auto* dec = t.maker->vs->dec;
            Upload to = now;
            if (dec->uniform.loc_remapped >= 0) {
                vars.assign(g_now.bytes.data() + t.vars + dec->uniform.loc_remapped, g_now.bytes.data() + t.vars + t.varsSize);
                for (auto& g : dec->list_remappedUniformEntries_bufferGroups) {
                    const uint32_t i = g.kcacheBankIdOffset / 28;
                    const int which = i == kBones ? 0 : i == kShape ? 1 : -1;
                    if (which < 0 || !moves[way]) continue;
                    for (auto& e : g.entries)
                        if (e.indexOffset + 16u <= other[way][which].size() && e.mappedIndexOffset + 16u <= vars.size())
                            std::memcpy(vars.data() + e.mappedIndexOffset, other[way][which].data() + e.indexOffset, 16);
                }
                to = upload(vars.data(), vars.size(), align);
            }
            write(w, infos, count, set, (uint32_t)rm.uniformVarsBufferBindingPoint + kOther, to, dec->uniform.loc_remapped >= 0 ? (uint32_t)vars.size() : t.varsSize);
        }
        vkUpdateDescriptorSets(R.device, count, w, 0, nullptr);
    }
}

static void grow(Box& body, const uint8_t* bytes, uint32_t matrices, const Box& box) {
    float middles[3], halves[3];
    for (int c = 0; c < 3; c++) middles[c] = 0.5f * (box.low[c] + box.high[c]), halves[c] = 0.5f * (box.high[c] - box.low[c]);
    for (uint32_t n = 0; n < matrices; n++) {
        Matrix a;
        std::memcpy(&a, bytes + n * kMatrix, kMatrix);
        if (std::sqrt(std::max({a.dot(a, 0), a.dot(a, 1), a.dot(a, 2)})) < 1e-4f) continue;
        for (int r = 0; r < 3; r++) {
            float middle = a.m[4 * r + 3], half = 0;
            for (int c = 0; c < 3; c++) {
                middle += a.m[4 * r + c] * middles[c];
                half += std::abs(a.m[4 * r + c]) * halves[c];
            }
            body.low[r] = std::min(body.low[r], middle - half), body.high[r] = std::max(body.high[r], middle + half);
        }
    }
}

struct Grip {
    uint16_t bone;
    Box box;
};
using Part = std::vector<Grip>;
constexpr float kWhole = 12;

static bool split_mesh(const Thing& t, uint32_t bones, uint32_t matrices, std::vector<Part>& out) {
    using Latte::E_HWFMT;
    if (t.prim != 4 || t.instances != 1 || t.vertexBuffers != 1 || !bones || bones > 8) return false;
    const auto& v = t.vertices[0];
    const LatteParsedFetchShaderAttribute *place = nullptr, *grips[2] = {}, *weights[2] = {};
    for (auto& g : t.fs->bufferGroups)
        for (int j = 0; j < g.attribCount; j++) {
            const auto& a = g.attrib[j];
            if (a.semanticId == 0) place = &a;
            const bool four = a.format == E_HWFMT::HWFMT_8_8_8_8 && a.endianSwap == LatteConst::VertexFetchEndianMode::SWAP_NONE && !a.isSigned && a.ds[0] == 0 && a.ds[1] == 1 && a.ds[2] == 2 && a.ds[3] == 3 && a.offset + 4 <= v.stride;
            if (four && a.nfa == 1 && (a.semanticId == 3 || a.semanticId == 4)) grips[a.semanticId - 3] = &a;
            if (four && a.nfa == 0 && (a.semanticId == 5 || a.semanticId == 6)) weights[a.semanticId - 5] = &a;
        }
    if (!place || place->offset || v.stride < 12 || place->format != E_HWFMT::HWFMT_32_32_32_FLOAT || place->endianSwap != LatteConst::VertexFetchEndianMode::SWAP_U32) return false;
    for (uint32_t k = 0; k * 4 < bones; k++)
        if (!grips[k] || (bones > 1 && !weights[k])) return false;
    std::vector<uint32_t> index;
    VkPrimitiveTopology type;
    if (!build_indices(t.prim, t.count, t.indexType, t.indexAddr, index, type) || type != VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST) return false;
    std::vector<std::vector<int>> at(matrices);
    std::vector<int> part(matrices, -1);
    for (size_t n = 0; n + 3 <= index.size(); n += 3) {
        int to = -1;
        for (int corner = 0; corner < 3; corner++) {
            const uint32_t vertex = index[n + corner] + t.baseVertex;
            if ((uint64_t)(vertex + 1ull) * v.stride > v.size) return false;
            const uint32_t from = v.addr + vertex * v.stride;
            float p[3];
            for (int c = 0; c < 3; c++) {
                p[c] = gx2::bitsf(ld32(from + 4 * c));
                if (!std::isfinite(p[c]) || std::abs(p[c]) > 1e4f) return false;
            }
            for (uint32_t k = 0; k < bones; k++) {
                if (bones > 1 && !*mem::ptr(from + weights[k / 4]->offset + k % 4)) continue;
                const uint32_t bone = *mem::ptr(from + grips[k / 4]->offset + k % 4);
                if (bone >= matrices) return false;
                if (to < 0) {
                    if (part[bone] < 0) part[bone] = (int)out.size(), out.emplace_back();
                    to = part[bone];
                }
                Part& own = out[to];
                auto g = std::find_if(own.begin(), own.end(), [&](const Grip& g) { return g.bone == bone; });
                if (g == own.end()) g = own.insert(own.end(), Grip{(uint16_t)bone, {{p[0], p[1], p[2]}, {p[0], p[1], p[2]}}});
                for (int c = 0; c < 3; c++) g->box.low[c] = std::min(g->box.low[c], p[c]), g->box.high[c] = std::max(g->box.high[c], p[c]);
            }
        }
    }
    return !out.empty();
}

static const std::vector<Part>& parts_of(const Thing& t, uint32_t matrices) {
    struct Split {
        std::vector<Part> parts;
        uint64_t gen = 0;
    };
    static std::unordered_map<uint64_t, Split> known;
    if (known.size() > 1024) known.clear();
    const uint32_t bones = bones_of(t);
    const auto [it, fresh] = known.emplace(t.mesh * 31 + bones * 1024 + matrices, Split{});
    Split& s = it->second;
    if (!fresh && (!g_track_writes || !t.vertexBuffers || memw::unchanged_since(t.vertices[0].addr, t.vertices[0].size, s.gen))) return s.parts;
    s.parts.clear();
    s.gen = memw::now();
    if (!split_mesh(t, bones, matrices, s.parts)) s.parts.clear();
    return s.parts;
}

static bool large(const Box& b) { return std::max({b.high[0] - b.low[0], b.high[1] - b.low[1], b.high[2] - b.low[2]}) > kWhole; }

static Box part_at(const Part& part, std::initializer_list<const uint8_t*> poses) {
    Box b{{1e9f, 1e9f, 1e9f}, {-1e9f, -1e9f, -1e9f}};
    for (const uint8_t* pose : poses)
        for (const Grip& g : part)
            if (pose) grow(b, pose + g.bone * kMatrix, 1, g.box);
    return b;
}

static Found collect(std::vector<Thing>& things, size_t many, uint32_t depth, std::vector<Thing*>& found, Uploads& uploads, uint64_t frame, const float eye[3], float pixel, int ways) {
    Found f;
    found.clear();
    if (g_now.frame != frame || g_before.frame + 1 != frame) return f;
    std::vector<uint8_t> other[2][2];
    struct { uint32_t at = ~0u, from = 0, size = 0; bool flat = false; Step step[2]{}; } last;
    for (size_t n = 0; n < many && found.size() < kMost; n++) {
        Thing& t = things[n];
        if (t.depth != depth) continue;
        const int made = t.maker->state.load(std::memory_order_acquire);
        if (made != CS_READY && made != CS_DEFERRED) continue;
        bool moves[2] = {false, false}, known[2] = {true, true};
        float gone[2] = {};
        int block[2] = {-1, -1};
        const bool unboned = g_uncleared && boneless(t);
        const uint8_t *before[2] = {}, *after[2] = {};
        bool same = true, lost = false;
        for (uint32_t k = 0; k < t.blocks && !lost; k++) {
            const int which = t.slot[k] == kBones ? 0 : t.slot[k] == kShape ? 1 : -1;
            if (which < 0 || (!which && unboned)) continue;
            const Block& b = t.block[k];
            const uint32_t addr = twin(g_before, g_now, t.mesh + t.slot[k], b), whole = which ? kMatrix : b.size / kMatrix * kMatrix;
            lost = !addr;
            if (lost) break;
            before[which] = g_before.bytes.data() + g_before.find(t.mesh + t.slot[k], addr)->at, after[which] = mem::ptr(addr);
            same = same && !std::memcmp(before[which], g_now.bytes.data() + b.at, whole) && !std::memcmp(after[which], before[which], whole);
        }
        if (same || lost) continue;
        for (uint32_t k = 0; k < t.blocks; k++) {
            const int which = t.slot[k] == kBones ? 0 : t.slot[k] == kShape ? 1 : -1;
            if (which < 0) continue;
            const Block& b = t.block[k];
            const uint8_t* now = g_now.bytes.data() + b.at;
            const uint32_t matrices = which ? 1 : b.size / kMatrix;
            const uint8_t *was = before[which], *next = after[which];
            const bool again = !which && !unboned && last.at == b.at && last.from == (uint32_t)(was - g_before.bytes.data()) && last.size == b.size && last.flat == t.figure;
            if (!again)
                for (int way = 0; way < ways; way++) other[way][which].assign(now, now + b.size);
            if (!which && !again) last.at = ~0u;
            if (!which && unboned) continue;
            block[which] = (int)k;
            Step step[2];
            if (again) {
                std::copy_n(last.step, 2, step);
            } else {
                if (ways > BACK) std::memcpy(other[BACK][which].data(), was, b.size);
                std::memcpy(other[AHEAD][which].data(), next, b.size);
                const bool stale = !std::memcmp(other[AHEAD][which].data(), was, matrices * kMatrix);
                for (int way = 0; way < ways; way++) step[way] = way == AHEAD && stale ? (std::memcmp(was, now, matrices * kMatrix) ? UNKNOWN : SAME) : step_of(now, other[way][which].data(), way == AHEAD ? was : next, matrices, kFar, t.figure && !which ? eye : nullptr);
                if (!which) {
                    last.at = b.at, last.from = (uint32_t)(was - g_before.bytes.data()), last.size = b.size, last.flat = t.figure;
                    std::copy_n(step, 2, last.step);
                }
            }
            for (int way = 0; way < ways; way++) {
                known[way] = known[way] && step[way] != UNKNOWN;
                moves[way] = moves[way] || step[way] == MOVES;
                if (step[way] == MOVES) gone[way] = std::max(gone[way], reach(now, other[way][which].data(), matrices, box_of(t)));
            }
        }
        for (int way = 0; way < ways; way++) moves[way] = moves[way] && known[way];
        if (!moves[AHEAD] && !moves[BACK]) continue;
        Matrix at;
        std::memcpy(&at, g_now.bytes.data() + t.block[block[0] >= 0 ? block[0] : block[1]].at, kMatrix);
        f.bounded = box_holds(t) && f.bounded;
        const Box& box = box_of(t);
        float way[3];
        for (int r = 0; r < 3; r++) {
            way[r] = at.m[4 * r + 3] - eye[r];
            for (int c = 0; c < 3; c++) way[r] += at.m[4 * r + c] * 0.5f * (box.low[c] + box.high[c]);
        }
        t.away = std::max(std::hypot(way[0], way[1], way[2]), 0.1f);
        if (t.figure && t.away < 3) continue;
        const float most = std::max(moves[AHEAD] ? gone[AHEAD] : 0, moves[BACK] ? gone[BACK] : 0) / (pixel * t.away);
        if (most < 0.75f) continue;
        if (made == CS_DEFERRED) {
            t.maker->wanted = true;
            continue;
        }
        t.slow = most < 4;
        f.ahead |= moves[AHEAD];
        f.back |= moves[BACK];
        const int root = block[0] >= 0 ? 0 : 1;
        t.bones = !root;
        for (int i = 0; i < 3; i++) t.place[i] = at.m[4 * i + 3];
        const Block& own = t.block[block[root]];
        const uint32_t matrices = root ? 1 : own.size / kMatrix;
        grow(t.body, g_now.bytes.data() + own.at, matrices, box);
        for (int way = 0; way < ways; way++)
            if (moves[way]) grow(t.body, other[way][root].data(), matrices, box);
        t.parts.assign(1, t.body);
        if (&things != &g_things && t.bones && matrices > 1 && large(t.body)) {
            std::vector<Box> parts;
            for (const Part& part : parts_of(t, matrices)) {
                const Box b = part_at(part, {g_now.bytes.data() + own.at, moves[AHEAD] ? other[AHEAD][root].data() : nullptr, moves[BACK] ? other[BACK][root].data() : nullptr});
                if (b.low[0] <= b.high[0]) parts.push_back(b);
            }
            if (!parts.empty()) t.parts.swap(parts);
        }
        for (int way = 0; way < 2; way++) {
            t.known[way] = way < ways && known[way];
            Matrix to = at;
            if (t.known[way] && moves[way]) std::memcpy(&to, other[way][root].data(), kMatrix);
            for (int i = 0; i < 3; i++) t.goes[way][i] = to.m[4 * i + 3] - t.place[i];
        }
        f.boxes.push_back(t.body);
        if (!root && block[1] >= 0 && boneless(t)) {
            grow(f.boxes.back(), g_now.bytes.data() + t.block[block[1]].at, 1, box);
            for (int way = 0; way < ways; way++)
                if (moves[way]) grow(f.boxes.back(), other[way][1].data(), 1, box);
        }
        bind_poses(t, ways, moves, other, uploads);
        found.push_back(&t);
    }
    std::sort(found.begin(), found.end(), [](const Thing* a, const Thing* b) { return a->away > b->away; });
    f.count = (uint32_t)found.size();
    return f;
}

Found gather(uint64_t frame, const float eye[3], float pixel, int ways) {
    Uploads uploads;
    return collect(g_things, g_done, g_done_depth, g_found, uploads, frame, eye, pixel, ways);
}

bool lit(Surface* const* colors, Surface* made[3]) {
    if (g_now.frame != R.frame || !g_lit[1] || (colors[2] == g_lit[1] && colors[3] == g_lit[2])) return false;
    std::copy_n(g_lit, 3, made);
    std::fill_n(g_lit, 3, nullptr);
    return true;
}

constexpr float kFall = 14, kDeepest = 200;

static std::vector<Box> g_ground;

static void find_ground() {
    g_ground.clear();
    for (const Thing& t : g_things) {
        const uint8_t *end = t.slot + t.blocks, *at = std::find(t.slot, end, kBones);
        if (at == end || boneless(t)) at = std::find(t.slot, end, kShape);
        if (t.figure || at == end) continue;
        const Block& b = t.block[at - t.slot];
        const uint32_t matrices = *at == kBones ? b.size / kMatrix : 1;
        Box body{{1e9f, 1e9f, 1e9f}, {-1e9f, -1e9f, -1e9f}};
        if (matrices <= 4) grow(body, g_now.bytes.data() + b.at, matrices, box_of(t));
        if (body.low[0] <= body.high[0]) g_ground.push_back(body);
    }
    std::sort(g_ground.begin(), g_ground.end(), [](const Box& a, const Box& b) { return a.low[1] < b.low[1]; });
}

static float fall_of(const Box& b, const float way[3]) {
    if (way[1] > -0.1f) return kFall;
    float low[3], high[3];
    const float deepest = g_ground.empty() ? 0 : 1.001f * std::max(0.0f, (g_ground[0].low[1] - b.high[1]) / way[1]) + 0.01f;
    for (int i = 0; i < 3; i += 2) low[i] = b.low[i] + std::min(0.0f, way[i] * deepest) - 0.01f, high[i] = b.high[i] + std::max(0.0f, way[i] * deepest) + 0.01f;
    for (const Box& g : g_ground) {
        if (g.low[1] >= b.low[1]) break;
        if (g.low[0] > high[0] || g.high[0] < low[0] || g.low[2] > high[2] || g.high[2] < low[2]) continue;
        const float from = std::max(0.0f, (g.high[1] - b.low[1]) / way[1]), to = (g.low[1] - b.high[1]) / way[1];
        bool under = from < kDeepest;
        for (int i = 0; i < 3 && under; i += 2) under = g.low[i] <= b.high[i] + std::max(way[i] * from, way[i] * to) && g.high[i] >= b.low[i] + std::min(way[i] * from, way[i] * to);
        if (under) return std::clamp(to, kFall, kDeepest);
    }
    return std::max(kFall, (b.low[1] - b.high[1]) / way[1]);
}

constexpr uint64_t kRest = 60;

static bool at_rest(uint32_t addr, bool moves) {
    static FlatTable<uint64_t> last;
    if (last.size() > 4096) last.clear();
    if (moves) last[addr] = R.frame;
    const uint64_t* moved = last.find(addr);
    return !moved || R.frame - *moved > kRest;
}

std::vector<Cast> may_cast(float along[3]) {
    static uint32_t round = 0;
    round++;
    std::vector<Cast> out;
    const bool sun = g_sun.frame == R.frame;
    for (int i = 0; i < 3; i++) along[i] = sun ? g_sun.way[i] : 0;
    if (g_now.frame != R.frame || g_before.frame + 1 != R.frame) return out;
    find_ground();
    for (auto* list : {&g_casters[0], &g_casters[1], &g_things})
        for (const Thing& t : *list) {
            if (sun == (list == &g_things)) continue;
            int root = -1;
            for (uint32_t k = 0; k < t.blocks; k++)
                if (t.slot[k] == kBones || (t.slot[k] == kShape && root < 0)) root = (int)k;
            if (root < 0) continue;
            const Block& b = t.block[root];
            const bool bones = t.slot[root] == kBones;
            Kept* own = g_now.find(t.mesh + t.slot[root], b.addr);
            if (!own || std::exchange(own->round, round) == round) continue;
            const uint32_t addr = twin(g_before, g_now, t.mesh + t.slot[root], b), matrices = bones ? b.size / kMatrix : 1;
            if (!addr) continue;
            const uint8_t *now = g_now.bytes.data() + b.at, *was = g_before.bytes.data() + g_before.find(t.mesh + t.slot[root], addr)->at;
            const float step = std::min(reach(now, was, matrices, box_of(t)), kFar);
            if (at_rest(std::min(addr, b.addr), step > 0) || (!bones && step == 0)) continue;
            Box body{{1e9f, 1e9f, 1e9f}, {-1e9f, -1e9f, -1e9f}};
            grow(body, now, matrices, box_of(t));
            if (body.low[0] > body.high[0]) continue;
            Cast cast;
            auto add = [&](Box b, float step) {
                for (int i = 0; i < 3; i++) b.low[i] -= 1.5f * step + 1, b.high[i] += 1.5f * step + 1;
                cast.push_back({b, fall_of(b, along)});
            };
            if (bones && matrices > 1 && large(body))
                for (const Part& part : parts_of(t, matrices)) {
                    const Box b = part_at(part, {now});
                    float step = 0;
                    for (const Grip& g : part) step = std::max(step, reach(now + g.bone * kMatrix, was + g.bone * kMatrix, 1, g.box));
                    if (b.low[0] <= b.high[0]) add(b, std::min(step, kFar));
                }
            if (cast.empty()) add(body, step);
            out.push_back(cast);
        }
    return out;
}

static FlatTable<bool> g_drawn_again;

static void find_drawn_again() {
    g_drawn_again.clear();
    auto add = [](const Thing& t, bool found) {
        if (t.depth != g_done_depth) return;
        for (uint32_t k = 0; k < t.blocks; k++)
            if (t.slot[k] == kBones || t.slot[k] == kShape) g_drawn_again[(uint64_t)t.slot[k] << 32 | t.block[k].addr] |= found;
    };
    for (size_t n = 0; n < g_done; n++) add(g_things[n], false);
    for (const Thing* t : g_found) add(*t, true);
}

static bool left_alone(const Thing& caster) {
    const uint8_t *end = caster.slot + caster.blocks, *at = std::find(caster.slot, end, caster.bones ? kBones : kShape);
    const bool* found = at == end ? nullptr : g_drawn_again.find((uint64_t)*at << 32 | caster.block[at - caster.slot].addr);
    return found && !*found;
}

static bool follows(const float* now, const float* to, Way way) {
    float size = 0, step[3];
    for (int i = 0; i < 3; i++) {
        step[i] = to[24 + i] - now[24 + i];
        for (int k = 0; k < 3; k++) size += now[4 * i + k] * now[4 * i + k];
    }
    const float slack = 0.05f + 0.5f * std::hypot(step[0], step[1], step[2]);
    for (const Thing* t : g_found) {
        const float *p = t->place, *g = t->goes[way];
        if (t->bones && t->known[way] && std::hypot(p[0] - now[24], p[1] - now[25], p[2] - now[26]) < 0.5f * std::sqrt(size) && std::hypot(g[0] - step[0], g[1] - step[1], g[2] - step[2]) < slack) return true;
    }
    return false;
}

static void read_spot(const float* b, Spot& s) {
    std::copy_n(b, 12, s.box[0]);
    std::copy_n(b + 12, 12, s.at[0]);
    std::copy_n(b + 24, 3, s.middle);
    s.open = b[29], s.up = b[31];
}

Shades shades(uint64_t frame, const float eye[3], float pixel, int ways) {
    Shades s;
    if (g_now.frame != frame || g_before.frame + 1 != frame) return s;
    const bool sun = g_sun.frame == frame;
    std::copy_n(g_sun.way, 3, s.sun);
    std::copy_n(g_sun.dark, 3, s.dark);
    std::copy_n(g_sun.reach, 2, s.reach);
    if (sun) find_drawn_again();
    for (int m = 0; m < 2; m++) {
        std::vector<Thing>& list = g_casters[m];
        g_cast[m].clear();
        if (!sun || list.empty() || !g_sun.camera[m]) continue;
        s.map[m] = g_sun.map[m];
        std::memcpy(s.clip[m], g_now.bytes.data() + g_sun.camera[m] - 1, sizeof s.clip[m]);
        Matrix look;
        std::memcpy(&look, g_now.bytes.data() + g_sun.camera[m] - 1 + sizeof s.clip[m], sizeof look);
        float all[4][4];
        for (int r = 0; r < 4; r++)
            for (int c = 0; c < 4; c++) {
                all[r][c] = c == 3 ? s.clip[m][r][3] : 0;
                for (int k = 0; k < 3; k++) all[r][c] += s.clip[m][r][k] * look.m[4 * k + c];
            }
        std::memcpy(s.clip[m], all, sizeof all);
        Uploads uploads;
        collect(list, list.size(), list[0].depth, g_cast[m], uploads, frame, eye, pixel, ways);
        std::erase_if(g_cast[m], [&](const Thing* t) { return left_alone(*t) || (m ? t->away + fall_of(t->body, s.sun) + 1 < s.reach[0] : t->away * 0.85f - fall_of(t->body, s.sun) - 1 > s.reach[0]); });
        s.casters[m] = (uint32_t)g_cast[m].size();
        for (const Thing* t : g_cast[m]) {
            Cast& cast = s.bodies[m].emplace_back();
            for (const Box& b : t->parts) cast.push_back({b, fall_of(b, s.sun)});
        }
    }
    for (const Contact& c : g_contacts) {
        const uint32_t addr = twin(g_before, g_now, kContact, {c.addr, kContactSize, c.at});
        if (!addr) continue;
        const float *now = (const float*)(g_now.bytes.data() + c.at), *was = (const float*)(g_before.bytes.data() + g_before.find(kContact, addr)->at), *next = (const float*)mem::ptr(addr);
        if (now[30] >= 1) continue;
        std::array<Spot, 3> spot;
        read_spot(now, spot[0]);
        spot[1] = spot[2] = spot[0];
        bool moves = false;
        for (int way = 0; way < ways; way++) {
            const float* to = way == BACK ? was : next;
            if (way == AHEAD && !std::memcmp(next, was, kContactSize)) continue;
            float gone = 0, reach = 0;
            bool fine = true;
            for (int i = 0; i < 32; i++) fine = fine && std::isfinite(to[i]);
            for (int i = 0; i < 3; i++) {
                gone = std::max(gone, std::abs(to[24 + i] - now[24 + i]));
                for (int k = 0; k < 4; k++) reach = std::max(reach, std::abs(to[4 * i + k] - now[4 * i + k]));
            }
            if (!fine || gone > kFar || reach < 1e-4f || !follows(now, to, (Way)way)) continue;
            read_spot(to, spot[1 + way]);
            moves = true;
        }
        for (Spot& p : spot) p.deep = std::min({g_sun.dark[0], g_sun.dark[1], g_sun.dark[2]}) * std::min({g_sun.dark[0], g_sun.dark[1], g_sun.dark[2]});
        if (moves) s.spots.push_back(spot);
    }
    return s;
}

static void draw_one(VkCommandBuffer cmd, VkDescriptorSet inputs, const Push& push, const Thing& t, VkPipeline pipe, Way way) {
    DrawIndices indices;
    if (!draw_indices(t.prim, t.count, t.indexType, t.indexAddr, indices)) return;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    const VkDescriptorSet sets[2] = {t.sets[way], inputs};
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, t.maker->layout, 0, 2, sets, 0, nullptr);
    vkCmdPushConstants(cmd, t.maker->layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof push, &push);
    for (uint32_t k = 0; k < t.vertexBuffers; k++) {
        const LatteParsedFetchShaderBufferGroup* group = nullptr;
        for (auto& g : t.fs->bufferGroups)
            if ((uint32_t)g.attributeBufferIndex == t.vertices[k].slot) group = &g;
        const Upload u = group && group->wide ? wide_vertex_buffer(*group->wide, t.vertices[k].addr, t.vertices[k].size, t.maker->vs->spareBones)
                                              : vertex_buffer(t.vertices[k].addr, t.vertices[k].size, group ? group->swapped : nullptr);
        vkCmdBindVertexBuffers(cmd, t.vertices[k].slot, 1, &u.buf, &u.offset);
    }
    if (indices.n) {
        vkCmdBindIndexBuffer(cmd, indices.u.buf, 0, indices.indexType);
        vkCmdDrawIndexed(cmd, indices.n, t.instances, (uint32_t)(indices.u.offset / indices.elem), (int32_t)t.baseVertex, 0);
    } else {
        vkCmdDraw(cmd, t.count, t.instances, t.baseVertex, 0);
    }
}

static void draw_all(VkCommandBuffer cmd, VkDescriptorSet inputs, Push& push, bool picture, Way way, bool figures) {
    for (size_t k = 0; k < g_found.size(); k++) {
        const size_t n = picture && !figures ? g_found.size() - 1 - k : k;
        const Thing& t = *g_found[n];
        if (picture && t.figure != figures) continue;
        push.v[5][1] = (float)(n + 1) / 255;
        push.v[5][3] = t.figure ? 1 : t.slow ? 0 : 0.5f;
        draw_one(cmd, inputs, push, t, picture ? t.maker->picturePipe : t.maker->idPipe, way);
    }
}

void draw_casters(VkCommandBuffer cmd, VkDescriptorSet inputs, int map, Way way, float time, const int to[2], const int box[4], const std::vector<uint8_t>& seen) {
    const VkRect2D inside{{box[0] + to[0], box[1] + to[1]}, {(uint32_t)(box[2] - box[0]), (uint32_t)(box[3] - box[1])}};
    vkCmdSetScissor(cmd, 0, 1, &inside);
    Push push{};
    push.v[3][0] = (float)to[0], push.v[3][1] = (float)to[1];
    push.v[5][0] = std::abs(time);
    for (size_t n = 0; n < g_cast[map].size(); n++) {
        if (!seen[n]) continue;
        const Thing* t = g_cast[map][n];
        VkViewport view = t->view;
        push.v[4][0] = view.x, push.v[4][1] = view.y, push.v[4][2] = view.width, push.v[4][3] = view.height;
        view.x += (float)to[0], view.y += (float)to[1];
        vkCmdSetViewport(cmd, 0, 1, &view);
        draw_one(cmd, inputs, push, *t, time == 0 ? t->maker->idPipe : t->maker->picturePipe, way);
    }
}

void draw_ids(VkCommandBuffer cmd, VkDescriptorSet inputs, const VkRect2D& area) {
    if (g_found.empty()) return;
    vkCmdSetViewport(cmd, 0, 1, &g_found[0]->view);
    vkCmdSetScissor(cmd, 0, 1, &area);
    Push push{};
    draw_all(cmd, inputs, push, false, AHEAD, false);
}

void draw_picture(VkCommandBuffer cmd, VkDescriptorSet inputs, Push push, Way way, float time, float w, float h, const VkViewport& shown, bool figures) {
    if (g_found.empty()) return;
    const VkViewport& v = g_found[0]->view;
    const float at[4] = {v.x / w, v.y / h, v.width / w, v.height / h};
    std::copy_n(at, 4, push.v[4]);
    const VkViewport to{shown.x + at[0] * shown.width, shown.y + at[1] * shown.height, at[2] * shown.width, at[3] * shown.height, 0, 1};
    vkCmdSetViewport(cmd, 0, 1, &to);
    const VkRect2D inside{{std::max(0, (int)shown.x), std::max(0, (int)shown.y)}, {(uint32_t)std::max(0.0f, std::ceil(shown.width)), (uint32_t)std::max(0.0f, std::ceil(shown.height))}};
    vkCmdSetScissor(cmd, 0, 1, &inside);
    push.v[5][0] = std::abs(time);
    draw_all(cmd, inputs, push, true, way, figures);
}
}

#include "between_draws.inl"

// Records a draw whose state is resolved (Prepared): dynamic state, vertex buffers, descriptors and
// the draw itself, inside the current render pass.
static void record_draw(const uint32_t* regs, const Prepared& P, uint32_t prim, uint32_t count, uint32_t indexType,
                        uint32_t indexAddr, uint32_t baseVertex, uint32_t instances, const DrawIndices& indices) {
    LatteFetchShader* fs = P.fs;
    Shader* vs = P.vs;
    Shader* ps = P.ps;
    const StageTextures& vtex = P.vtex;
    const StageTextures& ptex = P.ptex;
    Surface* const* colors = P.colors;
    Surface* depth = P.depth;
    const uint32_t depthSlice = P.depthSlice;
    const float targetScale = P.targetScale, k = P.k, targetScaleY = P.targetScaleY, ky = P.ky;
    const uint32_t sx = P.sx, sy = P.sy, ex = P.ex, ey = P.ey, w = P.w, h = P.h;
    const uint32_t stDepthControl = P.depthControl;
    Pipeline* pipe = P.pipe;
    LATTE_PA_SU_SC_MODE_CNTL pm;
    uint32_t pmr = regs[REGADDR::PA_SU_SC_MODE_CNTL];
    memcpy(&pm, &pmr, 4);
    const bool prof = g_draw_prof;
    const uint64_t tr0 = prof ? dprof_ns() : 0;
    VkCommandBuffer cmd = command_buffer();
    if (g_slow_pipelines.on() && pipe->status.load(std::memory_order_acquire) != CS_READY) {
        rec::bind_unfinished_pipeline(finished_pipeline, pipe);
        g_ds.pipeline = VK_NULL_HANDLE;
    } else if (!g_ds.valid || g_ds.pipeline != pipe->pipeline) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe->pipeline);
        g_ds.pipeline = pipe->pipeline;
    }

    const uint32_t clipCtlNow = regs[REGADDR::PA_CL_CLIP_CNTL];
    const bool dynSame = g_ds.valid && regs == gx2::regs() && g_ds.dynGen == g_dyn_state_gen &&
                         g_ds.dynDepthCtl == stDepthControl && g_ds.dynScMode == pmr &&
                         g_ds.dynClipCtl == clipCtlNow && g_ds.dynK == k && g_ds.dynKy == ky;
    if (!dynSame) {
        LATTE_DB_STENCILREFMASK sf;
        LATTE_DB_STENCILREFMASK_BF sbk;
        uint32_t rf = regs[REGADDR::DB_STENCILREFMASK], rb = regs[REGADDR::DB_STENCILREFMASK_BF];
        memcpy(&sf, &rf, 4);
        memcpy(&sbk, &rb, 4);
        LATTE_DB_DEPTH_CONTROL dc;
        memcpy(&dc, &stDepthControl, 4);
        bool backSeparate = dc.get_BACK_STENCIL_ENABLE();
        const uint32_t stencil[6] = {sf.get_STENCILREF_F(), backSeparate ? sbk.get_STENCILREF_B() : sf.get_STENCILREF_F(), sf.get_STENCILMASK_F(), sf.get_STENCILWRITEMASK_F(),
                                     backSeparate ? sbk.get_STENCILMASK_B() : sf.get_STENCILMASK_F(),
                                     backSeparate ? sbk.get_STENCILWRITEMASK_B() : sf.get_STENCILWRITEMASK_F()};
        if (!g_ds.valid || memcmp(stencil, g_ds.stencil, sizeof stencil) != 0) {
            vkCmdSetStencilReference(cmd, VK_STENCIL_FACE_FRONT_BIT, stencil[0]);
            vkCmdSetStencilReference(cmd, VK_STENCIL_FACE_BACK_BIT, stencil[1]);
            vkCmdSetStencilCompareMask(cmd, VK_STENCIL_FACE_FRONT_BIT, stencil[2]);
            vkCmdSetStencilWriteMask(cmd, VK_STENCIL_FACE_FRONT_BIT, stencil[3]);
            vkCmdSetStencilCompareMask(cmd, VK_STENCIL_FACE_BACK_BIT, stencil[4]);
            vkCmdSetStencilWriteMask(cmd, VK_STENCIL_FACE_BACK_BIT, stencil[5]);
            memcpy(g_ds.stencil, stencil, sizeof stencil);
        }
        if (!g_ds.valid || memcmp(&regs[REGADDR::CB_BLEND_RED], g_ds.blend, sizeof g_ds.blend) != 0) {
            vkCmdSetBlendConstants(cmd, (const float*)&regs[REGADDR::CB_BLEND_RED]);
            memcpy(g_ds.blend, &regs[REGADDR::CB_BLEND_RED], sizeof g_ds.blend);
        }
        float bias[3] = {0, 0, 0};
        if (pm.get_OFFSET_FRONT_ENABLED()) {
            bias[2] = gx2::bitsf(regs[REGADDR::PA_SU_POLY_OFFSET_FRONT_SCALE]) / 16.0f;
            bias[0] = gx2::bitsf(regs[REGADDR::PA_SU_POLY_OFFSET_FRONT_OFFSET]);
            bias[1] = R.features.depthBiasClamp ? gx2::bitsf(regs[REGADDR::PA_SU_POLY_OFFSET_CLAMP]) : 0.0f;
        }
        if (!g_ds.valid || memcmp(bias, g_ds.bias, sizeof bias) != 0) {
            vkCmdSetDepthBias(cmd, bias[0], bias[1], bias[2]);
            memcpy(g_ds.bias, bias, sizeof bias);
        }
        const float lineWidth = line_width(regs[mmPA_SU_LINE_CNTL], k);
        if (!g_ds.valid || lineWidth != g_ds.lineWidth) {
            vkCmdSetLineWidth(cmd, lineWidth);
            g_ds.lineWidth = lineWidth;
        }
        const VkViewport vpNow = guest_viewport(regs, k, ky);
        if (!g_ds.valid || memcmp(&vpNow, &g_ds.viewport, sizeof vpNow) != 0) {
            vkCmdSetViewport(cmd, 0, 1, &vpNow);
            g_ds.viewport = vpNow;
        }
        if (regs == gx2::regs()) {
            g_ds.dynGen = g_dyn_state_gen;
            g_ds.dynDepthCtl = stDepthControl;
            g_ds.dynScMode = pmr;
            g_ds.dynClipCtl = clipCtlNow;
            g_ds.dynK = k;
            g_ds.dynKy = ky;
        } else {
            g_ds.dynGen = 0;
        }
    }
    const VkViewport& vp = g_ds.viewport;
    VkRect2D scissor{{(int32_t)sx, (int32_t)sy}, {ex - sx, ey - sy}};
    if (!g_ds.valid || memcmp(&scissor, &g_ds.scissor, sizeof scissor) != 0) {
        vkCmdSetScissor(cmd, 0, 1, &scissor);
        g_ds.scissor = scissor;
    }
    g_ds.valid = true;

    if (g_ds.vbSerial != R.cmdSerial) {
        memset(g_ds.vbGuestAddr, 0, sizeof g_ds.vbGuestAddr);
        g_ds.vbSerial = R.cmdSerial;
    }
    for (auto& g : fs->bufferGroups) {
        uint32_t addr = regs[mmSQ_VTX_ATTRIBUTE_BLOCK_START + g.attributeBufferIndex * 7];
        uint32_t size = regs[mmSQ_VTX_ATTRIBUTE_BLOCK_START + g.attributeBufferIndex * 7 + 1] + 1;
        if (!addr || addr + (uint64_t)size > 0x100000000ull) continue;
        uint32_t slot = (uint32_t)g.attributeBufferIndex;
        if (slot < 16 && g_track_writes && g_ds.vb[slot] != VK_NULL_HANDLE &&
            g_ds.vbGuestAddr[slot] == addr && g_ds.vbGuestSize[slot] == size &&
            g_ds.vbSwap[slot] == g.swapped && g_ds.vbWide[slot] == g.wide &&
            (!g.wide || g_ds.vbSpareBones[slot] == vs->spareBones) &&
            memw::unchanged_since(addr, size, g_ds.vbGen[slot])) {
            g_bytes_vtx_reused += size;
            continue;
        }
        const uint64_t vbGenNow = g_track_writes ? memw::now() : 0;
        Upload u = g.wide ? wide_vertex_buffer(*g.wide, addr, size, vs->spareBones) : vertex_buffer(addr, size, g.swapped);
        VkDeviceSize off = u.offset;
        if (slot < 16) {
            if (g_ds.vb[slot] != u.buf || g_ds.vbOffset[slot] != off) {
                vkCmdBindVertexBuffers(cmd, slot, 1, &u.buf, &off);
                g_ds.vb[slot] = u.buf;
                g_ds.vbOffset[slot] = off;
            }
            g_ds.vbGuestAddr[slot] = addr;
            g_ds.vbGuestSize[slot] = size;
            g_ds.vbSwap[slot] = g.swapped;
            g_ds.vbWide[slot] = g.wide;
            g_ds.vbSpareBones[slot] = vs->spareBones;
            g_ds.vbGen[slot] = vbGenNow;
        } else {
            vkCmdBindVertexBuffers(cmd, slot, 1, &u.buf, &off);
        }
    }
    if (prof) g_dprof.recState += dprof_ns() - tr0;
    StageBind vsBind = prepare_stage(regs, vs, true, vtex, targetScale, targetScaleY, ps->effect);
    StageBind psBind = pipe->noPs ? StageBind{} : prepare_stage(regs, ps, false, ptex, targetScale, targetScaleY, ps->effect);
    const uint64_t tc0 = prof ? dprof_ns() : 0;
    bind_draw_stages(cmd, pipe->layout, vsBind, psBind);
    g_any_input_draws += ps->takesAnyInputs;

    static uint64_t drawInFrame = 0, lastFrame = 0;
    if (lastFrame != R.frame) { lastFrame = R.frame; drawInFrame = 0; }
    uint64_t thisDraw = drawInFrame++;
    DLOG("[draw]   #%llu", (unsigned long long)thisDraw);
    DLOG("[draw]   -> target %ux%u fmt %d depth %d (slice %u of %u) vp %.0f,%.0f %.0fx%.0f", w, h,
         colors[0] ? (int)colors[0]->img.format : 0, depth != nullptr, depthSlice, depth ? depth->slices : 0, vp.x, vp.y, vp.width,
         vp.height);
    occlusion_draw(targetScale * targetScaleY);
    if (!indices.n) {
        vkCmdDraw(cmd, count, instances, baseVertex, 0);
    } else {
        // the index buffer stays bound at the start of its chunk; draws select theirs with firstIndex
        const Upload& u = indices.u;
        if (g_ds.ib != u.buf || g_ds.ibType != indices.indexType) {
            vkCmdBindIndexBuffer(cmd, u.buf, 0, indices.indexType);
            g_ds.ib = u.buf;
            g_ds.ibType = indices.indexType;
        }
        const bool canMerge = indices.type == VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST && instances == 1 && !g_occlusion_asked && !rp::enabled();
        rec::CmdDrawIndexedCoalesce(cmd, indices.n, instances, (uint32_t)(u.offset / indices.elem), (int32_t)baseVertex, 0, canMerge);
    }
    prof_draw(regs[mmSQ_PGM_START_PS] << 8);
    if (prof) g_dprof.recCmd += dprof_ns() - tc0;
    static const std::vector<uint8_t> kEmptyVars;
    if (rp::enabled()) moving::note(regs, P, prim, count, indexType, indexAddr, baseVertex, instances, indices.type, vp, vsBind.hasVars ? g_last_vars[0][g_last_vars_cur[0]].data : kEmptyVars);
    if (rp::enabled()) between::note(regs, P, prim, count, indexType, indexAddr, baseVertex, instances, vp);
    if (title_texts::watching()) note_title_text(regs, ps, ptex);
    static uint64_t dumpFrame = ~0ull;
    static std::set<uint64_t> dumpDraws = [] {
        std::set<uint64_t> d;
        if (const char* e = getenv("PAINTSPLASH_DUMP_DRAWS")) {
            char* p;
            dumpFrame = strtoull(e, &p, 10);
            while (*p == ':' || *p == ',') { p++; d.insert(strtoull(p, &p, 10)); }
        }
        return d;
    }();
    static uint32_t tracePS = 0;
    static uint64_t traceFrom = 0, traceTo = ~0ull;
    static bool traceInit = [] {
        if (const char* e = getenv("PAINTSPLASH_TRACE_PS")) {
            char* p;
            tracePS = (uint32_t)strtoul(e, &p, 16);
            if (*p == ':') { traceFrom = strtoull(p + 1, &p, 10); traceTo = *p == '-' ? strtoull(p + 1, nullptr, 10) : traceFrom; }
        }
        return true;
    }();
    (void)traceInit;
    if ((tracePS && R.frame >= traceFrom && R.frame <= traceTo && (regs[mmSQ_PGM_START_PS] << 8) == tracePS) ||
        (capturing() && count <= 6)) {
        uint32_t vb = regs[mmSQ_VTX_ATTRIBUTE_BLOCK_START];
        uint32_t stride = (regs[mmSQ_VTX_ATTRIBUTE_BLOCK_START + 2] >> 11) & 0xFFFF;
        char line[1024];
        snprintf(line, sizeof line, "[trace] f%llu #%llu tex %08X vb %08X v0 %.1f,%.1f v1 %.1f,%.1f v2 %.1f,%.1f v3 %.1f,%.1f",
                 (unsigned long long)R.frame, (unsigned long long)thisDraw, regs[REGADDR::SQ_TEX_RESOURCE_WORD0_N_PS + 2] << 8, vb,
                 bitsf_(ld32(vb)), bitsf_(ld32(vb + 4)), bitsf_(ld32(vb + stride)), bitsf_(ld32(vb + stride + 4)),
                 bitsf_(ld32(vb + 2 * stride)), bitsf_(ld32(vb + 2 * stride + 4)), bitsf_(ld32(vb + 3 * stride)),
                 bitsf_(ld32(vb + 3 * stride + 4)));
        if (capturing()) dlog("%s", line); else LOG("%s", line);
    }
    if (capturing() && count <= 6 && colors[0]) {  // full-screen pass
        char name[160];
        snprintf(name, sizeof name, "%s/draw_%04llu_PS%08X_CB%08X.png", g_capture_dir.c_str(), (unsigned long long)thisDraw,
                 regs[mmSQ_PGM_START_PS] << 8, regs[mmCB_COLOR0_BASE]);
        dump_texture(colors[0]->img, name, true, false);
    }
    if (R.frame == dumpFrame && dumpDraws.count(thisDraw)) {
        char name[64];
        snprintf(name, sizeof name, "draw_%llu_%llu.png", (unsigned long long)R.frame, (unsigned long long)thisDraw);
        for (int ci = 0; ci < 8; ci++) if (colors[ci]) { dump_texture(colors[ci]->img, name, true, false); break; }
        if (depth) {
            snprintf(name, sizeof name, "draw_%llu_%llu_depth.png", (unsigned long long)R.frame, (unsigned long long)thisDraw);
            dump_texture(depth->img, name, true, false);
        }
    }
}

static constexpr uint32_t kRegisters = 0x10000;
struct HeldDraw {
    std::vector<uint32_t> regs;
    uint32_t prim = 0, count = 0, indexType = 0, indexAddr = 0, baseVertex = 0, instances = 0;
    uint64_t frame = ~0ull;
    bool redrawing = false;
};
static HeldDraw g_corners;
static HeldDraw g_tv_page;
static const Surface* g_tv_page_target = nullptr;
static uint32_t g_tv_page_inputs[36];
static int g_tv_page_input_count = 0;

static void record_tv_page_inputs(const uint32_t* regs, const Shader* vs, const Shader* ps) {
    g_tv_page_input_count = 0;
    auto collect = [&](const Shader* sh, bool vertex) {
        if (!sh || !sh->dec) return;
        const uint32_t texBase = vertex ? REGADDR::SQ_TEX_RESOURCE_WORD0_N_VS : REGADDR::SQ_TEX_RESOURCE_WORD0_N_PS;
        auto& rm = sh->dec->resourceMapping;
        for (sint32 i = 0; i < rm.getTextureCount() && g_tv_page_input_count < 36; i++) {
            const sint32 unit = rm.getRelativeTextureUnitFromRelativeBindingPoint(i);
            if (unit < 0) continue;
            const uint32_t addr = (regs[texBase + unit * 7 + 2] & ~7u) << 8;
            if (addr) g_tv_page_inputs[g_tv_page_input_count++] = addr;
        }
    };
    collect(vs, true);
    collect(ps, false);
}

static void hold(HeldDraw& h, const uint32_t* regs, uint32_t prim, uint32_t count, uint32_t indexType, uint32_t indexAddr, uint32_t baseVertex, uint32_t instances) {
    h.regs.assign(regs, regs + kRegisters);
    h.prim = prim, h.count = count, h.indexType = indexType, h.indexAddr = indexAddr;
    h.baseVertex = baseVertex, h.instances = instances, h.frame = R.frame;
}

static void redraw(HeldDraw& h) {
    prep_invalidate();
    h.redrawing = true;
    draw(h.regs.data(), h.prim, h.count, h.indexType, h.indexAddr, h.baseVertex, h.instances);
    h.redrawing = false;
    prep_invalidate();
}

void draw_tv_page(uint32_t addr) {
    if (!g_tv_page_target) return;
    bool hit = g_tv_page_target->addr == addr;
    for (int k = 0; !hit && k < g_tv_page_input_count; k++)
        hit = ((g_tv_page_inputs[k] ^ addr) & ~0x7FFu) == 0;
    if (!hit) return;
    g_tv_page_target = nullptr;
    g_tv_page_input_count = 0;
    redraw(g_tv_page);
}

static bool tv_page_conflicts_pass(Surface* const* colors, Surface* depth) {
    if (!g_tv_page_target) return false;
    const uint32_t tAddr = g_tv_page_target->addr;
    auto hits = [&](uint32_t addr) {
        if (((addr ^ tAddr) & ~0x7FFu) == 0) return true;
        for (int i = 0; i < g_tv_page_input_count; i++)
            if (((g_tv_page_inputs[i] ^ addr) & ~0x7FFu) == 0) return true;
        return false;
    };
    for (int i = 0; i < 8; i++)
        if (colors[i] && hits(colors[i]->addr)) return true;
    return depth && hits(depth->addr);
}

static bool pass_copy_hazard(Surface* const* colors, Surface* depth) {
    if (g_color_copy.waits) {
        for (int i = 0; i < 8; i++)
            if (colors[i] && (colors[i] == g_color_copy.from || colors[i] == g_color_copy.to)) return true;
    }
    if (g_depth_copy.waits && depth && depth == g_depth_copy.to) return true;
    if (colors[0] && (shown_copy_waits(colors[0]) || pad_left_out(colors[0]))) return true;
    return tv_page_conflicts_pass(colors, depth);
}

void reset_deferred_draws() {
    g_tv_page_target = nullptr;
    g_tv_page_input_count = 0;
    g_tv_page = {};
    g_corners = {};
    g_post_sh_epoch++;
    g_fetch_last.frame = ~0ull;
    for (auto& e : g_fetch_addr) e.frame = ~0ull;
}

static bool tall_picture() {
    float wide, up, down;
    tv_shape(wide, up, down);
    return (wide != 1.0f || up + down != 2.0f) && !tv_shape_lasts();
}

void draw_corners() {
    prep_invalidate();
    if (g_corners.frame != R.frame) return;
    redraw(g_corners);
    if (tall_picture()) g_corners.frame = ~0ull;
}

// PAINTSPLASH_CHECK_DRAWS: what a shortcut answers is worked out in full as well and compared
const bool g_check_draws = getenv("PAINTSPLASH_CHECK_DRAWS") != nullptr;
static uint64_t g_checked, g_check_wrong;
void check_same(const char* what, bool same) {
    if (!same && g_check_wrong++ < 200) LOG("[check] frame %llu draw %llu: %s differs", (unsigned long long)R.frame, (unsigned long long)R.drawCount, what);
    if (++g_checked % 5000000 == 0) LOG("[check] %llu answers compared, %llu wrong", (unsigned long long)g_checked, (unsigned long long)g_check_wrong);
}
struct DrawCheck {
    Prepared was;
    bool finished = false;
    DrawCheck() : was(g_prep) {}
    ~DrawCheck() {
        check_same("drawn at all", finished);
    }
    void finish(const Prepared& now, bool same_pass) {
        finished = true;
        auto test = [](const char* what, const auto& a, const auto& b) { check_same(what, a == b); };
        test("the pass", same_pass, true);
        test("vertex layout", was.fs, now.fs); test("vertex program", was.vs, now.vs); test("pixel program", was.ps, now.ps); test("pipeline", was.pipe, now.pipe);
        for (int i = 0; i < 8; i++) test("a target", was.colors[i], now.colors[i]);
        test("depth", was.depth, now.depth); test("depth slice", was.depthSlice, now.depthSlice); test("depth control", was.depthControl, now.depthControl);
        test("the size", std::array{was.w, was.h, was.sx, was.sy, was.ex, was.ey}, std::array{now.w, now.h, now.sx, now.sy, now.ex, now.ey});
        test("the scale", std::array{was.targetScale, was.targetScaleY, was.k, was.ky}, std::array{now.targetScale, now.targetScaleY, now.k, now.ky});
        for (int stage = 0; stage < 2; stage++) {
            const StageTextures &a = stage ? was.ptex : was.vtex, &b = stage ? now.ptex : now.vtex;
            test("texture count", a.count, b.count);
            for (int i = 0; i < b.count; i++) {
                test("a view", a.view[i], b.view[i]); test("a sampler", a.sampler[i], b.sampler[i]); test("an image", a.sampled[i], b.sampled[i]); test("a surface", a.surf[i], b.surf[i]);
            }
            for (int u = 0; u < LATTE_NUM_MAX_TEX_UNITS; u++) test("a unit's size", std::array{a.unitScale[u], a.unitScaleY[u], (float)a.unitW[u], (float)a.unitH[u]}, std::array{b.unitScale[u], b.unitScaleY[u], (float)b.unitW[u], (float)b.unitH[u]});
        }
    }
};

// the game gives nearly every mesh its own copy of the vertex layout program
static bool same_layout(const uint32_t* regs) {
    if (regs[mmSQ_PGM_START_FS] == g_prep_key.layout) return true;
    uint64_t key;
    if (!g_prep.anyMesh || get_fetch_shader(regs, &key) != g_prep.fs) return false;
    g_prep_key.layout = regs[mmSQ_PGM_START_FS];
    return true;
}

struct PassPrepSlot {
    uint64_t epoch = 0;
    uint64_t fbHash = 0;
    uint64_t checkedFrame = ~0ull, fsGen = 0;
    uint64_t vsDigest = 0, psDigest = 0;
    uint32_t prim = 0, vsAddr = 0, vsSize = 0, psAddr = 0, psSize = 0, fsAddr = 0, fsSize = 0, fsByteSize = 0;
    uint32_t depthControl = 0, colorControl = 0, targetMask = 0, scMode = 0, clipCntl = 0;
    uint32_t blend[8] = {};
    uint8_t strideCount = 0;
    uint8_t strideIdx[16] = {};
    uint16_t strides[16] = {};
    uint32_t tl = 0, br = 0;
    uint8_t clearsKnownFinite = 0;
    uint8_t writesColorMask = 0;
    bool writesDepth = false;
    bool anyMesh = false;
    LatteFetchShader* fs = nullptr;
    Shader* vs = nullptr;
    Shader* ps = nullptr;
    Surface* colors[8] = {};
    uint32_t colorSlices[8] = {};
    Surface* depth = nullptr;
    uint32_t depthSlice = 0;
    uint32_t w = 0, h = 0, sx = 0, sy = 0, ex = 0, ey = 0;
    float targetScale = 1.0f, targetScaleY = 1.0f, k = 1.0f, ky = 1.0f;
    Pipeline* pipe = nullptr;
    uint32_t pipeDepthControl = 0;
};
struct PassPrepCache {
    static constexpr uint32_t kSlots = 1024;
    uint64_t epoch = 0, setEpoch = ~0ull;
    size_t surfaces = 0;
    bool fast = false;
    PassPrepSlot slots[kSlots];
};
static PassPrepCache g_pass_cache;

struct PostShaderSlot {
    uint64_t epoch = 0;
    uint64_t fbHash = 0;
    const LatteFetchShader* fs = nullptr;
    Shader* vs = nullptr;
    Shader* ps = nullptr;
    uint32_t prim = 0, depthControl = 0, colorControl = 0, targetMask = 0, scMode = 0, clipCntl = 0;
    uint32_t blend[8] = {};
    uint32_t tl = 0, br = 0;
    uint8_t clearsKnownFinite = 0;
    uint8_t writesColorMask = 0;
    bool writesDepth = false;
    bool anyMesh = false;
    Surface* colors[8] = {};
    uint32_t colorSlices[8] = {};
    Surface* depth = nullptr;
    uint32_t depthSlice = 0;
    uint32_t w = 0, h = 0, sx = 0, sy = 0, ex = 0, ey = 0;
    float targetScale = 1.0f, targetScaleY = 1.0f, k = 1.0f, ky = 1.0f;
    Pipeline* pipe = nullptr;
    uint32_t pipeDepthControl = 0;
};
struct PostShaderPassCache {
    static constexpr uint32_t kSlots = 1024;
    uint64_t epoch = 0, setEpoch = ~0ull;
    size_t surfaces = 0;
    bool fast = false;
    PostShaderSlot slots[kSlots];
};
static PostShaderPassCache g_post_sh_cache;

static inline uint64_t current_fb_hash(const uint32_t* regs) {
    static uint64_t lastGen = ~0ull, lastHash = 0;
    if (lastGen == g_fb_state_gen) return lastHash;
    uint32_t buf[8 * 6 + 6];
    memcpy(buf + 0, &regs[mmCB_COLOR0_BASE], 32);
    memcpy(buf + 8, &regs[mmCB_COLOR0_SIZE], 32);
    memcpy(buf + 16, &regs[mmCB_COLOR0_VIEW], 32);
    memcpy(buf + 24, &regs[mmCB_COLOR0_INFO], 32);
    memcpy(buf + 32, &regs[mmCB_COLOR0_TILE], 32);
    memcpy(buf + 40, &regs[mmCB_COLOR0_FRAG], 32);
    buf[48] = regs[mmDB_DEPTH_SIZE];
    buf[49] = regs[mmDB_DEPTH_VIEW];
    buf[50] = regs[mmDB_DEPTH_BASE];
    buf[51] = regs[mmDB_DEPTH_INFO];
    buf[52] = regs[mmDB_HTILE_DATA_BASE];
    buf[53] = regs[gx2::kDepthSlicesReg];
    lastGen = g_fb_state_gen;
    lastHash = fast_hash_bytes(buf, sizeof buf);
    return lastHash;
}

static inline uint32_t post_sh_index(uint64_t fbHash, const LatteFetchShader* fs, const Shader* vs, const Shader* ps, uint32_t prim, uint32_t depthCtl, uint32_t scMode, uint32_t tMask, uint32_t blend0) {
    uint64_t h = fbHash ^ (uintptr_t)fs ^ ((uintptr_t)vs * 0x9E3779B97F4A7C15ull) ^ ((uintptr_t)ps * 0xBF58476D1CE4E5B9ull) ^
                 ((uint64_t)prim << 32) ^ ((uint64_t)depthCtl * 2654435761ull) ^ ((uint64_t)tMask * 3266489917ull) ^ ((uint64_t)blend0 << 3) ^ scMode;
    h ^= h >> 33;
    h *= 0xff51afd7ed558ccdull;
    return (uint32_t)(h >> 32) & (PostShaderPassCache::kSlots - 1);
}

static inline uint32_t pass_prep_index(uint64_t fbHash, uint32_t vsAddr, uint32_t psAddr, uint64_t psDigest, uint32_t prim, uint32_t depthControl, uint32_t scMode) {
    uint64_t h = fbHash ^ (uint64_t)vsAddr ^ ((uint64_t)psAddr * 2654435761ull) ^ psDigest ^ ((uint64_t)prim * 3266489917ull) ^
                 ((uint64_t)depthControl * 668265263ull) ^ scMode;
    h ^= h >> 33;
    h *= 0xff51afd7ed558ccdull;
    return (uint32_t)(h >> 32) & (PassPrepCache::kSlots - 1);
}

void draw(const uint32_t* regs, uint32_t prim, uint32_t count, uint32_t indexType, uint32_t indexAddr, uint32_t baseVertex,
          uint32_t instances) {
    static bool cacheLoaded = (g_draw_prof = getenv("PAINTSPLASH_DRAW_PROF") != nullptr, cache_load(), true);
    (void)cacheLoaded;
    R.drawCount++;
    draws_since_commit()++;
    DLOG("[draw] prim %X count %u idx %u@%08X VS %08X PS %08X CB0 %08X info %08X DB %08X depthctl %08X blend %08X mask %08X",
         prim, count, indexType, indexAddr, regs[mmSQ_PGM_START_VS] << 8, regs[mmSQ_PGM_START_PS] << 8, regs[mmCB_COLOR0_BASE],
         regs[mmCB_COLOR0_INFO], regs[mmDB_DEPTH_BASE], regs[REGADDR::DB_DEPTH_CONTROL], regs[REGADDR::CB_COLOR_CONTROL],
         regs[REGADDR::CB_TARGET_MASK]);
    if (!count || !instances) return;
    ((uint32_t*)regs)[REGADDR::VGT_PRIMITIVE_TYPE] = prim;
    if (regs[REGADDR::VGT_GS_MODE] & 3) { g_skip[SK_GS]++; return; }  // geometry shaders: not supported yet
    if (gx2::special_state(8) || gx2::special_state(5)) return;
    if (regs[REGADDR::PA_CL_CLIP_CNTL] & (1 << 22)) { g_skip[SK_RASTER_KILL]++; return; }  // rasterization disabled
    // fast path: nothing but data registers (uniform constants, uniform block and vertex buffer
    // addresses, the place of an equal vertex layout program) changed since the previous draw, which is in the same render pass, and no surface was
    // created, written or invalidated since: everything resolved for it still holds (runs of draws of
    // the same object with different matrices: grass, trees, crowds)
    std::optional<DrawCheck> check;
    const uint64_t passBefore = g_pass_serial;
    if (g_prep_key.valid && g_prep_key.prim == prim &&
        g_prep_key.frame == R.frame && g_prep_key.writeSeq == write_seq() && g_prep_key.surfaces == R.surfaces.size() &&
        g_prep_key.pass == g_pass_serial && R.pass != VK_NULL_HANDLE && g_prep_key.kept == g_keeps &&
        g_prep_key.occlusion == g_occlusion_asked && g_prep_key.fast == fast_shaders() && same_layout(regs) &&
        !pass_copy_hazard(g_prep.colors, g_prep.depth) &&
        !(g_depth_copy.waits && (g_prep.depthControl & 4) && g_prep.depth == g_depth_copy.from)) {
        if (g_prep_key.gen == g_draw_state_gen) {
            const bool prof = g_draw_prof;
            const uint64_t ti0 = prof ? dprof_ns() : 0;
            DrawIndices indices;
            if (!draw_indices(prim, count, indexType, indexAddr, indices)) { g_skip[SK_PRIM]++; return; }
            if (prof) g_dprof.indices += dprof_ns() - ti0;
            if (checked_uniforms_hold(g_prep.ps->dec, regs)) {
                if (!g_check_draws) {
                    g_fast_draws++;
                    record_draw(regs, g_prep, prim, count, indexType, indexAddr, baseVertex, instances, indices);
                    return;
                }
                check.emplace();
            }
        } else if (g_prep_key.shaderGen == g_shader_state_gen &&
                   (g_draw_dirty_mask & ~(kSgPsTex | kSgVsTex | kSgScissor)) == 0 &&
                   (!g_tv_page_target || (!units_reading(regs, g_prep.vs, true, g_tv_page_target->addr) && !units_reading(regs, g_prep.ps, false, g_tv_page_target->addr))) &&
                   !rp::enabled() && g_prep.ps->effect == game_effects::NONE &&
                   checked_uniforms_hold(g_prep.ps->dec, regs) &&
                   (!(g_draw_dirty_mask & kSgPsTex) || (fixed_point_textures_hold(regs, g_prep.ps) && finite_float_textures_hold(regs, g_prep.ps)))) {
            const uint32_t dirty = g_draw_dirty_mask;
            uint32_t sx = g_prep.sx, sy = g_prep.sy, ex = g_prep.ex, ey = g_prep.ey;
            bool ok = true;
            if (dirty & kSgScissor) {
                uint32_t tl = regs[REGADDR::PA_SC_GENERIC_SCISSOR_TL], br = regs[REGADDR::PA_SC_GENERIC_SCISSOR_BR];
                sx = std::min<uint32_t>((uint32_t)lroundf((tl & 0x7FFF) * g_prep.k), g_prep.w);
                sy = std::min<uint32_t>((uint32_t)lroundf(((tl >> 16) & 0x7FFF) * g_prep.ky), g_prep.h);
                ex = std::min<uint32_t>((uint32_t)lroundf((br & 0x7FFF) * g_prep.k), g_prep.w);
                ey = std::min<uint32_t>((uint32_t)lroundf(((br >> 16) & 0x7FFF) * g_prep.ky), g_prep.h);
                if (ex <= sx || ey <= sy) { g_skip[SK_SCISSOR]++; return; }
            }
            if (dirty & kSgVsTex) {
                resolve_textures(regs, g_prep.vs, true, g_prep.colors, g_prep.depth, 0, g_prep.vtex);
                note_pass_reads(g_prep.vtex, VK_PIPELINE_STAGE_VERTEX_SHADER_BIT);
                prepare_sampled(g_prep.vtex, true);
                if (g_prep.vtex.ownTarget) g_prep.anyMesh = false;
            }
            if ((dirty & kSgPsTex) && !g_prep.pipe->noPs) {
                resolve_textures(regs, g_prep.ps, false, g_prep.colors, g_prep.depth, 0, g_prep.ptex);
                note_pass_reads(g_prep.ptex, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
                const bool depthRead = g_prep.depth && std::find(g_prep.ptex.sampled, g_prep.ptex.sampled + g_prep.ptex.count, &g_prep.depth->img) != g_prep.ptex.sampled + g_prep.ptex.count;
                if (depthRead != R.passDepthRead) ok = false;
                else prepare_sampled(g_prep.ptex, false, depthRead ? &g_prep.depth->img : nullptr);
                if (g_prep.ptex.ownTarget) g_prep.anyMesh = false;
            }
            if (ok && R.pass != VK_NULL_HANDLE && g_pass_serial == g_prep_key.pass &&
                R.surfaces.size() == g_prep_key.surfaces && write_seq() == g_prep_key.writeSeq) {
                g_prep.sx = sx; g_prep.sy = sy; g_prep.ex = ex; g_prep.ey = ey;
                g_prep_key.gen = g_draw_state_gen;
                g_draw_dirty_mask = 0;
                DrawIndices indices;
                if (!draw_indices(prim, count, indexType, indexAddr, indices)) { g_skip[SK_PRIM]++; return; }
                if (!g_check_draws) {
                    g_fast_draws++;
                    record_draw(regs, g_prep, prim, count, indexType, indexAddr, baseVertex, instances, indices);
                    return;
                }
                check.emplace();
            }
        }
    }
    if (!g_check_draws && regs == gx2::regs() && R.pass != VK_NULL_HANDLE &&
        !rp::enabled() && !g_cov_valid && !g_tv_page_target && !g_occlusion_asked && shadows() == 2 &&
        !pass_copy_hazard(R.passColor, R.passDepth) &&
        g_pass_cache.epoch == g_post_sh_epoch && g_pass_cache.surfaces == R.surfaces.size() &&
        g_pass_cache.setEpoch == g_set_cache_epoch && g_pass_cache.fast == fast_shaders()) {
        const uint64_t fbHash = current_fb_hash(regs);
        const uint32_t vsAddr = regs[mmSQ_PGM_START_VS], vsSize = regs[mmSQ_PGM_START_VS + 1];
        const uint32_t psAddr = regs[mmSQ_PGM_START_PS], psSize = regs[mmSQ_PGM_START_PS + 1];
        const uint32_t fsAddr = regs[mmSQ_PGM_START_FS], fsSize = regs[mmSQ_PGM_START_FS + 1];
        const uint32_t depthCtl = regs[REGADDR::DB_DEPTH_CONTROL], colorCtl = regs[REGADDR::CB_COLOR_CONTROL];
        const uint32_t tMask = regs[REGADDR::CB_TARGET_MASK], scMode = regs[REGADDR::PA_SU_SC_MODE_CNTL] & 0x7u;
        const uint32_t clipCtl = regs[REGADDR::PA_CL_CLIP_CNTL];
        const uint64_t vsDig = kd::stage_digest(true), psDig = kd::stage_digest(false);
        const uint32_t slotIdx = pass_prep_index(fbHash, vsAddr, psAddr, psDig, prim, depthCtl, scMode);
        PassPrepSlot& slot = g_pass_cache.slots[slotIdx];
        const Surface* szRef = slot.colors[0] ? slot.colors[0] : slot.depth;
        bool slotMatch = slot.epoch == g_post_sh_epoch && slot.fbHash == fbHash && slot.prim == prim &&
                         slot.vsAddr == vsAddr && slot.vsSize == vsSize && slot.psAddr == psAddr && slot.psSize == psSize &&
                         slot.depthControl == depthCtl && slot.colorControl == colorCtl && slot.targetMask == tMask &&
                         slot.scMode == scMode && slot.clipCntl == clipCtl &&
                         slot.vsDigest == vsDig && slot.psDigest == psDig &&
                         R.passDepth == slot.depth && (!slot.depth || R.passDepthSlice == slot.depthSlice) &&
                         szRef && szRef->img.width == slot.w && szRef->img.height == slot.h &&
                         memcmp(slot.blend, &regs[REGADDR::CB_BLEND0_CONTROL], sizeof slot.blend) == 0 &&
                         !(g_depth_copy.waits && slot.writesDepth && slot.depth == g_depth_copy.from);
        if (slotMatch) {
            for (int i = 0; i < 8; i++)
                if (R.passColor[i] != slot.colors[i] || (slot.colors[i] && R.passColorSlice[i] != slot.colorSlices[i])) {
                    slotMatch = false;
                    break;
                }
        }
        if (slotMatch && slot.checkedFrame != R.frame) slotMatch = false;
        if (slotMatch) {
            bool fsOk = false;
            if (slot.fsAddr == fsAddr && slot.fsSize == fsSize &&
                (!g_track_writes || !slot.fsByteSize || memw::unchanged_since(fsAddr << 8, slot.fsByteSize, slot.fsGen))) {
                fsOk = true;
                for (uint8_t k = 0; k < slot.strideCount; k++) {
                    if (((regs[mmSQ_VTX_ATTRIBUTE_BLOCK_START + slot.strideIdx[k] * 7 + 2] >> 11) & 0xFFFFu) != slot.strides[k]) {
                        fsOk = false;
                        break;
                    }
                }
            } else {
                uint64_t fsk = 0;
                fsOk = get_fetch_shader(regs, &fsk) == slot.fs;
            }
            if (fsOk && (!g_tv_page_target || (!units_reading(regs, slot.vs, true, g_tv_page_target->addr) && !units_reading(regs, slot.ps, false, g_tv_page_target->addr))) &&
                checked_uniforms_hold(slot.ps->dec, regs) &&
                fixed_point_textures_hold(regs, slot.ps) && finite_float_textures_hold(regs, slot.ps)) {
                uint32_t sx = slot.sx, sy = slot.sy, ex = slot.ex, ey = slot.ey;
                const uint32_t tl = regs[REGADDR::PA_SC_GENERIC_SCISSOR_TL], br = regs[REGADDR::PA_SC_GENERIC_SCISSOR_BR];
                if (tl != slot.tl || br != slot.br) {
                    sx = std::min<uint32_t>((uint32_t)lroundf((tl & 0x7FFF) * slot.k), slot.w);
                    sy = std::min<uint32_t>((uint32_t)lroundf(((tl >> 16) & 0x7FFF) * slot.ky), slot.h);
                    ex = std::min<uint32_t>((uint32_t)lroundf((br & 0x7FFF) * slot.k), slot.w);
                    ey = std::min<uint32_t>((uint32_t)lroundf(((br >> 16) & 0x7FFF) * slot.ky), slot.h);
                    if (ex <= sx || ey <= sy) { g_skip[SK_SCISSOR]++; return; }
                }
                const bool untestedNow = !sx && !sy && ex == slot.w && ey == slot.h && (!slot.depth || !(slot.pipeDepthControl & 3));
                bool ok = !(untestedNow && instances == 1 && count <= 4);
                const uint64_t wsBefore = write_seq();
                const uint64_t passNow = g_pass_serial;
                if (ok) {
                    g_prep.fs = slot.fs;
                    g_prep.vs = slot.vs;
                    g_prep.ps = slot.ps;
                    memcpy(g_prep.colors, slot.colors, sizeof g_prep.colors);
                    g_prep.depth = slot.depth;
                    g_prep.depthSlice = slot.depthSlice;
                    g_prep.w = slot.w; g_prep.h = slot.h;
                    g_prep.targetScale = slot.targetScale; g_prep.targetScaleY = slot.targetScaleY;
                    g_prep.k = slot.k; g_prep.ky = slot.ky;
                    g_prep.sx = sx; g_prep.sy = sy; g_prep.ex = ex; g_prep.ey = ey;
                    g_prep.pipe = slot.pipe;
                    g_prep.depthControl = slot.pipeDepthControl;
                    g_prep.anyMesh = slot.anyMesh;
                    g_prep.vtex.count = 0;
                    g_prep.ptex.count = 0;
                }
                if (ok && g_prep.vs->dec->resourceMapping.getTextureCount() > 0) {
                    resolve_textures(regs, g_prep.vs, true, g_prep.colors, g_prep.depth, 0, g_prep.vtex);
                    note_pass_reads(g_prep.vtex, VK_PIPELINE_STAGE_VERTEX_SHADER_BIT);
                    prepare_sampled(g_prep.vtex, true);
                    if (g_prep.vtex.ownTarget) ok = false;
                }
                if (ok && !g_prep.pipe->noPs && g_prep.ps->dec->resourceMapping.getTextureCount() > 0) {
                    resolve_textures(regs, g_prep.ps, false, g_prep.colors, g_prep.depth, 0, g_prep.ptex);
                    note_pass_reads(g_prep.ptex, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
                    const bool depthRead = g_prep.depth && std::find(g_prep.ptex.sampled, g_prep.ptex.sampled + g_prep.ptex.count, &g_prep.depth->img) != g_prep.ptex.sampled + g_prep.ptex.count;
                    if (depthRead != R.passDepthRead || g_prep.ptex.ownTarget) ok = false;
                    else prepare_sampled(g_prep.ptex, false, depthRead ? &g_prep.depth->img : nullptr);
                }
                if (ok && R.pass != VK_NULL_HANDLE && g_pass_serial == passNow &&
                    R.surfaces.size() == g_pass_cache.surfaces && write_seq() == wsBefore) {
                    if (slot.clearsKnownFinite) {
                        for (int i = 0; i < 8; i++)
                            if ((slot.clearsKnownFinite >> i) & 1) g_prep.colors[i]->knownFinite = false;
                    }
                    if (slot.writesColorMask) {
                        for (int i = 0; i < 8; i++)
                            if ((slot.writesColorMask >> i) & 1) g_prep.colors[i]->lastDrawFrame = R.frame;
                    }
                    if (slot.writesDepth && g_prep.depth) {
                        g_prep.depth->img.contents = 0;
                        g_prep.depth->lastDrawFrame = R.frame;
                    }
                    DrawIndices indices;
                    if (!draw_indices(prim, count, indexType, indexAddr, indices)) { g_skip[SK_PRIM]++; return; }
                    g_prep_key = {g_draw_state_gen, g_shader_state_gen, R.frame, write_seq(), R.surfaces.size(), g_pass_serial, g_keeps, prim, fsAddr, g_occlusion_asked, fast_shaders(), true};
                    g_draw_dirty_mask = 0;
                    g_fast_draws++;
                    record_draw(regs, g_prep, prim, count, indexType, indexAddr, baseVertex, instances, indices);
                    return;
                }
            }
        }
    }
    g_prep_key.valid = false;
    const bool prof = g_draw_prof;
    const uint64_t ts0 = prof ? dprof_ns() : 0;

    uint64_t fsKey = 0;
    LatteFetchShader* fs = get_fetch_shader(regs, &fsKey);
    if (!fs) {
        if (g_skip[SK_NO_FETCH]++ < 5) {
            uint32_t prog = regs[mmSQ_PGM_START_FS] << 8;
            LOG("[gfx] no fetch shader: FS=%08X size=%X words %08X %08X %08X %08X", prog, regs[mmSQ_PGM_START_FS + 1] << 3,
                prog ? ld32(prog) : 0, prog ? ld32(prog + 4) : 0, prog ? ld32(prog + 8) : 0, prog ? ld32(prog + 12) : 0);
        }
        return;
    }
    Shader* vs = get_shader(regs, true, fs, fsKey);
    Shader* ps = get_shader(regs, false, fs, fsKey, vs && shader_state(vs) != CS_FAILED ? vs : nullptr);
    if (ps && ps->dec && vs && shader_state(vs) != CS_FAILED && !inputs_hold(regs, vs, ps)) {
        if (!ps->anyInputs) {
            ps->anyInputs = get_shader_uncached(regs, false, fs, fsKey, ps_link(regs, vs), true);
            if (platform::detailed_log())
                LOG("[gfx] pixel shader %016llx is drawn without assumptions: %s", (unsigned long long)ps->key,
                    vs && vs->fromPack ? "vertex shader from a pack" : !fixed_point_textures_hold(regs, ps) ? "texture format" : !finite_float_textures_hold(regs, ps) ? "finite float texture" : "uniform value");
        }
        ps = ps->anyInputs;
    }
    if (!vs || !ps || shader_state(vs) == CS_FAILED || shader_state(ps) == CS_FAILED) { g_skip[SK_NO_SHADER]++; return; }
    rp::scene_over();
    if (ps->effect == game_effects::EDGE_SMOOTHING && game_effects::rewrites_own_picture(regs[mmCB_COLOR0_BASE], &regs[REGADDR::SQ_TEX_RESOURCE_WORD0_N_PS])) rp::scene_ends(color_target(regs, 0), depth_target(regs));
    if (effect_off(regs, ps->effect)) { g_skip[SK_EFFECT_OFF]++; return; }
    if (ps->effect == game_effects::DARK_CORNERS && !g_corners.redrawing && tall_picture()) {
        hold(g_corners, regs, prim, count, indexType, indexAddr, baseVertex, instances);
        return;
    }
    compile_deferred(vs);
    compile_deferred(ps);
    const uint64_t tt0 = prof ? dprof_ns() : 0;
    if (prof) g_dprof.slowSh += tt0 - ts0;
    if (g_tv_page_target && (units_reading(regs, vs, true, g_tv_page_target->addr) || units_reading(regs, ps, false, g_tv_page_target->addr))) draw_tv_page(g_tv_page_target->addr);

    if (!g_check_draws && regs == gx2::regs() && R.pass != VK_NULL_HANDLE &&
        !rp::enabled() && !g_cov_valid && !g_tv_page_target && !g_occlusion_asked && shadows() == 2 &&
        !pass_copy_hazard(R.passColor, R.passDepth) &&
        g_post_sh_cache.epoch == g_post_sh_epoch && g_post_sh_cache.surfaces == R.surfaces.size() &&
        g_post_sh_cache.setEpoch == g_set_cache_epoch && g_post_sh_cache.fast == fast_shaders()) {
        const uint64_t fbHash = current_fb_hash(regs);
        const uint32_t depthCtl = regs[REGADDR::DB_DEPTH_CONTROL], colorCtl = regs[REGADDR::CB_COLOR_CONTROL];
        const uint32_t tMask = regs[REGADDR::CB_TARGET_MASK], scMode = regs[REGADDR::PA_SU_SC_MODE_CNTL] & 0x7u;
        const uint32_t clipCtl = regs[REGADDR::PA_CL_CLIP_CNTL];
        PostShaderSlot& slot = g_post_sh_cache.slots[post_sh_index(fbHash, fs, vs, ps, prim, depthCtl, scMode, tMask, regs[REGADDR::CB_BLEND0_CONTROL])];
        bool keyMatch = slot.epoch == g_post_sh_epoch && slot.fbHash == fbHash && slot.fs == fs && slot.vs == vs && slot.ps == ps && slot.prim == prim &&
                        slot.depthControl == depthCtl && slot.colorControl == colorCtl && slot.targetMask == tMask &&
                        slot.scMode == scMode && slot.clipCntl == clipCtl &&
                        memcmp(slot.blend, &regs[REGADDR::CB_BLEND0_CONTROL], sizeof slot.blend) == 0 &&
                        !(g_depth_copy.waits && slot.writesDepth && slot.depth == g_depth_copy.from);
        const Surface* szRef = slot.colors[0] ? slot.colors[0] : slot.depth;
        bool targetsMatch = keyMatch && R.passDepth == slot.depth && (!slot.depth || R.passDepthSlice == slot.depthSlice) &&
                            szRef && szRef->img.width == slot.w && szRef->img.height == slot.h;
        if (targetsMatch) {
            for (int i = 0; i < 8; i++)
                if (R.passColor[i] != slot.colors[i] || (slot.colors[i] && R.passColorSlice[i] != slot.colorSlices[i])) {
                    targetsMatch = false;
                    break;
                }
        }
        if (prof && !keyMatch) g_dprof.psMissKey++;
        else if (prof && !targetsMatch) g_dprof.psMissTgt++;
        if (targetsMatch) {
            uint32_t sx = slot.sx, sy = slot.sy, ex = slot.ex, ey = slot.ey;
            const uint32_t tl = regs[REGADDR::PA_SC_GENERIC_SCISSOR_TL], br = regs[REGADDR::PA_SC_GENERIC_SCISSOR_BR];
            if (tl != slot.tl || br != slot.br) {
                sx = std::min<uint32_t>((uint32_t)lroundf((tl & 0x7FFF) * slot.k), slot.w);
                sy = std::min<uint32_t>((uint32_t)lroundf(((tl >> 16) & 0x7FFF) * slot.ky), slot.h);
                ex = std::min<uint32_t>((uint32_t)lroundf((br & 0x7FFF) * slot.k), slot.w);
                ey = std::min<uint32_t>((uint32_t)lroundf(((br >> 16) & 0x7FFF) * slot.ky), slot.h);
                if (ex <= sx || ey <= sy) { g_skip[SK_SCISSOR]++; return; }
            }
            const bool untestedNow = !sx && !sy && ex == slot.w && ey == slot.h && (!slot.depth || !(slot.pipeDepthControl & 3));
            bool ok = !(untestedNow && instances == 1 && count <= 4);
            const uint64_t wsBefore = write_seq();
            const uint64_t passNow = g_pass_serial;
            if (ok) {
                g_prep.fs = fs; g_prep.vs = vs; g_prep.ps = ps;
                memcpy(g_prep.colors, slot.colors, sizeof g_prep.colors);
                g_prep.depth = slot.depth; g_prep.depthSlice = slot.depthSlice;
                g_prep.w = slot.w; g_prep.h = slot.h;
                g_prep.targetScale = slot.targetScale; g_prep.targetScaleY = slot.targetScaleY;
                g_prep.k = slot.k; g_prep.ky = slot.ky;
                g_prep.sx = sx; g_prep.sy = sy; g_prep.ex = ex; g_prep.ey = ey;
                g_prep.pipe = slot.pipe; g_prep.depthControl = slot.pipeDepthControl;
                g_prep.anyMesh = slot.anyMesh;
                g_prep.vtex.count = 0; g_prep.ptex.count = 0;
            }
            if (ok && vs->dec->resourceMapping.getTextureCount() > 0) {
                resolve_textures(regs, vs, true, g_prep.colors, g_prep.depth, 0, g_prep.vtex);
                note_pass_reads(g_prep.vtex, VK_PIPELINE_STAGE_VERTEX_SHADER_BIT);
                prepare_sampled(g_prep.vtex, true);
                if (g_prep.vtex.ownTarget) ok = false;
            }
            if (ok && !g_prep.pipe->noPs && ps->dec->resourceMapping.getTextureCount() > 0) {
                resolve_textures(regs, ps, false, g_prep.colors, g_prep.depth, 0, g_prep.ptex);
                note_pass_reads(g_prep.ptex, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
                const bool depthRead = g_prep.depth && std::find(g_prep.ptex.sampled, g_prep.ptex.sampled + g_prep.ptex.count, &g_prep.depth->img) != g_prep.ptex.sampled + g_prep.ptex.count;
                if (depthRead != R.passDepthRead || g_prep.ptex.ownTarget) ok = false;
                else prepare_sampled(g_prep.ptex, false, depthRead ? &g_prep.depth->img : nullptr);
            }
            if (ok && R.pass != VK_NULL_HANDLE && g_pass_serial == passNow &&
                R.surfaces.size() == g_post_sh_cache.surfaces && write_seq() == wsBefore) {
                if (slot.clearsKnownFinite) {
                    for (int i = 0; i < 8; i++)
                        if ((slot.clearsKnownFinite >> i) & 1) g_prep.colors[i]->knownFinite = false;
                }
                if (slot.writesColorMask) {
                    for (int i = 0; i < 8; i++)
                        if ((slot.writesColorMask >> i) & 1) g_prep.colors[i]->lastDrawFrame = R.frame;
                }
                if (slot.writesDepth && g_prep.depth) {
                    g_prep.depth->img.contents = 0;
                    g_prep.depth->lastDrawFrame = R.frame;
                }
                DrawIndices indices;
                if (!draw_indices(prim, count, indexType, indexAddr, indices)) { g_skip[SK_PRIM]++; return; }
                if (g_pass_cache.epoch == g_post_sh_epoch && g_pass_cache.surfaces == R.surfaces.size() &&
                    g_pass_cache.setEpoch == g_set_cache_epoch && g_pass_cache.fast == fast_shaders()) {
                    const uint32_t vsAddr = regs[mmSQ_PGM_START_VS], psAddr = regs[mmSQ_PGM_START_PS], fsAddr = regs[mmSQ_PGM_START_FS];
                    const uint64_t vsDig = kd::stage_digest(true), psDig = kd::stage_digest(false);
                    PassPrepSlot& pp = g_pass_cache.slots[pass_prep_index(fbHash, vsAddr, psAddr, psDig, prim, depthCtl, scMode)];
                    pp.epoch = g_post_sh_epoch; pp.fbHash = fbHash; pp.checkedFrame = R.frame;
                    pp.prim = prim; pp.vsAddr = vsAddr; pp.vsSize = regs[mmSQ_PGM_START_VS + 1];
                    pp.psAddr = psAddr; pp.psSize = regs[mmSQ_PGM_START_PS + 1];
                    pp.fsAddr = fsAddr; pp.fsSize = regs[mmSQ_PGM_START_FS + 1];
                    const uint32_t ppFsProg = fsAddr << 8;
                    const bool ppFsOurs = ppFsProg && ld32(ppFsProg) == kFetchOurs;
                    pp.fsByteSize = ppFsProg ? (ppFsOurs ? 16u + ld32(ppFsProg + 4) * 16u : (pp.fsSize << 3)) : 0u;
                    pp.fsGen = memw::now();
                    pp.vsDigest = vsDig; pp.psDigest = psDig;
                    pp.depthControl = depthCtl; pp.colorControl = colorCtl; pp.targetMask = tMask;
                    pp.scMode = scMode; pp.clipCntl = clipCtl;
                    memcpy(pp.blend, slot.blend, sizeof pp.blend);
                    pp.strideCount = 0;
                    for (const auto& g : fs->bufferGroups) {
                        if (pp.strideCount < 16 && g.attributeBufferIndex < 16) {
                            pp.strideIdx[pp.strideCount] = (uint8_t)g.attributeBufferIndex;
                            pp.strides[pp.strideCount] = (uint16_t)((regs[mmSQ_VTX_ATTRIBUTE_BLOCK_START + g.attributeBufferIndex * 7 + 2] >> 11) & 0xFFFFu);
                            pp.strideCount++;
                        }
                    }
                    pp.tl = tl; pp.br = br; pp.clearsKnownFinite = slot.clearsKnownFinite;
                    pp.writesColorMask = slot.writesColorMask; pp.writesDepth = slot.writesDepth; pp.anyMesh = slot.anyMesh;
                    pp.fs = fs; pp.vs = vs; pp.ps = ps;
                    memcpy(pp.colors, slot.colors, sizeof pp.colors);
                    memcpy(pp.colorSlices, slot.colorSlices, sizeof pp.colorSlices);
                    pp.depth = slot.depth; pp.depthSlice = slot.depthSlice;
                    pp.w = slot.w; pp.h = slot.h; pp.sx = sx; pp.sy = sy; pp.ex = ex; pp.ey = ey;
                    pp.targetScale = slot.targetScale; pp.targetScaleY = slot.targetScaleY;
                    pp.k = slot.k; pp.ky = slot.ky; pp.pipe = slot.pipe; pp.pipeDepthControl = slot.pipeDepthControl;
                }
                g_prep_key = {g_draw_state_gen, g_shader_state_gen, R.frame, write_seq(), R.surfaces.size(), g_pass_serial, g_keeps, prim, regs[mmSQ_PGM_START_FS], g_occlusion_asked, fast_shaders(), true};
                g_draw_dirty_mask = 0;
                g_fast_draws++;
                if (prof) g_dprof.psHit++;
                record_draw(regs, g_prep, prim, count, indexType, indexAddr, baseVertex, instances, indices);
                return;
            } else if (prof) {
                g_dprof.psTexFail++;
            }
        }
    } else if (prof) {
        if (R.pass == VK_NULL_HANDLE) g_dprof.psNoPass++;
        else g_dprof.psCond++;
    }

    const LatteContextRegister& lcr = *(const LatteContextRegister*)regs;
    Surface* colors[8] = {};
    uint32_t colorSlices[8] = {}, depthSlice = 0;
    uint8_t mask = 0;
    Surface* depth = nullptr;
    const bool useTargetCache = !g_check_draws && regs == gx2::regs();
    if (useTargetCache && g_target_cache.valid && g_target_cache.targetGen == g_target_state_gen &&
        g_target_cache.frame == R.frame && g_target_cache.writeSeq == write_seq() &&
        g_target_cache.surfaces == R.surfaces.size() && g_target_cache.swapGen == g_image_swap_gen &&
        g_target_cache.psMask == ps->dec->pixelColorOutputMask) {
        mask = g_target_cache.mask;
        memcpy(colors, g_target_cache.colors, sizeof colors);
        memcpy(colorSlices, g_target_cache.colorSlices, sizeof colorSlices);
        depth = g_target_cache.depth;
        depthSlice = g_target_cache.depthSlice;
    } else {
        mask = LatteMRT::GetActiveColorBufferMask(ps->dec, lcr);
        for (int i = 0; i < 8; i++)
            if (mask & (1 << i)) colors[i] = color_target(regs, i, &colorSlices[i], false);
        depth = LatteMRT::GetActiveDepthBufferMask(lcr) ? depth_target(regs, &depthSlice) : nullptr;
        // attachments that can't be rendered to on this device (or images that aren't 2D) are dropped
        auto renderable = [](Surface* s) { return s->fmt.renderable && s->img.image && s->img.type == VK_IMAGE_TYPE_2D; };
        bool anyLinear = false;
        for (auto& c : colors) {
            if (c && !renderable(c)) c = nullptr;
            if (c && (c->tileMode == (uint32_t)Latte::E_HWTILEMODE::TM_LINEAR_GENERAL ||
                      c->tileMode == (uint32_t)Latte::E_HWTILEMODE::TM_LINEAR_ALIGNED))
                anyLinear = true;
        }
        if (depth && !renderable(depth)) depth = nullptr;
        if (useTargetCache && !anyLinear) {
            g_target_cache.targetGen = g_target_state_gen;
            g_target_cache.frame = R.frame;
            g_target_cache.writeSeq = write_seq();
            g_target_cache.surfaces = R.surfaces.size();
            g_target_cache.swapGen = g_image_swap_gen;
            g_target_cache.psMask = ps->dec->pixelColorOutputMask;
            g_target_cache.mask = mask;
            memcpy(g_target_cache.colors, colors, sizeof colors);
            memcpy(g_target_cache.colorSlices, colorSlices, sizeof colorSlices);
            g_target_cache.depth = depth;
            g_target_cache.depthSlice = depthSlice;
            g_target_cache.valid = true;
        }
    }
    if (shadows() < 2 && skip_shadow(regs, ps, colors[0])) { g_skip[SK_SHADOW]++; return; }
    uint32_t absentColors = 0;
    {
        if (R.pass && colors[0] && R.passColor[0] == colors[0] && R.passColorSlice[0] == colorSlices[0]) {
            bool ok = !depth || (R.passDepth == depth && R.passDepthSlice == depthSlice);
            uint32_t absent = 0;
            for (int i = 0; i < 8 && ok; i++) {
                if (colors[i]) ok = R.passColor[i] == colors[i] && R.passColorSlice[i] == colorSlices[i];
                else if (R.passColor[i]) {
                    absent |= 1u << i;
                    ok = R.passColor[i] != &g_cov && R.passColor[i]->addr;
                    // the draw samples the target it doesn't bind: it needs the pass ended (a copy or a barrier)
                    const uint32_t base = R.passColor[i]->addr >> 8;
                    for (uint32_t tb : {(uint32_t)REGADDR::SQ_TEX_RESOURCE_WORD0_N_PS, (uint32_t)REGADDR::SQ_TEX_RESOURCE_WORD0_N_VS})
                        for (int t = 0; t < 18 && ok; t++) ok = ((regs[tb + t * 7 + 2] ^ base) & ~7u) != 0;
                }
            }
            if (ok && absent) {
                for (int i = 0; i < 8; i++)
                    if ((absent >> i) & 1) { colors[i] = R.passColor[i]; colorSlices[i] = R.passColorSlice[i]; }
                absentColors = absent;
            }
        }
    }
    bool borrowedDepth = false;
    if (!depth && R.pass && R.passDepth) {
        bool same = false;
        for (int i = 0; i < 8; i++) {
            if (R.passColor[i] != colors[i] || (colors[i] && R.passColorSlice[i] != colorSlices[i])) { same = false; break; }
            same |= colors[i] != nullptr;
        }
        if (same) {
            const uint32_t base = R.passDepth->addr >> 8;
            for (uint32_t tb : {(uint32_t)REGADDR::SQ_TEX_RESOURCE_WORD0_N_PS, (uint32_t)REGADDR::SQ_TEX_RESOURCE_WORD0_N_VS})
                for (int t = 0; t < 18 && same; t++) same = ((regs[tb + t * 7 + 2] ^ base) & ~7u) != 0;
        }
        if (same) {
            depth = R.passDepth;
            depthSlice = R.passDepthSlice;
            borrowedDepth = true;
        }
    }
    // one framebuffer size (image size, which includes the resolution scale) for all attachments;
    // drop mismatching ones
    uint32_t w = 0, h = 0;
    float targetScale = 1.0f, targetScaleY = 1.0f;
    for (auto* c : colors)
        if (c) { w = c->img.width; h = c->img.height; targetScale = image_scale_x(c); targetScaleY = image_scale_y(c); break; }
    if (depth && w && (depth->img.width < w || depth->img.height < h)) { depth = nullptr; g_skip[SK_DROPPED_DEPTH]++; }
    if (!w && depth) { w = depth->img.width; h = depth->img.height; targetScale = image_scale_x(depth); targetScaleY = image_scale_y(depth); }
    for (auto& c : colors)
        if (c && (c->img.width != w || c->img.height != h)) { c = nullptr; g_skip[SK_DROPPED_COLOR]++; }
    if (!w) { g_skip[SK_NO_TARGET]++; return; }
    if (Surface* made[3]; rp::enabled() && moving::lit(colors, made)) rp::lit(made[0], made[1], made[2]);
    // a HUD draw into the TV picture: its coverage too (hud_coverage_begin)
    bool hudCov = false;
    uint32_t covSlot = 0;
    if (g_cov_frame == R.frame && g_cov_valid && g_cov_target && colors[0] == g_cov_target) {
        bool alone = true;
        for (int i = 1; i < 8 && !off_tv_drawn(); i++) alone = alone && !colors[i];
        if (alone && ps->mod && g_slow_pipelines.on() && unfinished(ps->mod)) {
            needed_now(ps->mod->ahead, ps->mod);
            wait_compiled(ps->mod->state);
        }
        CovModule cm = alone && ps->mod ? coverage_module(ps->mod) : CovModule{VK_NULL_HANDLE, 0};
        if (cm.module && !colors[cm.location] && g_cov.img.width == w && g_cov.img.height == h && colors[0]->fmt.kind == FormatInfo::FLOAT) {
            colors[cm.location] = &g_cov;
            colorSlices[cm.location] = 0;
            covSlot = cm.location;
            hudCov = true;
        } else {
            g_cov_valid = false;  // this frame's in-between one: the HUD found by comparing pictures
        }
    }

    uint32_t targetMask = regs[REGADDR::CB_TARGET_MASK];
    for (int i = 0; i < 8; i++)
        if ((absentColors >> i) & 1) targetMask &= ~(0xFu << (4 * i));
    auto writes_color = [&](int i) { return colors[i] && colors[i]->addr && ((targetMask >> (4 * i)) & 15); };
    const uint32_t depthControl = regs[REGADDR::DB_DEPTH_CONTROL];
    const bool writesDepth =
        depth && !borrowedDepth && depth->addr && ((depthControl & 4) || ((depthControl & 1) && depth->fmt.stencil));
    const bool hasColors = std::any_of(colors, colors + 8, [](const Surface* c) { return c != nullptr; });
    const bool noPs = !hasColors && depth != nullptr && !ps->discards && !ps->writesDepth && !hudCov;
    if (!module_usable(vs) || (!noPs && !module_usable(ps))) {
        g_draws_left_out++;
        g_skip[SK_COMPILING]++;
        return;
    }

    DrawIndices indices;
    if (!draw_indices(prim, count, indexType, indexAddr, indices)) { g_skip[SK_PRIM]++; return; }
    const VkPrimitiveTopology ptype = indices.type;
    const uint64_t indicesSerial = R.cmdSerial;

    LATTE_PA_SU_SC_MODE_CNTL pm;
    uint32_t pmr = regs[REGADDR::PA_SU_SC_MODE_CNTL];
    memcpy(&pm, &pmr, 4);
    bool cf = pm.get_CULL_FRONT(), cb = pm.get_CULL_BACK();
    if (cf && cb) { g_skip[SK_CULL]++; return; }

    // viewport and scissor (Vulkan's viewport transform is the hardware's: y = YOFFSET + YSCALE * ndc)
    // guest units -> image pixels: the resolution scale
    float k = targetScale, ky = targetScaleY;
    uint32_t tl = regs[REGADDR::PA_SC_GENERIC_SCISSOR_TL], br = regs[REGADDR::PA_SC_GENERIC_SCISSOR_BR];
    // rounded as the image sizes are (lroundf in create_surface_image): truncating left the last row or
    // column of a full-target scissor out where the scaled size rounds up (120x67 at 0.8x: 53.6 -> 53 of
    // 54 rows), and that row kept old contents (after a resolution change: the blue haze along the bottom)
    uint32_t sx = std::min<uint32_t>((uint32_t)lroundf((tl & 0x7FFF) * k), w), sy = std::min<uint32_t>((uint32_t)lroundf(((tl >> 16) & 0x7FFF) * ky), h);
    uint32_t ex = std::min<uint32_t>((uint32_t)lroundf((br & 0x7FFF) * k), w), ey = std::min<uint32_t>((uint32_t)lroundf(((br >> 16) & 0x7FFF) * ky), h);
    if (ex <= sx || ey <= sy) { g_skip[SK_SCISSOR]++; return; }

    // textures: uploads, layout changes and copies happen before the render pass begins
    // (resolved in place: the prepared state is only used once g_prep_key says so again)
    Prepared& P = g_prep;
    StageTextures& vtex = P.vtex;
    StageTextures& ptex = P.ptex;
    uint32_t replaced = 0;
    const bool untested = !hudCov && !sx && !sy && ex == w && ey == h && (!depth || borrowedDepth || !(depthControl & 3));
    const bool everywhere = instances == 1 && untested;
    const bool page = everywhere && prim == 4 && count == 6 && mask == 1 && colors[0] && shown_copy_waits(colors[0]) &&
                      replaced_targets(regs, 0, vs, ps, fs, indexType, indexAddr, baseVertex, colors, targetMask, w, h, k, ky, false) == 0x101;
    if (everywhere && !cf && !cb && ((prim == 0x13 || prim == 6) ? count == 4 : prim == 0x11 && (count == 3 || count == 4))) {
        const uint32_t coverKind = prim == 0x11 ? 1 : prim == 6 ? 2 : 0;
        replaced = replaced_targets(regs, coverKind, vs, ps, fs, indexType, indexAddr, baseVertex, colors, targetMask, w, h, k, ky);
    }
    uint32_t twinSlot = 0;
    if ((replaced & 1) && mask == 1 && ps->effect == game_effects::EDGE_SMOOTHING && g_twin.asked == &colors[0]->img && !scene_unseen() && ps->mod &&
        colors[0]->fmt.kind == FormatInfo::FLOAT && std::none_of(colors + 1, colors + 8, [](const Surface* c) { return c != nullptr; }))
        if (const CovModule m = coverage_module(ps->mod, true); m.module)
            if (Surface* const t = twin_target(colors[0])) {
                twinSlot = m.location;
                colors[twinSlot] = t;
                colorSlices[twinSlot] = 0;
                replaced |= 0x100u << twinSlot;
            }
    if (replaced == 0x101 && mask == 1 && !g_tv_page.redrawing && tv_page_unseen(colors[0])) {
        hold(g_tv_page, regs, prim, count, indexType, indexAddr, baseVertex, instances);
        g_tv_page_target = colors[0];
        record_tv_page_inputs(regs, vs, ps);
        return;
    }
    for (int i = 0; i < 8; i++) {
        if (!(mask >> i & 1) || !colors[i]) continue;
        if (g_tv_page_target) {
            if (colors[i]->addr == g_tv_page_target->addr) {
                if ((replaced >> (8 + i)) & 1) { g_tv_page_target = nullptr; g_tv_page_input_count = 0; }
                else draw_tv_page(colors[i]->addr);
            } else {
                draw_tv_page(colors[i]->addr);
            }
        }
        if (!(replaced >> (8 + i) & 1)) adopt_newer_alias(colors[i]);
    }
    if (g_tv_page_target && depth && !borrowedDepth && (regs[REGADDR::DB_DEPTH_CONTROL] & 4))
        draw_tv_page(depth->addr);
    if (const Surface* c = g_game_copy.second; replaced && c) g_copy_read_too = units_reading(regs, vs, true, c->addr) || units_reading(regs, ps, false, c->addr);
    const bool depthWritten = depth && !borrowedDepth && regs[REGADDR::DB_DEPTH_CONTROL] & 4;
    if (depth && depth == g_depth_copy.to) g_depth_copy.usedOtherwise = true;
    if (depthWritten && depth == g_depth_copy.from) make_depth_copy();
    FeedbackSwapScope unswap;
    if (page && take_copied_target(colors[0]->img, R.drc.img)) R.drc.viewed = VK_NULL_HANDLE;
    resolve_textures(regs, vs, true, colors, depth, replaced, vtex);
    if (!noPs) resolve_textures(regs, ps, false, colors, depth, replaced, ptex);
    else ptex.count = 0;
    note_pass_reads(vtex, VK_PIPELINE_STAGE_VERTEX_SHADER_BIT);
    if (!noPs) note_pass_reads(ptex, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    between::watch(regs, vs, ps, colors, depth, depth && !borrowedDepth ? regs[REGADDR::DB_DEPTH_CONTROL] : 0, ptex, fs, indexAddr, count);
    prepare_sampled(vtex, true);
    const bool depthRead = !noPs && depth && std::find(ptex.sampled, ptex.sampled + ptex.count, &depth->img) != ptex.sampled + ptex.count;
    if (!noPs) prepare_sampled(ptex, false, depthRead ? &depth->img : nullptr);

    PipelineState st;
    for (int i = 0; i < 8; i++)
        if (colors[i]) {
            st.pass.color[i] = (uint32_t)colors[i]->img.format;
            if (colors[i]->fmt.kind != FormatInfo::FLOAT) st.intTargets |= 1u << i;
        }
    if (depth) {
        st.pass.depth = (uint32_t)depth->img.format;
        st.pass.stencil = depth->fmt.stencil;
    }
    for (int i = 0; i < 8; i++) st.blend[i] = regs[REGADDR::CB_BLEND0_CONTROL + i];
    st.colorControl = regs[REGADDR::CB_COLOR_CONTROL];
    st.targetMask = regs[REGADDR::CB_TARGET_MASK];
    for (int i = 0; i < 8; i++)
        if ((absentColors >> i) & 1) st.targetMask &= ~(0xFu << (4 * i));  // (pass subset: kept, not written)
    st.topology = prim == 0x11 ? 0x11 : (uint32_t)ptype;
    st.cull = (cf ? 1 : 0) | (cb ? 2 : 0);
    st.frontCCW = pm.get_FRONT_FACE() == LATTE_PA_SU_SC_MODE_CNTL::E_FRONTFACE::CCW;
    st.depthControl = depth && !borrowedDepth ? regs[REGADDR::DB_DEPTH_CONTROL] : 0;
    if (!mask && g_occlusion_asked && rp::enabled()) st.depthControl &= ~4u;
    LATTE_PA_CL_CLIP_CNTL clipCntl;
    uint32_t clipRaw = regs[REGADDR::PA_CL_CLIP_CNTL];
    memcpy(&clipCntl, &clipRaw, 4);
    st.depthClamp = clipCntl.get_ZCLIP_FAR_DISABLE() ? 1 : 0;
    set_hud_cov_slot(st, twinSlot ? twinSlot | kTwinSlot : hudCov ? covSlot : 0);

    Pipeline* pipe = get_pipeline(regs, vs, ps, fs, fsKey, st);
    if (!pipe && twinSlot) {
        colors[twinSlot] = nullptr;
        replaced &= ~(0x100u << twinSlot);
        set_hud_cov_slot(st, 0);
        st.pass.color[std::exchange(twinSlot, 0)] = 0;
        pipe = get_pipeline(regs, vs, ps, fs, fsKey, st);
    }
    if (!pipe && hudCov) {  // its coverage variant is still compiling: drawn as usual, the frame generated the old way
        hudCov = false;
        g_cov_valid = false;
        colors[covSlot] = nullptr;
        set_hud_cov_slot(st, 0);
        st.pass.color[covSlot] = 0;
        pipe = get_pipeline(regs, vs, ps, fs, fsKey, st);
    }
    if (!pipe) {
        g_draws_left_out++;
        g_skip[SK_PIPE_COMPILING]++;
        return;
    }

    static const std::vector<std::pair<uint32_t, uint32_t>> skipTargets = [] {
        std::vector<std::pair<uint32_t, uint32_t>> v;
        const char* e = getenv("PAINTSPLASH_SKIP_TARGET");
        unsigned a, b;
        int n;
        while (e && sscanf(e, "%ux%u%n", &a, &b, &n) == 2) {
            v.push_back({a, b});
            e += n;
            if (*e != ',') break;
            e++;
        }
        return v;
    }();
    if (!skipTargets.empty()) {
        const Surface* t = colors[0] ? colors[0] : depth;
        for (auto& [sw, sh] : skipTargets)
            if (t && t->width == sw && t->height == sh) return;
    }
    static const std::vector<uint32_t> skipPS = [] {
        std::vector<uint32_t> v;
        for (const char* e = getenv("PAINTSPLASH_SKIP_PS"); e && *e;) {
            char* end;
            v.push_back((uint32_t)strtoul(e, &end, 16));
            if (*end != ',') break;
            e = end + 1;
        }
        return v;
    }();
    for (uint32_t a : skipPS)
        if ((regs[mmSQ_PGM_START_PS] << 8) == a) return;
    if (pad_left_out(colors[0])) {
        mark_gpu_written(colors[0]);
        return;
    }
    // a pipeline still being made may fail, and its draw is then left out; a pack's program may cover less
    const bool whole = pipe->status.load(std::memory_order_acquire) == CS_READY && !vs->fromPack && !ps->fromPack;
    if (whole)
        for (int i = 0; i < 8; i++)
            if ((replaced >> (8 + i)) & 1) before_write(colors[i]->img, true), first_use(colors[i]->img, true);
    const uint32_t anew = whole ? (replaced | replaced >> 8) & 0xFF : 0;
    if (!ensure_pass(colors, colorSlices, depth, depthSlice, w, h, st.pass, depthRead, depthWritten, anew)) { g_skip[SK_PASS]++; return; }
    {
        const uint32_t blendMask = (st.colorControl >> 8) & 0xFF;
        const bool logicOpOn = ((st.colorControl >> 16) & 0xFF) != 0xCC;
        for (int i = 0; i < 8; i++) {
            if (!colors[i] || !colors[i]->addr) continue;
            const uint32_t wm = (st.targetMask >> (4 * i)) & 0xF;
            if (!wm) continue;
            if (colors[i]->fmt.kind != FormatInfo::FLOAT) continue;
            bool safeBlend = !logicOpOn;
            if (safeBlend && (blendMask & (1u << i))) {
                LATTE_CB_BLENDN_CONTROL b;
                memcpy(&b, &st.blend[i], 4);
                const VkBlendOp cop = blend_op((uint32_t)b.get_COLOR_COMB_FCN());
                const VkBlendFactor cs = blend_factor((uint32_t)b.get_COLOR_SRCBLEND());
                const VkBlendFactor cd = blend_factor((uint32_t)b.get_COLOR_DSTBLEND());
                const bool cSafe = cop == VK_BLEND_OP_MIN || cop == VK_BLEND_OP_MAX ||
                                   (cop == VK_BLEND_OP_ADD && cs == VK_BLEND_FACTOR_ONE && cd == VK_BLEND_FACTOR_ZERO);
                bool aSafe = cSafe;
                if (b.get_SEPARATE_ALPHA_BLEND()) {
                    const VkBlendOp aop = blend_op((uint32_t)b.get_ALPHA_COMB_FCN());
                    const VkBlendFactor as = blend_factor((uint32_t)b.get_ALPHA_SRCBLEND());
                    const VkBlendFactor ad = blend_factor((uint32_t)b.get_ALPHA_DSTBLEND());
                    aSafe = aop == VK_BLEND_OP_MIN || aop == VK_BLEND_OP_MAX ||
                            (aop == VK_BLEND_OP_ADD && as == VK_BLEND_FACTOR_ONE && ad == VK_BLEND_FACTOR_ZERO);
                }
                safeBlend = cSafe && aSafe;
            }
            const bool outBounded = !ps->fromPack && !fast_shaders() && ((ps->dec->exportBoundedFP16 >> i) & 1);
            if (!safeBlend || !outBounded)
                colors[i]->knownFinite = false;
            else if (((anew >> i) & 1) && wm == 0xF)
                colors[i]->knownFinite = true;
        }
    }
    g_feedback_swaps.clear();
    for (const CopySwap& c : g_copy_swaps)
        if (c.unread.commands == R.cmdSerial) rec::drop_copy(c.unread.at);
    g_copy_swaps.clear();
    if (depth && (st.depthControl & 5)) depth->img.contents = 0;
    if (twinSlot) g_twin.of = &colors[0]->img, g_twin.asked = nullptr;
    P.fs = fs;
    P.vs = vs;
    P.ps = ps;
    memcpy(P.colors, colors, sizeof P.colors);
    P.depth = depth;
    P.depthSlice = depthSlice;
    P.w = w;
    P.h = h;
    P.targetScale = targetScale;
    P.targetScaleY = targetScaleY;
    P.k = k;
    P.ky = ky;
    P.sx = sx; P.sy = sy; P.ex = ex; P.ey = ey;
    P.pipe = pipe;
    P.depthControl = st.depthControl;
    P.anyMesh = !untested && ps->effect == game_effects::NONE && !vtex.ownTarget && !ptex.ownTarget && !between::looks_at_mesh(regs, depth);
    // state after ensure_pass: it may have begun the render pass and marked targets written
    g_prep_key = {g_draw_state_gen, g_shader_state_gen, R.frame, write_seq(), R.surfaces.size(), g_pass_serial, g_keeps, prim, regs[mmSQ_PGM_START_FS], g_occlusion_asked, fast_shaders(), true};
    g_draw_dirty_mask = 0;
    if (!g_check_draws && regs == gx2::regs() && R.pass != VK_NULL_HANDLE &&
        !rp::enabled() && !g_cov_valid && !pass_copy_hazard(colors, depth) &&
        (!untested || count > 4) && !hudCov && !twinSlot && !replaced && ps->effect == game_effects::NONE && !vtex.ownTarget && !ptex.ownTarget &&
        !vs->fromPack && !ps->fromPack && pipe->status.load(std::memory_order_acquire) == CS_READY) {
        if (g_post_sh_cache.epoch != g_post_sh_epoch || g_post_sh_cache.surfaces != R.surfaces.size() ||
            g_post_sh_cache.setEpoch != g_set_cache_epoch || g_post_sh_cache.fast != fast_shaders()) {
            g_post_sh_epoch++;
            g_post_sh_cache.epoch = g_post_sh_epoch;
            g_post_sh_cache.surfaces = R.surfaces.size();
            g_post_sh_cache.setEpoch = g_set_cache_epoch;
            g_post_sh_cache.fast = fast_shaders();
            g_pass_cache.epoch = g_post_sh_epoch;
            g_pass_cache.surfaces = R.surfaces.size();
            g_pass_cache.setEpoch = g_set_cache_epoch;
            g_pass_cache.fast = fast_shaders();
        }
        const uint64_t fbHash = current_fb_hash(regs);
        const uint32_t vsAddr = regs[mmSQ_PGM_START_VS], psAddr = regs[mmSQ_PGM_START_PS], fsAddr = regs[mmSQ_PGM_START_FS];
        const uint32_t depthCtl = regs[REGADDR::DB_DEPTH_CONTROL], scMode = regs[REGADDR::PA_SU_SC_MODE_CNTL] & 0x7u;
        const uint64_t vsDig = kd::stage_digest(true), psDig = kd::stage_digest(false);
        uint8_t ckf = 0, wcm = 0;
        for (int i = 0; i < 8; i++) {
            if (writes_color(i)) wcm |= (uint8_t)(1u << i);
            if (colors[i] && colors[i]->addr && ((st.targetMask >> (4 * i)) & 0xF) && colors[i]->fmt.kind == FormatInfo::FLOAT && !colors[i]->knownFinite)
                ckf |= (uint8_t)(1u << i);
        }
        PassPrepSlot& slot = g_pass_cache.slots[pass_prep_index(fbHash, vsAddr, psAddr, psDig, prim, depthCtl, scMode)];
        slot.epoch = g_post_sh_epoch;
        slot.fbHash = fbHash;
        slot.checkedFrame = R.frame;
        slot.prim = prim;
        slot.vsAddr = vsAddr; slot.vsSize = regs[mmSQ_PGM_START_VS + 1];
        slot.psAddr = psAddr; slot.psSize = regs[mmSQ_PGM_START_PS + 1];
        slot.fsAddr = fsAddr; slot.fsSize = regs[mmSQ_PGM_START_FS + 1];
        const uint32_t fsProg = fsAddr << 8;
        const bool fsOurs = fsProg && ld32(fsProg) == kFetchOurs;
        slot.fsByteSize = fsProg ? (fsOurs ? 16u + ld32(fsProg + 4) * 16u : (slot.fsSize << 3)) : 0u;
        slot.fsGen = memw::now();
        slot.vsDigest = vsDig;
        slot.psDigest = psDig;
        slot.depthControl = depthCtl;
        slot.colorControl = regs[REGADDR::CB_COLOR_CONTROL];
        slot.targetMask = regs[REGADDR::CB_TARGET_MASK];
        slot.scMode = scMode;
        slot.clipCntl = regs[REGADDR::PA_CL_CLIP_CNTL];
        memcpy(slot.blend, &regs[REGADDR::CB_BLEND0_CONTROL], sizeof slot.blend);
        slot.strideCount = 0;
        for (const auto& g : fs->bufferGroups) {
            if (slot.strideCount < 16 && g.attributeBufferIndex < 16) {
                slot.strideIdx[slot.strideCount] = (uint8_t)g.attributeBufferIndex;
                slot.strides[slot.strideCount] = (uint16_t)((regs[mmSQ_VTX_ATTRIBUTE_BLOCK_START + g.attributeBufferIndex * 7 + 2] >> 11) & 0xFFFFu);
                slot.strideCount++;
            }
        }
        slot.tl = tl;
        slot.br = br;
        slot.writesDepth = depth && (st.depthControl & 5);
        slot.clearsKnownFinite = ckf;
        slot.writesColorMask = wcm;
        slot.anyMesh = P.anyMesh;
        slot.fs = fs;
        slot.vs = vs;
        slot.ps = ps;
        memcpy(slot.colors, colors, sizeof slot.colors);
        memcpy(slot.colorSlices, colorSlices, sizeof slot.colorSlices);
        slot.depth = depth;
        slot.depthSlice = depthSlice;
        slot.w = w; slot.h = h;
        slot.sx = sx; slot.sy = sy; slot.ex = ex; slot.ey = ey;
        slot.targetScale = targetScale; slot.targetScaleY = targetScaleY;
        slot.k = k; slot.ky = ky;
        slot.pipe = pipe;
        slot.pipeDepthControl = st.depthControl;

        PostShaderSlot& psSlot = g_post_sh_cache.slots[post_sh_index(fbHash, fs, vs, ps, prim, depthCtl, scMode, regs[REGADDR::CB_TARGET_MASK], regs[REGADDR::CB_BLEND0_CONTROL])];
        psSlot.epoch = g_post_sh_epoch;
        psSlot.fbHash = fbHash;
        psSlot.fs = fs; psSlot.vs = vs; psSlot.ps = ps; psSlot.prim = prim;
        psSlot.depthControl = depthCtl;
        psSlot.colorControl = slot.colorControl;
        psSlot.targetMask = slot.targetMask;
        psSlot.scMode = scMode;
        psSlot.clipCntl = slot.clipCntl;
        memcpy(psSlot.blend, slot.blend, sizeof psSlot.blend);
        psSlot.tl = tl; psSlot.br = br;
        psSlot.clearsKnownFinite = ckf;
        psSlot.writesColorMask = wcm;
        psSlot.writesDepth = slot.writesDepth;
        psSlot.anyMesh = P.anyMesh;
        memcpy(psSlot.colors, colors, sizeof psSlot.colors);
        memcpy(psSlot.colorSlices, colorSlices, sizeof psSlot.colorSlices);
        psSlot.depth = depth; psSlot.depthSlice = depthSlice;
        psSlot.w = w; psSlot.h = h;
        psSlot.sx = sx; psSlot.sy = sy; psSlot.ex = ex; psSlot.ey = ey;
        psSlot.targetScale = targetScale; psSlot.targetScaleY = targetScaleY;
        psSlot.k = k; psSlot.ky = ky;
        psSlot.pipe = pipe;
        psSlot.pipeDepthControl = st.depthControl;
    }
    g_slow_draws++;
    if (check) check->finish(P, passBefore == g_pass_serial || between::looks_at_mesh(regs, depth));  // (a shortcut leaves out the notes for see-through things, which may end the pass)
    // a new command buffer since the indices were uploaded (render pass changes): upload them again
    if (indices.n && R.cmdSerial != indicesSerial) draw_indices(prim, count, indexType, indexAddr, indices);
    for (int i = 0; i < 8; i++)
        if (writes_color(i)) colors[i]->lastDrawFrame = R.frame;
    if (writesDepth) depth->lastDrawFrame = R.frame;
    if (prof) g_dprof.slowTgt += dprof_ns() - tt0;
    record_draw(regs, P, prim, count, indexType, indexAddr, baseVertex, instances, indices);
}

}  // namespace gfx
