#include <pthread.h>
#include <condition_variable>
#include <deque>
// GX2 core: command execution, display lists, context states, draws, clears,
// copies and presentation.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

#include "frame_log.h"
#include "gx2.h"
#include "gx2_cmd.h"
#include "../vk/shadow_blocks.h"
#include "gx2_regs.h"
#include "gx2_texture_regs.h"
#include "deep_thread.h"
#include "platform.h"
#include "runtime.h"
#include "../no_destroy.h"
#include "../drc_cards.h"
#include "../drc_fade.h"
#include "../cheats.h"
#include "../cut_top.h"
#include "../drc_shown.h"
#include "../drc_turn.h"
#include "../drc_screen.h"
#include "../level.h"
#include "../level_entry.h"
#include "../title_view.h"
#include "../fast_scene.h"
#include "../game_state.h"
#include "../release.h"
#include "../one_picture.h"
#include "../real60.h"
#include "../scene_camera.h"
#include "../savestate.h"
#include "../settings_button.h"
#include <unistd.h>
#include "mem_writes.h"
#include "register_blocks.h"
#include "thread_identity.h"
#include "vsync_pacing.h"

using namespace Latte;

#ifdef ENABLE_VULKAN
#include "../vk/vk_window.h"
namespace gfx::rp {  // 60 fps (generated), vk/reproj.cpp
bool enabled();
void note_camera(const scene_camera::View& v);
}  // namespace gfx::rp
#endif

static void wait_for_scan_buffer(uint32_t flips);

namespace gx2 {

// ---------------------------------------------------------------- register file and context states
static uint32 g_regs[kNumRegs];
static uint32* g_shadow = nullptr;  // register copy of the active GX2ContextState
static std::unordered_map<uint32, std::vector<uint32>> g_contexts;
static RegisterBlocks<kNumRegs> g_register_blocks;
static std::recursive_mutex g_exec_mutex;

uint32* regs() { return g_regs; }

static uint32 g_special_state[10];

uint32_t special_state(uint32_t id) { return id <= 9 ? g_special_state[id] : 0; }

// Register writes that can change how shaders are translated bump g_shader_state_gen; the
// renderer reuses its last shader lookup while it is unchanged. Uniforms, uniform/vertex buffer
// addresses and rewrites of an identical value don't count.
extern "C" { uint64_t g_shader_state_gen = 1; }
// any register change outside shader_irrelevant (the draw fast path in vk_draw.cpp: the shader
// filter leaves out texture addresses and the like, which a draw must resolve again)
extern "C" { uint64_t g_draw_state_gen = 1; }
extern "C" { uint32_t g_draw_dirty_mask = 0; }
extern "C" { uint64_t g_target_state_gen = 1; }
extern "C" { uint64_t g_fb_state_gen = 1; }
extern "C" { uint64_t g_dyn_state_gen = 1; }
extern "C" { uint64_t g_alu_const_gen[2] = {1, 1}; }

constexpr uint32_t kSgDynamic = 1u << 0;
constexpr uint32_t kSgPsTex   = 1u << 1;
constexpr uint32_t kSgVsTex   = 1u << 2;
constexpr uint32_t kSgScissor = 1u << 3;
constexpr uint32_t kSgOther   = 1u << 4;

static uint8_t g_reg_group[kNumRegs];
static uint8_t g_is_target_reg[kNumRegs];
static uint8_t g_is_fb_reg[kNumRegs];
static const bool g_reg_group_filled = [] {
    for (uint32 r = 0; r < kNumRegs; r++) g_reg_group[r] = kSgOther;
    auto mark = [](uint32 first, uint32 count, uint8_t g) {
        for (uint32 i = 0; i < count && first + i < kNumRegs; i++) g_reg_group[first + i] = g;
    };
    auto mark_target = [](uint32 first, uint32 count) {
        for (uint32 i = 0; i < count && first + i < kNumRegs; i++) g_is_target_reg[first + i] = 1;
    };
    auto mark_fb = [](uint32 first, uint32 count) {
        for (uint32 i = 0; i < count && first + i < kNumRegs; i++) {
            g_is_target_reg[first + i] = 1;
            g_is_fb_reg[first + i] = 1;
        }
    };
    mark(REGADDR::CB_BLEND_RED, 4, kSgDynamic);
    mark(REGADDR::DB_STENCILREFMASK, 2, kSgDynamic);
    mark(REGADDR::PA_SU_POLY_OFFSET_CLAMP, 5, kSgDynamic);
    mark(mmPA_SU_LINE_CNTL, 1, kSgDynamic);
    mark(REGADDR::SX_ALPHA_REF, 1, kSgDynamic);
    mark(REGADDR::PA_SU_POINT_SIZE, 1, kSgDynamic);
    mark(REGADDR::PA_CL_VPORT_XSCALE, 6, kSgDynamic);
    mark(REGADDR::PA_SC_GENERIC_SCISSOR_TL, 2, kSgScissor);
    mark(REGADDR::SQ_TEX_RESOURCE_WORD0_N_PS, 7 * 18, kSgPsTex);
    mark(REGADDR::SQ_TEX_SAMPLER_WORD0_0 + SAMPLER_BASE_INDEX_PIXEL * 3, 3 * 18, kSgPsTex);
    mark(REGADDR::TD_PS_SAMPLER0_BORDER_RED, 4 * 18, kSgPsTex);
    mark(REGADDR::SQ_TEX_RESOURCE_WORD0_N_VS, 7 * 18, kSgVsTex);
    mark(REGADDR::SQ_TEX_SAMPLER_WORD0_0 + SAMPLER_BASE_INDEX_VERTEX * 3, 3 * 18, kSgVsTex);
    mark(REGADDR::TD_VS_SAMPLER0_BORDER_RED, 4 * 18, kSgVsTex);
    mark_target(REGADDR::CB_COLOR_CONTROL, 1);
    mark_target(REGADDR::CB_TARGET_MASK, 1);
    mark_target(REGADDR::DB_DEPTH_CONTROL, 1);
    mark_target(REGADDR::PA_SC_GENERIC_SCISSOR_BR, 1);
    mark_fb(mmCB_COLOR0_BASE, 8);
    mark_fb(mmCB_COLOR0_SIZE, 8);
    mark_fb(mmCB_COLOR0_VIEW, 8);
    mark_fb(mmCB_COLOR0_INFO, 8);
    mark_fb(mmCB_COLOR0_TILE, 8);
    mark_fb(mmCB_COLOR0_FRAG, 8);
    mark_fb(mmDB_DEPTH_SIZE, 1);
    mark_fb(mmDB_DEPTH_VIEW, 1);
    mark_fb(mmDB_DEPTH_BASE, 1);
    mark_fb(mmDB_DEPTH_INFO, 1);
    mark_fb(mmDB_HTILE_DATA_BASE, 1);
    mark_fb(kDepthSlicesReg, 1);
    return true;
}();

static bool shader_irrelevant(uint32 reg) {
    if (reg == mmSQ_PGM_START_FS) return true;  // the draw fast path compares it itself
    if (reg >= mmSQ_ALU_CONSTANT0_0 && reg < mmSQ_ALU_CONSTANT0_0 + 0x1000) return true;
    for (uint32 base : {(uint32)mmSQ_VTX_UNIFORM_BLOCK_START, (uint32)mmSQ_PS_UNIFORM_BLOCK_START, (uint32)mmSQ_GS_UNIFORM_BLOCK_START})
        if (reg >= base && reg < base + 7 * 16) return true;
    if (reg >= mmSQ_VTX_ATTRIBUTE_BLOCK_START && reg < mmSQ_VTX_ATTRIBUTE_BLOCK_START + 7 * 16) {
        uint32 w = (reg - mmSQ_VTX_ATTRIBUTE_BLOCK_START) % 7;
        return w != 2;  // word 2 holds the stride
    }
    return false;
}

// The renderer may name exactly the register changes that alter its shader key (vk_draw.cpp);
// without a filter every register outside shader_irrelevant counts.
extern "C" { bool (*g_shader_reg_filter)(uint32 reg, uint32 oldv, uint32 newv) = nullptr; }
// ... and which registers it needs to look at (by register: kShaderRegNever, kShaderRegAlways, or
// kShaderRegCheck = ask the filter); null: ask the filter for every register
extern "C" { const uint8_t* g_shader_reg_kind = nullptr; }
// ... and is told after a register command changed any of those (first, count: the command's range;
// g_regs holds the new values), so it can keep its own summary of them up to date
extern "C" { void (*g_shader_regs_changed)(uint32 first, uint32 n) = nullptr; }
// bumped when registers change other than through register commands (a context loaded, a save
// state): the renderer's summary is to be rebuilt
extern "C" { uint64_t g_shader_bulk_gen = 1; }
// shader_irrelevant by register (looked up per changed register instead of the range checks)
static uint8_t g_irrelevant[kNumRegs];
static const bool g_irrelevant_filled = [] {
    for (uint32 r = 0; r < kNumRegs; r++) g_irrelevant[r] = shader_irrelevant(r);
    return true;
}();

static const bool g_gen_stats = getenv("PAINTSPLASH_GEN_STATS") != nullptr;
static uint64_t g_gen_ctx = 0, g_gen_ctx_calls = 0, g_gen_regs = 0;
static std::unordered_map<uint32, uint64_t> g_gen_by_reg;

// register writes: copies of a few words mostly (display lists set registers in groups of 1-6), so
// short ones copy inline instead of calling memcpy
__attribute__((always_inline)) static inline void copy_words(uint32* d, const uint32* v, uint32 n) {
    if (n > 8) {
        memcpy(d, v, n * 4);
        return;
    }
    switch (n) {  // (a loop would become a memcpy call again)
    case 8: d[7] = v[7]; [[fallthrough]];
    case 7: d[6] = v[6]; [[fallthrough]];
    case 6: d[5] = v[5]; [[fallthrough]];
    case 5: d[4] = v[4]; [[fallthrough]];
    case 4: d[3] = v[3]; [[fallthrough]];
    case 3: d[2] = v[2]; [[fallthrough]];
    case 2: d[1] = v[1]; [[fallthrough]];
    case 1: d[0] = v[0]; [[fallthrough]];
    default: break;
    }
}
// (file scope: no guard check on every call, as a function-local static has)
static const bool g_coarse_gen = getenv("PAINTSPLASH_COARSE_SHADER_GEN") != nullptr;
static bool shader_relevant(uint32 r, uint32 oldv, uint32 newv) {
    if (!g_shader_reg_filter || g_coarse_gen) return true;
    const uint8_t* kind = g_shader_reg_kind;
    if (kind) return kind[r] == kShaderRegAlways || (kind[r] == kShaderRegCheck && g_shader_reg_filter(r, oldv, newv));
    return g_shader_reg_filter(r, oldv, newv);
}
// a write that changes a register (from word i on): which generations it bumps, then the copy
__attribute__((noinline)) static void apply_changed(uint32 first, const uint32* v, uint32 n, uint32 i) {
    uint32_t dirty = 0;
    bool shader = false, target = false, fb = false;
    for (; i < n; i++) {
        const uint32 r = first + i;
        if (g_regs[r] == v[i] || g_irrelevant[r]) continue;
        dirty |= g_reg_group[r];
        target |= g_is_target_reg[r] != 0;
        fb |= g_is_fb_reg[r] != 0;
        if (shader) continue;
        bool relevant = shader_relevant(r, g_regs[r], v[i]);
        if (relevant) {
            shader = true;
            if (g_gen_stats) {
                g_gen_regs++;
                g_gen_by_reg[first + i]++;
            }
        }
    }
    if (shader) g_shader_state_gen++;
    if (target) g_target_state_gen++;
    if (fb) g_fb_state_gen++;
    if (first + n > mmSQ_ALU_CONSTANT0_0 && first < mmSQ_ALU_CONSTANT0_0 + 0x1000) {
        g_alu_const_gen[0]++;
        g_alu_const_gen[1]++;
    }
    if (dirty & kSgDynamic) g_dyn_state_gen++;
    if (dirty & ~kSgDynamic) {
        g_draw_state_gen++;
        g_draw_dirty_mask |= (dirty & ~kSgDynamic);
    }
    copy_words(&g_regs[first], v, n);
    if (shader && g_shader_regs_changed) g_shader_regs_changed(first, n);
}

static uint64_t g_rs_calls, g_rs_words, g_rs_alu, g_rs_unchanged, g_rs_adjacent, g_rs_small[5], g_rs_prev_end;
static void reg_stats(uint32 first, uint32 n, bool alu, bool unchanged) {
    g_rs_calls++;
    g_rs_words += n;
    g_rs_alu += alu;
    g_rs_unchanged += unchanged;
    g_rs_adjacent += first == g_rs_prev_end;
    g_rs_prev_end = first + n;
    g_rs_small[n <= 1 ? 0 : n <= 2 ? 1 : n <= 4 ? 2 : n <= 8 ? 3 : 4]++;
}

static const uint32* g_loaded_context = nullptr;
static void flush_shadow() {
    if (g_shadow && g_shadow == g_loaded_context) memcpy(g_shadow, g_regs, kNumRegs * sizeof(uint32));
}

__attribute__((always_inline)) static inline void apply_regs_now(uint32 first, const uint32* v, uint32 n) {
    if (first > kNumRegs || n > kNumRegs - first) return;
    g_register_blocks.touch(first, n);
    if (first >= mmSQ_ALU_CONSTANT0_0 && first + n <= mmSQ_ALU_CONSTANT0_0 + 0x1000) {
        if (g_gen_stats) reg_stats(first, n, true, false);
        if (first < mmSQ_ALU_CONSTANT0_0 + 0x400) g_alu_const_gen[1]++;
        if (first + n > mmSQ_ALU_CONSTANT0_0 + 0x400) g_alu_const_gen[0]++;
        copy_words(&g_regs[first], v, n);
        if (g_shadow && g_shadow != g_loaded_context) copy_words(&g_shadow[first], v, n);
        return;
    }
    if ((first >= mmSQ_VTX_UNIFORM_BLOCK_START && first + n <= mmSQ_VTX_UNIFORM_BLOCK_START + 112) ||
        (first >= mmSQ_PS_UNIFORM_BLOCK_START && first + n <= mmSQ_PS_UNIFORM_BLOCK_START + 112) ||
        (first >= mmSQ_GS_UNIFORM_BLOCK_START && first + n <= mmSQ_GS_UNIFORM_BLOCK_START + 112)) {
        if (g_gen_stats) reg_stats(first, n, false, false);
        copy_words(&g_regs[first], v, n);
        if (g_shadow && g_shadow != g_loaded_context) copy_words(&g_shadow[first], v, n);
        return;
    }
    if ((n == 3 || n == 7) && first >= mmSQ_VTX_ATTRIBUTE_BLOCK_START && first + n <= mmSQ_VTX_ATTRIBUTE_BLOCK_START + 112 &&
        (first - mmSQ_VTX_ATTRIBUTE_BLOCK_START) % 7 == 0 && g_regs[first + 2] == v[2]) {
        if (g_gen_stats) reg_stats(first, n, false, false);
        copy_words(&g_regs[first], v, n);
        if (g_shadow && g_shadow != g_loaded_context) copy_words(&g_shadow[first], v, n);
        return;
    }
    uint32* r = &g_regs[first];
    if (n == 1 && r[0] == v[0]) {
        if (g_gen_stats) reg_stats(first, 1, false, true);
        if (g_shadow && g_shadow != g_loaded_context) g_shadow[first] = v[0];
        return;
    }
    uint32 i = 0;
    while (i < n && r[i] == v[i]) i++;
    if (g_gen_stats) reg_stats(first, n, false, i == n);
    if (i < n) apply_changed(first, v, n, i);
    if (g_shadow && g_shadow != g_loaded_context) copy_words(&g_shadow[first], v, n);
}

__attribute__((always_inline)) static inline void apply_regs(uint32 first, const uint32* v, uint32 n) {
    apply_regs_now(first, v, n);
}

// ---------------------------------------------------------------- display list recording
// Display lists being recorded, one slot per recording thread, found by the thread pointer. A
// thread_local here cost a dynamic TLS lookup per command (in a dlopened library every access goes
// through the TLS resolver): the WorkerMgr worker records nearly all the time, so every emit on
// every thread paid it (~4% of the worker on a Helio G85). A slot is only written by its owner.
// The owners sit apart from the positions: every emit on every thread scans the owners, while the
// recording thread writes its position per command (in one cache line, the line kept moving between
// the cores: ~2% of the worker on a Helio G85).
struct alignas(64) Recording {
    uint32 start = 0, pos = 0, end = 0;
    uint32 dropped = 0;
};
constexpr int kMaxRecorders = 64;
alignas(64) static std::atomic<uintptr_t> g_rec_owner[kMaxRecorders];
static Recording g_recs[kMaxRecorders];
alignas(64) static std::atomic<int> g_recording{0};  // slots in use
static std::atomic<int> g_rec_slots{0};  // slots ever claimed (the scan's end)
static inline uintptr_t self_id() { return thread_identity(); }
static inline Recording* find_rec(uintptr_t id) {
    for (int i = 0, n = g_rec_slots.load(std::memory_order_relaxed); i < n; i++)
        if (g_rec_owner[i].load(std::memory_order_relaxed) == id) return &g_recs[i];
    return nullptr;
}
static inline Recording* recording() {
    if (!g_recording.load(std::memory_order_relaxed)) return nullptr;
    return find_rec(self_id());
}
static Recording* claim_rec() {
    uintptr_t id = self_id();
    if (Recording* r = find_rec(id)) return r;
    for (int i = 0; i < kMaxRecorders; i++) {
        uintptr_t z = 0;
        if (g_rec_owner[i].compare_exchange_strong(z, id)) {
            int n = g_rec_slots.load();
            while (n < i + 1 && !g_rec_slots.compare_exchange_weak(n, i + 1)) {}
            g_recording++;
            return &g_recs[i];
        }
    }
    LOG("[gx2] too many threads recording display lists");
    return nullptr;
}
static void release_rec(Recording* r) {
    *r = Recording{};
    g_rec_owner[r - g_recs].store(0);
    g_recording--;
}
static void record_overflow(Recording* rec, uint32 bytes) {
    if (!rec->dropped) {
        static std::atomic<unsigned> full{0};
        if (full.fetch_add(1) < 8) LOG("[gx2] display list at %08X (%u bytes) is full; its further commands are dropped", rec->start, rec->end - rec->start);
    }
    rec->dropped += bytes;
}

static void execute_one(Op op, const uint32* p, uint32 n);

static const bool g_render_thread = getenv("PAINTSPLASH_NO_RENDER_THREAD") == nullptr;
static NoDestroy<std::mutex> g_q_mutex_store;
static std::mutex& g_q_mutex = g_q_mutex_store.value;
static NoDestroy<std::condition_variable> g_q_cv_store, g_q_done_cv_store;
static std::condition_variable& g_q_cv = g_q_cv_store.value;
static std::condition_variable& g_q_done_cv = g_q_done_cv_store.value;
static NoDestroy<std::vector<uint32>> g_q_pending_store, g_q_work_store;
static std::vector<uint32>& g_q_pending = g_q_pending_store.value;
static std::vector<uint32>& g_q_work = g_q_work_store.value;
static bool g_q_waiting = false;
static std::atomic<bool> g_q_waiting_atomic{false};
static std::atomic<bool> g_render_started{false};
static uint64_t g_fence_issued = 0, g_fence_done = 0;
static bool g_gx2_prof = false;

static void render_thread_main() {
    g_gx2_prof = getenv("PAINTSPLASH_DRAW_PROF") != nullptr;
    platform::set_thread_name("GX2 render");
    platform::set_critical_priority();
    platform::prefer_big_cores();
    for (;;) {
        {
            std::unique_lock<std::mutex> lk(g_q_mutex);
            g_q_waiting = true;
            g_q_waiting_atomic.store(true, std::memory_order_release);
            const frame_log::Timed timed(frame_log::g_commands);
            g_q_cv.wait(lk, [] { return !g_q_pending.empty(); });
            g_q_waiting = false;
            g_q_waiting_atomic.store(false, std::memory_order_relaxed);
            g_q_work.swap(g_q_pending);
        }
        {
            std::lock_guard<std::recursive_mutex> lk(g_exec_mutex);
            execute(g_q_work.data(), (uint32)g_q_work.size());
        }
        g_q_work.clear();
    }
}

static bool g_pending_reads = true;
static uint32 g_pending_ops = 0;
static bool reads_guest(Op op) {
    switch (op) {
    case OP_NOP: case OP_SET_REGS: case OP_COPY_TO_SCAN: case OP_SET_CONTEXT: case OP_FLUSH:
    case OP_DRAW_DONE: case OP_SWAP: case OP_SETUP_CONTEXT: case OP_FENCE: case OP_WARM: case OP_VTX_SEMANTICS: case OP_TITLE_SHOW: case OP_TITLE_PICTURE: case OP_TITLE_SHAPE: case OP_DRC_BLACK:
    case OP_FRAMEGEN_CAMERA: case OP_SHOW_AGAIN: case OP_SHOW_PAGE: case OP_LEAVE: case OP_COME_BACK: case OP_SHADOW_BLOCKS:
    case OP_INVALIDATE:
        return false;
    default:
        return true;
    }
}

static void ensure_render_thread() {
    if (g_render_started.load(std::memory_order_acquire)) return;
    static std::once_flag once;
    std::call_once(once, [] {
        pthread_detach(platform::deep_thread(render_thread_main));
        g_render_started.store(true, std::memory_order_release);
    });
}

struct Gx2Batch;
static NoDestroy<std::mutex> g_batches_mu_store;
static std::mutex& g_batches_mu = g_batches_mu_store.value;
static NoDestroy<std::vector<Gx2Batch*>> g_batches_store;
static std::vector<Gx2Batch*>& g_batches = g_batches_store.value;
static std::atomic<uint32_t> g_batch_threads{0};
static std::atomic<Gx2Batch*> g_batch_owner{nullptr};

struct Gx2Batch {
    static constexpr uint32 kCap = 256;
    std::atomic_flag lock = ATOMIC_FLAG_INIT;
    uint32 words[kCap];
    uint32 count = 0;
    bool hasReads = false;
    uint32 opsMask = 0;
    bool registered = false;

    void lock_batch() {
        while (lock.test_and_set(std::memory_order_acquire)) {}
    }

    void unlock_batch() {
        lock.clear(std::memory_order_release);
    }

    void ensure_registered() {
        if (registered) return;
        std::lock_guard<std::mutex> lk(g_batches_mu);
        g_batches.push_back(this);
        g_batch_threads.fetch_add(1, std::memory_order_release);
        registered = true;
    }

    void flush_locked(bool wake) {
        lock_batch();
        if (!count) {
            unlock_batch();
            return;
        }
        if (hasReads) {
            g_pending_reads = true;
            g_pending_ops |= opsMask;
        }
        const size_t at = g_q_pending.size();
        g_q_pending.resize(at + count);
        memcpy(g_q_pending.data() + at, words, count * 4);
        count = 0;
        hasReads = false;
        opsMask = 0;
        unlock_batch();
        if (wake && g_q_waiting) g_q_cv.notify_one();
    }

    void flush(bool wake = true) {
        std::lock_guard<std::mutex> lk(g_q_mutex);
        flush_locked(wake);
    }

    ~Gx2Batch() {
        Gx2Batch* expected = this;
        g_batch_owner.compare_exchange_strong(expected, nullptr, std::memory_order_acq_rel);
        std::lock_guard<std::mutex> blk(g_batches_mu);
        {
            std::lock_guard<std::mutex> qlk(g_q_mutex);
            flush_locked(true);
        }
        if (registered) {
            auto it = std::find(g_batches.begin(), g_batches.end(), this);
            if (it != g_batches.end()) {
                g_batches.erase(it);
                g_batch_threads.fetch_sub(1, std::memory_order_release);
            }
        }
    }
};

static thread_local Gx2Batch t_gx2_batch;

static void flush_all_batches() {
    std::lock_guard<std::mutex> blk(g_batches_mu);
    std::lock_guard<std::mutex> qlk(g_q_mutex);
    for (Gx2Batch* b : g_batches) b->flush_locked(false);
    if (g_q_waiting && !g_q_pending.empty()) g_q_cv.notify_one();
}

static inline bool batchable_op(Op op) {
    return op == OP_SET_REGS || op == OP_VTX_SEMANTICS || op == OP_SET_CONTEXT;
}

static void enqueue2(Op op, bool hasHead, uint32 head, const uint32* payload, uint32 n) {
    ensure_render_thread();
    const uint32 total = n + (hasHead ? 1 : 0);
    const uint32 need = 1 + total;
    Gx2Batch& b = t_gx2_batch;
    Gx2Batch* owner = g_batch_owner.load(std::memory_order_acquire);
    if (!owner) {
        if (g_batch_owner.compare_exchange_strong(owner, &b, std::memory_order_acq_rel)) owner = &b;
    }
    if (batchable_op(op) && need <= Gx2Batch::kCap && owner == &b && g_batch_threads.load(std::memory_order_acquire) <= 1) {
        b.ensure_registered();
        if (g_batch_threads.load(std::memory_order_acquire) <= 1) {
            b.lock_batch();
            if (b.count + need > Gx2Batch::kCap) {
                b.unlock_batch();
                b.flush(true);
                b.lock_batch();
            }
            uint32* w = b.words + b.count;
            *w++ = op | (total << 8);
            if (hasHead) *w++ = head;
            copy_words(w, payload, n);
            b.count += need;
            if (reads_guest(op)) {
                b.hasReads = true;
                b.opsMask |= 1u << (op & 31);
            }
            const bool wakeFlush = g_q_waiting_atomic.load(std::memory_order_relaxed) && (op != OP_SET_REGS || b.count >= 64);
            b.unlock_batch();
            if (wakeFlush) b.flush(true);
            return;
        }
    }
    const bool flushAll = owner != &b || g_batch_threads.load(std::memory_order_acquire) > 1;
    std::unique_lock<std::mutex> blk(g_batches_mu, std::defer_lock);
    if (flushAll) blk.lock();
    std::lock_guard<std::mutex> lk(g_q_mutex);
    if (flushAll) {
        for (Gx2Batch* other : g_batches) other->flush_locked(false);
    } else {
        b.flush_locked(false);
    }
    if (reads_guest(op)) {
        g_pending_reads = true;
        g_pending_ops |= 1u << (op & 31);
    }
    size_t at = g_q_pending.size();
    g_q_pending.resize(at + need);
    uint32* w = g_q_pending.data() + at;
    *w++ = op | (total << 8);
    if (hasHead) *w++ = head;
    copy_words(w, payload, n);
    if (g_q_waiting && (op != OP_SET_REGS || g_q_pending.size() >= 64)) g_q_cv.notify_one();
}
static void enqueue(Op op, const uint32* payload, uint32 n) { enqueue2(op, false, 0, payload, n); }

static void render_sync() {
    if (!g_render_thread) return;
    if (g_batch_owner.load(std::memory_order_acquire) != &t_gx2_batch || g_batch_threads.load(std::memory_order_acquire) > 1)
        flush_all_batches();
    else
        t_gx2_batch.flush(false);
    uint64_t id;
    {
        std::lock_guard<std::mutex> lk(g_q_mutex);
        id = ++g_fence_issued;
        g_pending_reads = false;
    }
    uint32 w = (uint32)id;
    enqueue(OP_FENCE, &w, 1);
    std::unique_lock<std::mutex> lk(g_q_mutex);
    g_q_done_cv.wait(lk, [&] { return g_fence_done >= id; });
}

// one command made of a head word (if hasHead) and a payload: written straight into the display
// list being recorded, or queued (no staging copy, set_regs)
__attribute__((noinline)) static void emit2_unrecorded(Op op, bool hasHead, uint32 head, const uint32* payload, uint32 n) {
    uint32 total = n + (hasHead ? 1 : 0);
    if (g_render_thread) {
        enqueue2(op, hasHead, head, payload, n);
        return;
    }
    std::lock_guard<std::recursive_mutex> lk(g_exec_mutex);
    if (!hasHead) {
        execute_one(op, payload, n);
        return;
    }
    std::vector<uint32> buf(total);
    buf[0] = head;
    memcpy(&buf[1], payload, n * 4);
    execute_one(op, buf.data(), total);
}
static inline void emit2(Op op, bool hasHead, uint32 head, const uint32* payload, uint32 n) {
    uint32 total = n + (hasHead ? 1 : 0);
    Recording* r = recording();
    if (!r) {
        emit2_unrecorded(op, hasHead, head, payload, n);
        return;
    }
    uint32 bytes = 4 * (total + 1);
    if (r->pos + bytes > r->end) [[unlikely]] {
        record_overflow(r, bytes);
        return;
    }
    uint32* w = (uint32*)mem::ptr(r->pos);
    r->pos += bytes;
    *w++ = op | (total << 8);
    if (hasHead) *w++ = head;
    copy_words(w, payload, n);
}

void emit(Op op, const uint32* payload, uint32 n) { emit2(op, false, 0, payload, n); }
void emit_now(Op op, const uint32_t* payload, uint32_t n) { emit2_unrecorded(op, false, 0, payload, n); }

// host-only commands never go into display lists
static void emit_host(Op op, const void* payload, uint32 n) {
    if (g_render_thread) {
        enqueue(op, (const uint32*)payload, n);
        return;
    }
    std::lock_guard<std::recursive_mutex> lk(g_exec_mutex);
    execute_one(op, (const uint32*)payload, n);
}
static void emit_host(Op op, std::initializer_list<uint32> payload) { emit_host(op, payload.begin(), (uint32)payload.size()); }

void warm_while_held() { emit_host(OP_WARM, {}); }
void show_again() {
    emit_host(OP_SHOW_AGAIN, {});
    render_sync();
}
void show_page() { emit_host(OP_SHOW_PAGE, {}); }
void leave() {
    emit_host(OP_LEAVE, {});
    render_sync();
}
void come_back() { emit_host(OP_COME_BACK, {}); }
void sync_render() { BlockingScope b; render_sync(); }
void drain_render() { BlockingScope b; emit_host(OP_DRAW_DONE, {}); render_sync(); }

void set_regs(uint32 first, const uint32* values, uint32 count) {
    if (count) emit2(OP_SET_REGS, true, first, values, count);
}
void apply_regs_exec(uint32 first, const uint32* values, uint32 count) { apply_regs(first, values, count); }
bool display_list_recording() { return recording() != nullptr; }
// (no stack canary for the value passed by address: it is only read)
__attribute__((no_stack_protector)) void set_reg(uint32 reg, uint32 value) { emit2(OP_SET_REGS, true, reg, &value, 1); }

struct Gx2Prof {
    uint64_t setRegs = 0, draw = 0, pm4 = 0, swap = 0, other = 0, setRegsCalls = 0, pm4Calls = 0, frames = 0;
};
static Gx2Prof g_gprof;
static inline uint64_t gprof_ns() {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

void execute(const uint32* words, uint32 count) {
    uint32 i = 0;
    const bool prof = g_gx2_prof;
    while (i < count) {
        uint32 hdr = words[i];
        Op op = (Op)(hdr & 0xFF);
        uint32 n = hdr >> 8;
        if (op >= OP_COUNT || i + 1 + n > count) {
            LOG("[gx2] corrupt display list command %08X", hdr);
            return;
        }
        if (op == OP_SET_REGS && n) {
            const uint64_t t0 = prof ? gprof_ns() : 0;
            apply_regs(words[i + 1], &words[i + 2], n - 1);
            if (prof) { g_gprof.setRegs += gprof_ns() - t0; g_gprof.setRegsCalls++; }
        } else if (!prof) {
            execute_one(op, &words[i + 1], n);
        } else {
            const uint64_t t0 = gprof_ns();
            execute_one(op, &words[i + 1], n);
            const uint64_t dt = gprof_ns() - t0;
            if (op == OP_DRAW || op == OP_DRAW_INDEXED) g_gprof.draw += dt;
            else if (op == OP_CALL_PM4) { g_gprof.pm4 += dt; g_gprof.pm4Calls++; }
            else if (op == OP_SWAP) {
                g_gprof.swap += dt;
                if (++g_gprof.frames >= 300) {
                    const double inv = 1.0 / (g_gprof.frames * 1e6);
                    LOG("[gx2prof] render ms/frame: setRegs %.2f (%llu/f) draw %.2f pm4 %.2f (%llu/f) swap %.2f other %.2f",
                        g_gprof.setRegs * inv, (unsigned long long)(g_gprof.setRegsCalls / g_gprof.frames),
                        g_gprof.draw * inv, g_gprof.pm4 * inv, (unsigned long long)(g_gprof.pm4Calls / g_gprof.frames),
                        g_gprof.swap * inv, g_gprof.other * inv);
                    g_gprof = {};
                }
            } else if (op != OP_CALL) {
                g_gprof.other += dt;
            }
        }
        i += 1 + n;
    }
}

// The context whose registers g_regs holds since set_context loaded it: register writes go to both
// (apply_regs), so setting it again changes nothing. Skipping that saved the copy of every used
// register block and, as no shader-relevant register changes, the shader key lookups after it
// (~3% of the render thread at 60 fps). Unknown again after a new context or a loaded save state.
static void set_context(uint32 ctx) {
    if (g_gen_stats) g_gen_ctx_calls++;
    if (!ctx) {
        flush_shadow();
        g_shadow = nullptr;
        g_loaded_context = nullptr;
        return;
    }
    auto it = g_contexts.find(ctx);
    if (it == g_contexts.end()) {
        flush_shadow();
        g_shadow = nullptr;
        g_loaded_context = nullptr;
        return;
    }
    if (g_shadow == it->second.data() && g_loaded_context == g_shadow) return;
    flush_shadow();
    g_shadow = it->second.data();
    g_register_blocks.touch(uint32(REGADDR::VGT_PRIMITIVE_TYPE), 1);
    if (g_register_blocks.restore(g_regs, g_shadow, [](uint32 reg, uint32 old, uint32 value) {
            return !g_irrelevant[reg] && shader_relevant(reg, old, value);
        })) g_shader_state_gen++;
    g_loaded_context = g_shadow;
    g_shader_bulk_gen++;
    g_draw_state_gen++;
    g_target_state_gen++;
    g_fb_state_gen++;
    g_dyn_state_gen++;
    g_alu_const_gen[0]++;
    g_alu_const_gen[1]++;
    g_draw_dirty_mask |= kSgOther;
    if (g_gen_stats) g_gen_ctx++;
}

constexpr uint32 kColorBufferWords = 0x9C / 4, kDepthBufferWords = 0xAC / 4, kSurfaceWords = 0x74 / 4;
// struct copies carried in a command, placed back in guest memory for the renderer (commands run
// one at a time, so a couple of fixed slots suffice)
static uint32 unpack_struct(const uint32* words, uint32 count, int slot) {
    static uint32 scratch = 0;
    if (!scratch) scratch = mem::host_alloc(2 * 0x100, 0x40);
    uint32 addr = scratch + slot * 0x100;
    memcpy(mem::ptr(addr), words, count * 4);
    return addr;
}

static void execute_one(Op op, const uint32* p, uint32 n) {
    switch (op) {
    case OP_NOP: break;
    case OP_SET_REGS: apply_regs(p[0], p + 1, n - 1); break;
    case OP_DRAW: gfx::draw(g_regs, p[0], p[1], 0, 0, p[2], p[3]); break;
    case OP_DRAW_INDEXED: gfx::draw(g_regs, p[0], p[1], p[2], p[3], p[4], p[5]); break;
    case OP_CLEAR_COLOR: {
        const uint32* q = p + kColorBufferWords;
        float rgba[4] = {bitsf(q[0]), bitsf(q[1]), bitsf(q[2]), bitsf(q[3])};
        gfx::clear_color(g_regs, unpack_struct(p, kColorBufferWords, 0), rgba);
        break;
    }
    case OP_CLEAR_DEPTH: {
        const uint32* q = p + kDepthBufferWords;
        gfx::clear_depth_stencil(g_regs, unpack_struct(p, kDepthBufferWords, 0), bitsf(q[0]), q[1], q[2]);
        break;
    }
    case OP_CLEAR_BUFFERS: {
        uint32 cb = unpack_struct(p, kColorBufferWords, 0), db = unpack_struct(p + kColorBufferWords, kDepthBufferWords, 1);
        const uint32* q = p + kColorBufferWords + kDepthBufferWords;
        float rgba[4] = {bitsf(q[0]), bitsf(q[1]), bitsf(q[2]), bitsf(q[3])};
        gfx::clear_color(g_regs, cb, rgba);
        gfx::clear_depth_stencil(g_regs, db, bitsf(q[4]), q[5], q[6]);
        break;
    }
    case OP_COPY_SURFACE: {
        uint32 src = unpack_struct(p, kSurfaceWords, 0);
        const uint32* q = p + kSurfaceWords;
        uint32 dst = unpack_struct(q + 2, kSurfaceWords, 1);
        const uint32* r = q + 2 + kSurfaceWords;
        gfx::copy_surface(src, q[0], q[1], dst, r[0], r[1]);
        break;
    }
    case OP_COPY_TO_SCAN:
        if (n > kColorBufferWords + 1) wait_for_scan_buffer(p[kColorBufferWords + 1]);
        gfx::copy_to_scan(unpack_struct(p, kColorBufferWords, 0), p[kColorBufferWords]);
        break;
    case OP_CALL: execute((const uint32*)mem::ptr(p[0]), p[1] / 4); break;
    case OP_CALL_PM4: pm4_execute_payload(p, n); break;
    case OP_VTX_SEMANTICS: {
        uint32 v[32];
        for (uint32 i = 0; i < 32; i++) v[i] = i < n ? p[i] : 0xFF;
        apply_regs(mmSQ_VTX_SEMANTIC_0, v, 32);
        break;
    }
    case OP_SET_CONTEXT: set_context(p[0]); break;
    case OP_INVALIDATE: gfx::invalidate(p[0], p[1], p[2]); break;
    case OP_EXPAND_COLOR: case OP_EXPAND_DEPTH: break;  // MSAA/HiZ decompression: nothing to do on the host
    case OP_DRC_BLACK: gfx::drc_fill_next(0); break;
    case OP_TITLE_SHOW: gfx::title_show(); break;
    case OP_TITLE_SHAPE: gfx::set_tv_shape(bitsf(p[0]), bitsf(p[1]), bitsf(p[2]), p[3]); gfx::draw_corners(); break;
    case OP_TITLE_PICTURE: {
        const uint32* q = p + kColorBufferWords;
        const float shape[3] = {bitsf(q[1]), bitsf(q[2]), bitsf(q[3])};
        gfx::title_picture(unpack_struct(p, kColorBufferWords, 0), q[0], shape);
        break;
    }
    case OP_FLUSH: gfx::flush(); break;
    case OP_DRAW_DONE:
        if (n && p[0]) gfx::take_tv_dumps();
        gfx::draw_done(n && p[0]);
        break;
    case OP_QUERY: query_exec(p[0], p[1], p[2]); break;
    case OP_SPECIAL_STATE: if (n >= 2 && p[0] <= 9) g_special_state[p[0]] = p[1]; break;
    case OP_STREAMOUT_CTX: {
        uint32 reg = mmVGT_STRMOUT_BUFFER_OFFSET_0 + p[0] * 4;
        if (n == 3) {
            uint32 v = ld32(p[1]);
            apply_regs(reg, &v, 1);
        } else {
            st32(p[1], g_regs[reg]);
        }
        break;
    }
#ifdef ENABLE_VULKAN
    case OP_FRAMEGEN_CAMERA:
        if (n * 4 == sizeof(scene_camera::View)) {
            scene_camera::View v;
            memcpy(&v, p, sizeof v);
            gfx::rp::note_camera(v);
        }
        break;
#endif
    case OP_SWAP:
#ifdef ENABLE_VULKAN
        shadow_blocks::picture_over();
        gfx::set_drc_spread(n ? u32_as_f32(p[0]) : 0, n > 4 && p[4]);
        if (n > 3) {
            const float cover = u32_as_f32(p[1]);
            const bool cards = cover < 0 && cover != drc_turn::kHold && gfx::drc_spread();
            drc_shown::drawn(gfx::frames_submitted() + 1, {cards ? drc_screen::kCards : cover, p[2], n > 9 ? level_entry::State{p[5], u32_as_f32(p[6]), u32_as_f32(p[7]), u32_as_f32(p[8]), u32_as_f32(p[9]), n > 18 && p[17]} : level_entry::State{}, n > 15 ? p[12] : 0});
            gfx::set_drc_hidden(p[3]);
            gfx::set_drc_entry(n > 18 && p[17], n > 18 ? u32_as_f32(p[18]) : 1);
            n > 15 ? gfx::set_cut(p[12], u32_as_f32(p[13]), u32_as_f32(p[14]), u32_as_f32(p[15])) : gfx::set_cut(0, 0, 0, 0);
            gfx::set_drc_unseen(n > 10 && p[10]);
            gfx::set_off_tv_drawn(n > 16 && p[16]);
            gfx::set_page_drawn(n > 19 && p[19]);
            gfx::set_scene_covered(n > 21 && p[21]);
            gfx::set_game_step(n > 20 ? (int)p[20] : 2);
        }
        gfx::set_game_drawn(n > 11 && p[11]);
#endif
        gfx::swap();
        break;
    case OP_SETUP_CONTEXT:
        flush_shadow();
        g_contexts[p[0]].assign(kNumRegs, 0);
        g_shadow = g_contexts[p[0]].data();
        g_loaded_context = nullptr;
        break;
    case OP_FENCE: {
        std::lock_guard<std::mutex> lk(g_q_mutex);
        g_fence_done = std::max<uint64_t>(g_fence_done, p[0]);
        g_q_done_cv.notify_all();
        break;
    }
    case OP_WARM: gfx::cache_warm_held(); break;
    case OP_SHADOW_BLOCKS: shadow_blocks::given(p, n); break;
    case OP_SHOW_AGAIN: gfx::show_again(); break;
    case OP_LEAVE: gfx::leave(); break;
    case OP_COME_BACK: gfx::come_back(); break;
    case OP_SHOW_PAGE: gfx::show_page(); break;
    default: break;
    }
}

// ---------------------------------------------------------------- default state
static void set_default_state() {
    // GX2SetShaderModeEx(UNIFORM_REGISTER, ...)
    LATTE_SQ_CONFIG sq;
    sq.set_DX9_CONSTS(true).set_ALU_INST_PREFER_VECTOR(true).set_PS_PRIO(3).set_VS_PRIO(2).set_GS_PRIO(1).set_ES_PRIO(0);
    set_reg(REGADDR::SQ_CONFIG, sq.getRawValue());
    set_reg(REGADDR::VGT_GS_MODE, 0);
    LATTE_PA_CL_VTE_CNTL vte{};
    vte.set_VPORT_X_OFFSET_ENA(true).set_VPORT_X_SCALE_ENA(true).set_VPORT_Y_OFFSET_ENA(true).set_VPORT_Y_SCALE_ENA(true);
    vte.set_VPORT_Z_OFFSET_ENA(true).set_VPORT_Z_SCALE_ENA(true).set_VTX_W0_FMT(true);
    set_reg(REGADDR::PA_CL_VTE_CNTL, vte.getRawValue());
    set_reg(REGADDR::DB_DEPTH_CONTROL, (1 << 1) | (1 << 2) | (1 << 4));  // z test + write, LESS
    LATTE_SX_ALPHA_TEST_CONTROL at;
    at.set_ALPHA_FUNC(LATTE_SX_ALPHA_TEST_CONTROL::E_ALPHA_FUNC::LESS).set_ALPHA_TEST_ENABLE(false);
    set_reg(REGADDR::SX_ALPHA_TEST_CONTROL, at.getRawValue());
    set_reg(REGADDR::SX_ALPHA_REF, 0);
    LATTE_PA_SU_SC_MODE_CNTL pm{};
    pm.set_FRONT_FACE(LATTE_PA_SU_SC_MODE_CNTL::E_FRONTFACE::CCW);
    pm.set_FRONT_POLY_MODE(LATTE_PA_SU_SC_MODE_CNTL::E_PTYPE::TRIANGLES).set_BACK_POLY_MODE(LATTE_PA_SU_SC_MODE_CNTL::E_PTYPE::TRIANGLES);
    set_reg(REGADDR::PA_SU_SC_MODE_CNTL, pm.getRawValue());
    set_reg(REGADDR::VGT_MULTI_PRIM_IB_RESET_INDX, 0xFFFFFFFF);
    set_reg(REGADDR::CB_TARGET_MASK, 0xFFFFFFFF);
    for (int i = 0; i < 4; i++) set_reg(REGADDR::CB_BLEND_RED + i, 0);
    set_reg(REGADDR::PA_SU_POINT_SIZE, LATTE_PA_SU_POINT_SIZE().set_WIDTH(8).set_HEIGHT(8).getRawValue());
    LATTE_CB_COLOR_CONTROL cc;
    cc.set_SPECIAL_OP(LATTE_CB_COLOR_CONTROL::E_SPECIALOP::NORMAL).set_ROP(LATTE_CB_COLOR_CONTROL::E_LOGICOP::COPY);
    set_reg(REGADDR::CB_COLOR_CONTROL, cc.getRawValue());
    LATTE_PA_CL_CLIP_CNTL clip{};
    clip.set_DX_LINEAR_ATTR_CLIP_ENA(true);
    set_reg(REGADDR::PA_CL_CLIP_CNTL, clip.getRawValue());
    set_reg(mmDB_DEPTH_CLEAR, fbits(1.0f));
    for (uint32 i = 0; i < std::size(g_special_state); i++) emit(OP_SPECIAL_STATE, {i, 0});
}

}  // namespace gx2

using namespace gx2;

// ---------------------------------------------------------------- init / timing
// Display timing, modelled on the hardware: vsync ticks at 60 Hz on its own clock, and a requested
// flip executes on the first vsync that is at least `swap interval` vsyncs after the previous flip.
// Games pace themselves by waiting for vsync until their flips have executed.
static uint64_t g_swap_count = 0, g_flip_count = 0;
namespace gx2 { uint64_t flips_presented() { return __atomic_load_n(&g_flip_count, __ATOMIC_RELAXED); } }  // live fps in the title
static uint32 g_swap_interval = 1;
static std::mutex g_flip_mutex;
static const auto g_vsync_epoch = std::chrono::steady_clock::now();
static constexpr std::chrono::nanoseconds kVsyncPeriod(16683333);  // 59.94 Hz
// a flip also waits for the GPU to finish that frame, as on hardware: the game reuses a frame's
// buffers once its flip has executed
struct PendingFlip { uint64_t swap; };
static std::deque<PendingFlip> g_pending_flips;
static uint64_t g_last_flip_vsync = 0;
static uint64_t g_last_flip_time = 0;  // timebase
static int64_t g_count_offset = 0;     // guest-visible swap/flip counts minus ours (set by a loaded save state)
static constexpr vsync_pacing::Clock kVsyncClock{kVsyncPeriod.count(), 1};
static std::atomic<int64_t> g_vsync_shift{0};

static int64_t vsync_now_ns() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - g_vsync_epoch).count();
}
static uint64_t vsync_index() {
    return kVsyncClock.index(vsync_now_ns(), g_vsync_shift.load(std::memory_order_relaxed));
}
static std::chrono::steady_clock::time_point vsync_time(uint64_t n) {
    const int64_t virt = kVsyncClock.time(n, g_vsync_shift.load(std::memory_order_relaxed));
    return g_vsync_epoch + std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::nanoseconds(virt));
}
static std::atomic<int> g_uncapped{-1};
namespace gx2 {
static bool uncapped() {
    int v = g_uncapped.load(std::memory_order_relaxed);
    if (v < 0) {
        const char* any = getenv("PAINTSPLASH_UNCAPPED");
        v = any && !strcmp(any, "1") ? 1 : 0;
        int expected = -1;
        g_uncapped.compare_exchange_strong(expected, v);
        v = g_uncapped.load(std::memory_order_relaxed);
    }
    return v == 1 || fast_scene::hurries();
}
}  // namespace gx2

static uint32 picture_vsyncs() { return real60::on() ? std::max<uint32>(g_swap_interval / 2, 1) : g_swap_interval; }

static uint64_t flip_due() { return g_last_flip_vsync + picture_vsyncs(); }

static void update_flips() {  // g_flip_mutex held
    uint64_t now = vsync_index();
    while (!g_pending_flips.empty()) {
        const bool uncapped = gx2::uncapped();
        const uint64_t due = flip_due();
        if (!uncapped && due > now) break;
        if (gfx::frames_completed() < g_pending_flips.front().swap) break;
        uint64_t at = now;
        if (!uncapped) {
            int64_t shift = g_vsync_shift.load(std::memory_order_relaxed);
            at = vsync_pacing::flip_executed(kVsyncClock, shift, due, vsync_now_ns(), 1);
            g_vsync_shift.store(shift, std::memory_order_relaxed);
            now = std::max(now, at);
        }
        g_pending_flips.pop_front();
        g_last_flip_vsync = at;
        g_last_flip_time = timebase::simulation_now();
        g_flip_count++;
    }
}
static bool late_flip_pending() {
    if (g_pending_flips.empty()) return false;
    const auto& front = g_pending_flips.front();
    return flip_due() <= vsync_index() && gfx::frames_completed() < front.swap;
}
static bool wait_for_late_flip(std::chrono::steady_clock::time_point deadline) {
    for (;;) {
        uint64_t flips, target = 0;
        {
            std::lock_guard<std::mutex> lk(g_flip_mutex);
            flips = g_flip_count;
            update_flips();
            if (g_flip_count != flips) return true;
            if (!late_flip_pending()) return false;
            target = g_pending_flips.front().swap;
        }
        if (std::chrono::steady_clock::now() >= deadline) return false;
        gfx::wait_frames_completed_parked(target, deadline);
        std::lock_guard<std::mutex> lk(g_flip_mutex);
        update_flips();
        if (g_flip_count != flips) return true;
        if (!late_flip_pending()) return false;
        if (std::chrono::steady_clock::now() >= deadline) return false;
    }
}

template <class Reached>
static bool wait_for_flips(Reached reached, uint64_t until, bool guest) {
    for (;;) {
        std::chrono::steady_clock::time_point next;
        uint64_t unfinished = 0;
        {
            std::lock_guard<std::mutex> lk(g_flip_mutex);
            update_flips();
            if (reached()) return true;
            const uint64_t now = vsync_index(), due = flip_due();
            if (now >= until) return false;
            if (due <= now && !g_pending_flips.empty()) unfinished = g_pending_flips.front().swap;
            next = !gx2::uncapped() && due > now ? vsync_time(due) : std::chrono::steady_clock::now() + std::chrono::milliseconds(1);
        }
        if (guest) {
            if (unfinished) gfx::wait_frames_completed_parked(unfinished, next);
            else threads::park_sleep_until(next);
        } else if (unfinished) gfx::wait_frames_completed(unfinished, std::chrono::milliseconds(1));
        else std::this_thread::sleep_until(next);
    }
}
static std::atomic<int64_t> g_scan_waited{0};
static void wait_for_scan_buffer(uint32_t flips) {
    const auto shown = [flips] { return (int32_t)((uint32)(g_flip_count + g_count_offset) - flips) >= 0; };
    {
        std::lock_guard<std::mutex> lk(g_flip_mutex);
        update_flips();
        if (shown()) return;
    }
    const frame_log::Timed timed(frame_log::g_scan);
    const int64_t began = vsync_now_ns();
    wait_for_flips(shown, UINT64_MAX, false);
    g_scan_waited += vsync_now_ns() - began;
}
static uint32 g_scan_buffers[2] = {};
static bool g_scan_copied = false;

static std::atomic<uint64_t> g_watch_swaps{0};
static std::atomic<bool> g_frozen{false};
bool gx2::frozen() { return g_frozen.load(std::memory_order_relaxed); }
static void watchdog_thread() {
    platform::set_thread_name("watchdog");
    platform::set_background_priority(platform::thread_id(), true);
    uint64_t lastSwaps = g_watch_swaps.load();
    auto lastChange = std::chrono::steady_clock::now();
    auto nextReport = lastChange + std::chrono::seconds(3);
    int reports = 0;
    for (;;) {
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        const bool waited = ss::wait_while_paused();
        const auto now = std::chrono::steady_clock::now();
        const uint64_t swaps = g_watch_swaps.load(std::memory_order_relaxed);
        if (swaps != lastSwaps || waited || ss::paused()) {
            if (reports) LOG("[watchdog] frames again after %.1f s", std::chrono::duration<double>(now - lastChange).count());
            lastSwaps = swaps;
            lastChange = now;
            nextReport = now + std::chrono::seconds(3);
            reports = 0;
            g_frozen = false;
            continue;
        }
        if (swaps && now - lastChange > std::chrono::seconds(10)) g_frozen = true;
        if (now < nextReport || reports >= 6) continue;
        reports++;
        nextReport = now + std::chrono::seconds(15);
        size_t pending = 0;
        uint64_t issued = 0, done = 0;
        bool idle = false, locked = false;
        {
            std::unique_lock<std::mutex> lk(g_q_mutex, std::defer_lock);
            if ((locked = lk.try_lock())) {
                pending = g_q_pending.size();
                issued = g_fence_issued;
                done = g_fence_done;
                idle = g_q_waiting;
            }
        }
        if (locked)
            LOG("[watchdog] no frame for %.1f s (swap %llu). Render thread: %s; %zu command words queued; game syncs issued %llu, done %llu",
                std::chrono::duration<double>(now - lastChange).count(), (unsigned long long)swaps,
                idle ? "waiting for commands" : "executing", pending, (unsigned long long)issued, (unsigned long long)done);
        else
            LOG("[watchdog] no frame for %.1f s (swap %llu). Render queue locked", std::chrono::duration<double>(now - lastChange).count(),
                (unsigned long long)swaps);
        threads::dump_state();
    }
}
HLE(gx2, GX2Init) {
    static std::once_flag watchdog;
    std::call_once(watchdog, [] { std::thread(watchdog_thread).detach(); });
    if (!gx2::note_gx2_init()) {
        LOG("[gx2] GX2Init() called while already initialized");
        return;
    }
    set_default_state();
    LOG("[gx2] initialized (native GX2 -> %s)", gfx::backend_name());
}

HLE(gx2, GX2SetupContextStateEx) {
    uint32 ctx = arg(c, 0);
    emit_host(OP_SETUP_CONTEXT, {ctx});
    set_default_state();
    // the context's "restore" display list lives inside the (0xA100 byte) context structure
    uint32 dl = ctx + 0x9800;
    uint32* w = (uint32*)mem::ptr(dl);
    w[0] = OP_SET_CONTEXT | (1u << 8);
    w[1] = ctx;
    memw::mark(dl, 8);
    gx2::note_host_dl(dl, 8);
}
HLE(gx2, GX2SetContextState) { emit(OP_SET_CONTEXT, {arg(c, 0)}); }
HLE(gx2, GX2GetContextStateDisplayList) {
    if (arg(c, 1)) st32(arg(c, 1), arg(c, 0) + 0x9800);
    if (arg(c, 2)) st32(arg(c, 2), 8);
}

// ---------------------------------------------------------------- display lists
static void begin_display_list(Cpu* c) {
    if (Recording* r = claim_rec()) {
        r->start = r->pos = arg(c, 0);
        r->end = arg(c, 0) + arg(c, 1);
        gx2::forget_host_dl(r->start);
    }
}
HLE(gx2, GX2BeginDisplayListEx) { begin_display_list(c); }
HLE(gx2, GX2BeginDisplayList) { begin_display_list(c); }
HLE(gx2, GX2EndDisplayList) {
    uint32 size = 0;
    if (Recording* r = recording()) {
        const uint32 start = r->start;
        size = r->pos - start;
        if (r->dropped) {
            static std::atomic<unsigned> said{0};
            if (unsigned old = said.fetch_add(1, std::memory_order_relaxed); old < 32) LOG("[gx2] display list overflow at %08X (%u bytes): %u bytes of commands dropped%s", r->start, r->end - r->start, r->dropped,
                                                                                          old == 31 ? " (no more of these lines)" : "");
        }
        release_rec(r);
        if (size) {
            memw::mark(start, size);
            gx2::note_host_dl(start, size);
        }
    }
    ret(c, size);
}
HLE(gx2, GX2GetCurrentDisplayList) {
    Recording* r = recording();
    if (arg(c, 0)) st32(arg(c, 0), r ? r->start : 0);
    if (arg(c, 1)) st32(arg(c, 1), r ? r->end - r->start : 0);
    ret(c, r != nullptr);
}

// ---------------------------------------------------------------- draws
HLE(gx2, GX2DrawEx) {
    emit(OP_DRAW, {arg(c, 0), arg(c, 1), arg(c, 2), arg(c, 3)});
}
HLE(gx2, GX2DrawIndexedEx) { emit(OP_DRAW_INDEXED, {arg(c, 0), arg(c, 1), arg(c, 2), arg(c, 3), arg(c, 4), arg(c, 5)}); }

// ---------------------------------------------------------------- clears and copies
static float farg(Cpu* c, int i) { return (float)c->f[1 + i].ps0; }
// Struct parameters are copied into the command (as GX2 encodes them into the command buffer):
// games reuse one GX2ColorBuffer/GX2DepthBuffer and change its view between calls, also while
// recording display lists that run later.
static inline void copy_struct(uint32* dst, uint32 addr, uint32 words) {
    if (addr) memcpy(dst, mem::ptr(addr), words * 4);
    else memset(dst, 0, words * 4);
}
HLE(gx2, GX2ClearColor) {
    uint32 p[kColorBufferWords + 4];
    copy_struct(p, arg(c, 0), kColorBufferWords);
    for (int i = 0; i < 4; i++) p[kColorBufferWords + i] = fbits(farg(c, i));
    emit(OP_CLEAR_COLOR, p, kColorBufferWords + 4);
}
HLE(gx2, GX2ClearDepthStencilEx) {
    uint32 p[kDepthBufferWords + 3];
    copy_struct(p, arg(c, 0), kDepthBufferWords);
    p[kDepthBufferWords + 0] = fbits(farg(c, 0));
    p[kDepthBufferWords + 1] = arg(c, 1) & 0xFF;
    p[kDepthBufferWords + 2] = arg(c, 2);
    emit(OP_CLEAR_DEPTH, p, kDepthBufferWords + 3);
}
HLE(gx2, GX2ClearBuffersEx) {
    uint32 p[kColorBufferWords + kDepthBufferWords + 7];
    copy_struct(p, arg(c, 0), kColorBufferWords);
    copy_struct(p + kColorBufferWords, arg(c, 1), kDepthBufferWords);
    uint32* q = p + kColorBufferWords + kDepthBufferWords;
    q[0] = fbits(farg(c, 0)); q[1] = fbits(farg(c, 1)); q[2] = fbits(farg(c, 2)); q[3] = fbits(farg(c, 3));
    q[4] = fbits(farg(c, 4)); q[5] = arg(c, 2) & 0xFF; q[6] = arg(c, 3);
    emit(OP_CLEAR_BUFFERS, p, kColorBufferWords + kDepthBufferWords + 7);
}
HLE(gx2, GX2SetClearDepthStencil) {
    auto* db = (GX2::GX2DepthBuffer*)mem::ptr(arg(c, 0));
    db->clearDepth = farg(c, 0);
    db->clearStencil = arg(c, 1) & 0xFF;
}
static inline bool tile_is_gpu_tiled(uint32 tm) { return tm >= 2 && tm != 16; }
HLE(gx2, GX2CopySurface) {
    uint32 p[kSurfaceWords * 2 + 4];
    copy_struct(p, arg(c, 0), kSurfaceWords);
    p[kSurfaceWords + 0] = arg(c, 1);
    p[kSurfaceWords + 1] = arg(c, 2);
    copy_struct(p + kSurfaceWords + 2, arg(c, 3), kSurfaceWords);
    p[kSurfaceWords * 2 + 2] = arg(c, 4);
    p[kSurfaceWords * 2 + 3] = arg(c, 5);
    emit(OP_COPY_SURFACE, p, kSurfaceWords * 2 + 4);
    if (!recording()) {
        auto* s = (const GX2Surface*)mem::ptr(arg(c, 0));
        auto* d = (const GX2Surface*)mem::ptr(arg(c, 3));
        const bool gpuOnly = s && d && tile_is_gpu_tiled((uint32)s->tileMode.value()) && tile_is_gpu_tiled((uint32)d->tileMode.value());
        if (!gpuOnly) {
            BlockingScope b;
            render_sync();
        }
    }
}
HLE(gx2, GX2ConvertDepthBufferToTextureSurface) {
    uint32 depthAddr = arg(c, 0), dstAddr = arg(c, 1);
    auto* db = (GX2::GX2DepthBuffer*)mem::ptr(depthAddr);
    auto* dst = (GX2Surface*)mem::ptr(dstAddr);
    if ((uint32)db->surface.imagePtr == (uint32)dst->imagePtr) { ret(c, 0); return; }
    uint32 slices = std::max<uint32>((uint32)db->viewNumSlices, 1);
    uint32 p[kSurfaceWords * 2 + 4];
    copy_struct(p, depthAddr, kSurfaceWords);
    copy_struct(p + kSurfaceWords + 2, dstAddr, kSurfaceWords);
    for (uint32 i = 0; i < slices; i++) {
        p[kSurfaceWords + 0] = (uint32)db->viewMip;
        p[kSurfaceWords + 1] = (uint32)db->viewFirstSlice + i;
        p[kSurfaceWords * 2 + 2] = arg(c, 2);
        p[kSurfaceWords * 2 + 3] = arg(c, 3) + i;
        emit(OP_COPY_SURFACE, p, kSurfaceWords * 2 + 4);
    }
    ret(c, 0);
}
namespace gx2 {
void title_picture(uint32_t colorBuffer, uint32_t kind, const float view[3]) {
    uint32 p[kColorBufferWords + 4];
    copy_struct(p, colorBuffer, kColorBufferWords);
    p[kColorBufferWords + 0] = kind;
    p[kColorBufferWords + 1] = f32_as_u32(view[0]);
    p[kColorBufferWords + 2] = f32_as_u32(view[1]);
    p[kColorBufferWords + 3] = f32_as_u32(view[2]);
    emit(OP_TITLE_PICTURE, p, kColorBufferWords + 4);
}
}
HLE(gx2, GX2CopyColorBufferToScanBuffer) {
    const uint32 target = arg(c, 1);
    const uint32 buffers = target & 3 ? g_scan_buffers[0] : target & 0xC ? g_scan_buffers[1] : 0;
    int64_t flips = 0;
    if (!g_scan_copied && buffers > 1) {
        std::lock_guard<std::mutex> lk(g_flip_mutex);
        flips = (int64_t)g_swap_count + g_count_offset + 2 - buffers;
    }
    if (target & 0xF) g_scan_copied = true;
    uint32 p[kColorBufferWords + 2];
    copy_struct(p, arg(c, 0), kColorBufferWords);
    if ((target & 0xC) && title_view::blank(settings_button::scene())) emit(OP_DRC_BLACK, {});
    p[kColorBufferWords + 0] = target;
    p[kColorBufferWords + 1] = (uint32)std::max<int64_t>(flips, 0);
    emit(OP_COPY_TO_SCAN, p, kColorBufferWords + 2);
    if (flips > 0 && g_render_thread && !recording()) {
        std::lock_guard<std::mutex> lk(g_q_mutex);
        g_pending_reads = true;
    }
}
HLE(gx2, GX2ExpandAAColorBuffer) { emit(OP_EXPAND_COLOR, {arg(c, 0)}); }
HLE(gx2, GX2ExpandDepthBuffer) { emit(OP_EXPAND_DEPTH, {arg(c, 0)}); }
HLE(gx2, GX2Invalidate) {
    // the CPU bit flushes the range on the console (mem_writes.h); "everything" carries no information
    if ((arg(c, 0) & 0x40) && arg(c, 2) < 0x10000000) memw::mark(arg(c, 1), arg(c, 2));
    if ((arg(c, 0) & 0x2) && arg(c, 2) < 0x10000000) emit(OP_INVALIDATE, {arg(c, 0), arg(c, 1), arg(c, 2)});
}

// ---------------------------------------------------------------- submission and presentation
HLE(gx2, GX2Flush) { emit_host(OP_FLUSH, {}); }

// GX2DrawDone calls and the time the game spent in them, for the periodic frame report
static std::atomic<uint64_t> g_drawdone_calls{0}, g_drawdone_us{0};
HLE(gx2, GX2DrawDone) {
    const frame_log::Timed timed(frame_log::g_draw_done);
    BlockingScope b;
    auto t0 = std::chrono::steady_clock::now();
    emit_host(OP_DRAW_DONE, {});
    static const bool lazy = !getenv("PAINTSPLASH_LAZY_DRAWDONE") || atoi(getenv("PAINTSPLASH_LAZY_DRAWDONE")) != 0;
    bool wait = true;
    uint32 dbgOps = 0;
    if (lazy && g_render_thread) {
        std::lock_guard<std::mutex> lk(g_q_mutex);
        wait = g_pending_reads || g_fence_done < g_fence_issued;
        dbgOps = g_pending_ops;
        g_pending_ops = 0;
    }
    if (wait) render_sync();
    static const int trace = getenv("PAINTSPLASH_TRACE_DRAWDONE") ? atoi(getenv("PAINTSPLASH_TRACE_DRAWDONE")) : 0;
    static uint64_t calls = 0;
    if (trace && calls++ % 600 < (uint64_t)trace)
        LOG("[gx2] DrawDone %s %.2f ms (ops %X), from %s", wait ? "waited" : "no wait",
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count(), dbgOps,
            guest_backtrace(c).c_str());
    g_drawdone_calls++;
    g_drawdone_us += (uint64_t)std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count();
    ret(c, 1);
}
HLE(gx2, GX2SwapScanBuffers) {
    title_view::put_back(c);
    ss::service(c);
    static int trace = getenv("PAINTSPLASH_TRACE_SWAP") ? atoi(getenv("PAINTSPLASH_TRACE_SWAP")) : 0;
    if (trace > 0) {
        trace--;
        LOG("[gx2] swap from %s", guest_backtrace(c).c_str());
    }
    wait_for_flips([] { return g_pending_flips.size() <= 6; }, UINT64_MAX, true);
    mem_on_swap();
    drc_screen::on_swap();
    level::on_swap();
    const float taller = title_view::taller(), wider = title_view::wider();  // of the picture just drawn
    title_view::on_swap();
    drc_fade::on_swap(settings_button::scene());
    level_entry::on_swap(c);
    cut_top::on_swap(c);
    game_state::on_swap();
    fast_scene::on_swap(c);
    cheats::on_swap();
    one_picture::on_swap();
#ifdef ENABLE_VULKAN
    if (scene_camera::View v; gfx::rp::enabled() && scene_camera::read(v)) v.tanY *= taller, v.tanX *= wider, emit_host(OP_FRAMEGEN_CAMERA, &v, sizeof v / 4);
    const uint32_t size = gfx::drc_physical();
    const level_entry::State& entry = level_entry::next();
    const bool shown = entry.level && gfx::drc_shape() == 2 && drc_turn::cover() == drc_turn::kWhole && level_entry::fits((float)(size >> 16), (float)(size & 0xFFFF));
    emit_host(OP_SWAP, {f32_as_u32(drc_cards::on_swap(gfx::drc_shape() == 2, (float)(size >> 16), (float)(size & 0xFFFF))), f32_as_u32(drc_screen::next()), cut_top::veil(drc_fade::next()), drc_turn::turn().hides_game(), drc_cards::whole(), entry.level, f32_as_u32(entry.circle), f32_as_u32(entry.fold), f32_as_u32(entry.tear), f32_as_u32(entry.travel), title_view::unseen(), title_view::drawn(settings_button::scene()), cut_top::next().parts, f32_as_u32(cut_top::next().missing[0]), f32_as_u32(cut_top::next().missing[1]), f32_as_u32(cut_top::next().white), game_state::now() & game_state::kOffTv, shown, f32_as_u32(entry.paper), game_state::now() & (game_state::kChoosing | game_state::kCardsLeaving | game_state::kMenu), (uint32)real60::take_step(), game_state::now() & (game_state::kChoosing | game_state::kMenuOpen)});
#else
    emit_host(OP_SWAP, {});
#endif
    {
        std::lock_guard<std::mutex> lk(g_flip_mutex);
        update_flips();
        g_swap_count++;
        g_pending_flips.push_back({g_swap_count});
        g_watch_swaps++;
    }
    g_scan_copied = false;
    static const bool sched_stats = getenv("PAINTSPLASH_SCHED_STATS") != nullptr;
    static const bool report_stats = sched_stats || g_gen_stats;
    if (report_stats && g_swap_count % 300 == 1) {
        static auto last = std::chrono::steady_clock::now();
        auto now = std::chrono::steady_clock::now();
        double s = std::chrono::duration<double>(now - last).count();
        last = now;
        LOG("[gx2] frame %llu, %.1f swaps/s, swap interval %u; GX2DrawDone %.1f/frame, %.1f ms/frame",
            (unsigned long long)g_swap_count, 300 / s, g_swap_interval, g_drawdone_calls.exchange(0) / 300.0,
            g_drawdone_us.exchange(0) / 300.0 / 1000.0);
        if (sched_stats) threads::report_sched();
        if (g_gen_stats) {
            std::vector<std::pair<uint64_t, uint32>> top;
            for (auto& [r, c] : g_gen_by_reg) top.push_back({c, r});
            std::sort(top.rbegin(), top.rend());
            std::string t;
            for (size_t k = 0; k < top.size() && k < 8; k++) {
                char b[32];
                snprintf(b, sizeof b, " %04X:%.1f", top[k].second, top[k].first / 300.0);
                t += b;
            }
            LOG("[gx2] per frame: set_context %.1f (loads %.1f), shader-relevant register bumps %.1f; by register%s", g_gen_ctx_calls / 300.0,
                g_gen_ctx / 300.0, g_gen_regs / 300.0, t.c_str());
            g_gen_ctx = g_gen_ctx_calls = g_gen_regs = 0;
            g_gen_by_reg.clear();
            LOG("[gx2] per frame: register commands %.0f (%.0f words; uniform constants %.0f, unchanged %.0f, adjacent to the previous %.0f; "
                "by size 1:%.0f 2:%.0f 3-4:%.0f 5-8:%.0f more:%.0f)", g_rs_calls / 300.0, g_rs_words / 300.0, g_rs_alu / 300.0,
                g_rs_unchanged / 300.0, g_rs_adjacent / 300.0, g_rs_small[0] / 300.0, g_rs_small[1] / 300.0, g_rs_small[2] / 300.0,
                g_rs_small[3] / 300.0, g_rs_small[4] / 300.0);
            g_rs_calls = g_rs_words = g_rs_alu = g_rs_unchanged = g_rs_adjacent = 0;
            for (auto& k : g_rs_small) k = 0;
        }
    }
}
HLE(gx2, GX2GetSwapStatus) {
    std::lock_guard<std::mutex> lk(g_flip_mutex);
    update_flips();
    if (arg(c, 0)) st32(arg(c, 0), (uint32)(g_swap_count + g_count_offset));
    if (arg(c, 1)) st32(arg(c, 1), (uint32)(g_flip_count + g_count_offset));
    if (arg(c, 2)) st64(arg(c, 2), timebase::to_guest(g_last_flip_time));
    if (arg(c, 3)) st64(arg(c, 3), timebase::guest_now());
}
HLE(gx2, GX2SetSwapInterval) {
    const bool drained = wait_for_flips([] { return g_pending_flips.empty(); }, vsync_index() + 301, true);
    std::lock_guard<std::mutex> lk(g_flip_mutex);
    if (!drained) {
        LOG("[gx2] GX2SetSwapInterval: %zu flips still pending after 301 vsyncs", g_pending_flips.size());
        g_flip_count += g_pending_flips.size();
        g_pending_flips.clear();
    }
    g_swap_interval = std::max<uint32>(arg(c, 0), 1);
}
HLE(gx2, GX2WaitForVsync) {
    const frame_log::Timed timed(frame_log::g_vsync);
    if (gx2::uncapped()) {
        BlockingScope b;
        render_sync();
        std::lock_guard<std::mutex> lk(g_flip_mutex);
        update_flips();
        return;
    }
    static uint64_t paced_swap = 0, paced_tick = 0;
    struct Paced {
        ~Paced() { paced_swap = g_swap_count, paced_tick = vsync_index(); }
    } paced;
    static vsync_pacing::CatchUp catch_up;
    if (g_swap_count != paced_swap) {
        std::lock_guard<std::mutex> lk(g_flip_mutex);
        if (catch_up.after_swap(vsync_index() >= paced_tick + picture_vsyncs(), g_scan_waited.exchange(0), kVsyncPeriod.count())) {
            update_flips();
            return;
        }
    }
    const auto deadline = vsync_time(vsync_index() + 1);
    if (wait_for_late_flip(deadline)) return;
    static const bool preciseSleep = [] {
        const char* value = getenv("PAINTSPLASH_VSYNC_PRECISE");
        return value && atoi(value) != 0;
    }();
    threads::park_sleep_until(deadline, preciseSleep);
    std::lock_guard<std::mutex> lk(g_flip_mutex);
    update_flips();
    static const bool log_vsync = getenv("PAINTSPLASH_LOG_VSYNC") != nullptr;
    static uint64_t calls = 0;
    if (log_vsync && ++calls % 60 == 0)
        LOG("[gx2] vsync %llu: swaps %llu flips %llu pending %zu", (unsigned long long)vsync_index(),
            (unsigned long long)g_swap_count, (unsigned long long)g_flip_count, g_pending_flips.size());
}

// scan buffers: the game renders into its own color buffers and copies to "scan buffers";
// the renderer presents whatever was copied to the TV target.
// (buffer, size, mode, surfaceFormat, bufferingMode): an sRGB format means scan-out applies the encoding
HLE(gx2, GX2SetTVBuffer) {
    LOG("[gx2] TV buffer format %X, mode %u (1-2 480p, 3 720p, 5-7 1080p), %u buffers", arg(c, 3), arg(c, 2), arg(c, 4));
    g_scan_buffers[0] = arg(c, 4);
    gfx::set_tv_format(arg(c, 3), true);
}
HLE(gx2, GX2SetDRCBuffer) {
    g_scan_buffers[1] = arg(c, 4);
    gfx::set_tv_format(arg(c, 3), false);
}
HLE(gx2, GX2CalcTVSize) {
    // (mode, format, bufferingMode, uint32* size, bool* scaleNeeded)
    uint32 mode = arg(c, 0), buffers = std::max<uint32>(arg(c, 2), 1);
    uint32 w = mode >= 5 ? 1920 : mode <= 2 ? 854 : 1280, h = mode >= 5 ? 1080 : mode <= 2 ? 480 : 720;
    st32(arg(c, 3), w * h * 4 * buffers);
    st32(arg(c, 4), 0);
}
HLE(gx2, GX2CalcDRCSize) {
    st32(arg(c, 3), 854 * 480 * 4 * std::max<uint32>(arg(c, 2), 1));
    st32(arg(c, 4), 0);
}

// ---------------------------------------------------------------- misc queries
HLE(gx2, GX2CalcGeometryShaderInputRingBufferSize) { ret(c, arg(c, 0) * 4 * 0x1000); }
HLE(gx2, GX2CalcGeometryShaderOutputRingBufferSize) { ret(c, arg(c, 0) * 4 * 0x1000); }
HLE(gx2, GX2CalcFetchShaderSizeEx) {
    uint32 n = arg(c, 0);
    uint32 cf = ((((n + 15) / 16) + 1) * 8 + 0xF) & ~0xFu;
    ret(c, std::max<uint32>(cf + n * 16, 16 + n * 16));
}
HLE(gx2, GX2GPUTimeToCPUTime) { ret64(c, arg64(c, 3)); }
HLE(gx2, GX2SampleTopGPUCycle) { if (arg(c, 0)) st64(arg(c, 0), timebase::guest_now()); }
HLE(gx2, GX2SampleBottomGPUCycle) { if (arg(c, 0)) st64(arg(c, 0), timebase::guest_now()); }

// ---------------------------------------------------------------- save states
#include "../state_metadata_validation.h"
namespace gfx {
void ss_reset_surfaces();
void ss_save_surfaces(ss::Writer& w);
void ss_load_surfaces(ss::FileReader& r);
}

// the game is frozen between frames: finish all queued GPU work and let pending flips execute, so no
// command reads guest memory while it is replaced and the swap/flip counts agree
void gx2_ss_drain() {
    flush_all_batches();
    emit_host(OP_DRAW_DONE, {1});
    render_sync();
    for (int i = 0; i < 300; i++) {
        {
            std::lock_guard<std::mutex> lk(g_flip_mutex);
            update_flips();
            if (g_pending_flips.empty()) return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    LOG("[savestate] flips still pending after 300 ms");
}

void gx2_ss_save(ss::Writer& w) {
    flush_shadow();
    std::lock_guard<std::recursive_mutex> lk(g_exec_mutex);
    w.u32(kNumRegs);
    w.bytes(g_regs, sizeof g_regs);
    uint32 active = 0;
    std::vector<uint32> keys;
    for (auto& [k, v] : g_contexts) {
        keys.push_back(k);
        if (g_shadow == v.data()) active = k;
    }
    std::sort(keys.begin(), keys.end());
    w.u32((uint32)keys.size());
    for (uint32 k : keys) {
        w.u32(k);
        w.u32((uint32)g_contexts[k].size());
        w.bytes(g_contexts[k].data(), g_contexts[k].size() * 4);
    }
    w.u32(active);
    w.u32(g_swap_interval);
    { std::lock_guard<std::mutex> fl(g_flip_mutex); w.u64(g_swap_count + g_count_offset); }
    std::vector<uint32> pm4words;
    gx2::pm4_ss_save_copies(pm4words);
    w.u32((uint32)pm4words.size());
    if (!pm4words.empty()) w.bytes(pm4words.data(), pm4words.size() * 4);
}

void gx2_ss_save_surfaces(ss::Writer& w) {
    std::lock_guard<std::recursive_mutex> lk(g_exec_mutex);
    gfx::ss_save_surfaces(w);
}

void gx2_ss_load_surfaces(ss::FileReader& r) {
    std::lock_guard<std::recursive_mutex> lk(g_exec_mutex);
    gfx::ss_load_surfaces(r);
}

bool gx2_ss_validate(ss::Reader r, std::string& why) {
    if (!ss::metadata::gx2(r, kNumRegs)) { why = "corrupt GX2 section"; return false; }
    return true;
}

bool gx2_ss_check(ss::Reader r, std::string& why) {
    if (!gx2_ss_validate(r, why)) return false;
    if (r.u32() != kNumRegs) { why = "GX2 register file size differs"; return false; }
    return r.ok;
}

void gx2_ss_load(ss::Reader& r) {
    gx2::clear_host_dl_cache();
    std::lock_guard<std::recursive_mutex> lk(g_exec_mutex);
    r.u32();
    r.bytes(g_regs, sizeof g_regs);
    g_shader_bulk_gen++;
    g_register_blocks = {};
    g_register_blocks.include(g_regs);
    g_contexts.clear();
    uint32 n = r.u32();
    for (uint32 i = 0; i < n && r.ok; i++) {
        uint32 k = r.u32(), words = r.u32();
        auto& v = g_contexts[k];
        v.resize(words);
        r.bytes(v.data(), (size_t)words * 4);
        if (words == kNumRegs) g_register_blocks.include(v.data());
    }
    uint32 active = r.u32();
    auto it = g_contexts.find(active);
    g_shadow = active && it != g_contexts.end() ? it->second.data() : nullptr;
    g_loaded_context = nullptr;
    g_shader_state_gen++;
    g_draw_state_gen++;
    g_target_state_gen++;
    g_fb_state_gen++;
    g_dyn_state_gen++;
    g_alu_const_gen[0]++;
    g_alu_const_gen[1]++;
    g_draw_dirty_mask |= kSgOther;
    g_swap_interval = std::max<uint32>(r.u32(), 1);
    uint64_t guest_swaps = r.u64();
    {
        std::lock_guard<std::mutex> fl(g_flip_mutex);
        g_count_offset = (int64_t)guest_swaps - (int64_t)g_swap_count;
    }
    {
        uint32 nw = r.u32();
        if (r.ok && nw && nw <= (uint32)((r.e - r.p) / 4)) {
            std::vector<uint32> buf(nw);
            if (r.bytes(buf.data(), (size_t)nw * 4)) gx2::pm4_ss_load_copies(buf.data(), nw);
            else gx2::pm4_ss_load_copies(nullptr, 0);
        } else gx2::pm4_ss_load_copies(nullptr, 0);
    }
    gfx::occlusion_forget();
    gfx::ss_reset_surfaces();
}
