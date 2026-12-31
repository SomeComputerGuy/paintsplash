#include <algorithm>
#include <atomic>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "frame_log.h"
#include "runtime.h"
#include "still_picture.h"
#include "vk.h"

namespace gfx {
namespace {

constexpr uint32_t kQueries = 1024;
constexpr uint64_t kEvery = 10, kSamples = 30;

struct Pass {
    uint32_t begin, end;  // query indices
    std::string label;
    uint32_t draws, firstPs, lastPs;
    bool op;      // a transfer or compute command outside the render passes (prof_op)
};
struct CmdProf {
    VkQueryPool pool = VK_NULL_HANDLE;
    bool passesTimed = false, still = false;
    uint32_t used = 0;
    uint32_t cmdBegin = 0;
    std::vector<Pass> passes;
};

struct Stat {
    double ns = 0;
    uint64_t count = 0, draws = 0;
};

bool g_on = false;
std::atomic<bool> g_checked{false}, g_timestamps{false};
double g_period = 1;  // ns per tick
uint64_t g_mask = ~0ull;
std::vector<VkQueryPool> g_free[2];
bool g_sampled = false;
uint64_t g_since = 0;
std::shared_ptr<CmdProf> g_cur;
int g_open = -1;  // index in g_cur->passes of the open pass
std::map<std::string, Stat> g_stats;
std::map<std::string, uint32_t> g_seen;
double g_busy_ns = 0, g_pass_ns = 0, g_op_ns = 0;
uint64_t g_pass_count = 0, g_op_count = 0;
uint64_t g_last_end = 0;  // end of the previous command buffer (ticks)
double g_gap_ns = 0;
uint64_t g_frames = 0;
using Span = std::pair<uint64_t, uint64_t>;
std::deque<Span> g_busy_at, g_gap_at;

constexpr uint32_t kShownSlots = 12;
struct Shown {
    Span at;
    std::string label;
};
VkQueryPool g_shown_pool = VK_NULL_HANDLE;
std::string g_shown_label[kShownSlots];
std::mutex g_shown_mutex;
std::vector<Shown> g_shown;

void keep_span(std::deque<Span>& in, uint64_t from, uint64_t to) {
    in.push_back({from, to});
    if (in.size() > 256) in.pop_front();
}
double shared_ns(const std::deque<Span>& with, const Span& s) {
    uint64_t sum = 0;
    for (const Span& w : with) sum += std::max(std::min(w.second, s.second), std::max(w.first, s.first)) - std::max(w.first, s.first);
    return sum * g_period;
}

bool on() {
    if (!g_checked) {
        g_on = getenv("PAINTSPLASH_GPU_PROFILE") != nullptr && R.props.limits.timestampPeriod > 0;
        uint32_t n = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(R.pd, &n, nullptr);
        std::vector<VkQueueFamilyProperties> qf(n);
        vkGetPhysicalDeviceQueueFamilyProperties(R.pd, &n, qf.data());
        uint32_t bits = R.queueFamily < n ? qf[R.queueFamily].timestampValidBits : 0;
        if (g_on && !bits) g_on = false;
        g_timestamps = bits && R.props.limits.timestampPeriod > 0;
        g_mask = bits >= 64 ? ~0ull : ((1ull << bits) - 1);
        g_period = R.props.limits.timestampPeriod;
        if (getenv("PAINTSPLASH_GPU_PROFILE"))
            LOG("[gpuprof] %s (timestamp bits %u, period %.2f ns)", g_on ? "on" : "unavailable", bits, g_period);
        g_checked = true;
    }
    return g_on;
}

// timestamps at the command buffers' start and end: for the profile, dynamic resolution or still_picture.h
bool timing() { return on() || (g_timestamps && (dynamic_resolution_on() || platform::detailed_log() || still_picture::on())); }
bool passes_timed() { return g_cur && g_cur->passesTimed; }
uint32_t pool_queries(const CmdProf& p) { return p.passesTimed ? kQueries : 2; }

const char* fmt_name(VkFormat f) {
    switch (f) {
    case VK_FORMAT_R8G8B8A8_UNORM: return "RGBA8";
    case VK_FORMAT_R8G8B8A8_SRGB: return "RGBA8s";
    case VK_FORMAT_B8G8R8A8_UNORM: return "BGRA8";
    case VK_FORMAT_R16G16B16A16_SFLOAT: return "RGBA16F";
    case VK_FORMAT_B10G11R11_UFLOAT_PACK32: return "R11G11B10F";
    case VK_FORMAT_A2B10G10R10_UNORM_PACK32: return "RGB10A2";
    case VK_FORMAT_R8_UNORM: return "R8";
    case VK_FORMAT_R8G8_UNORM: return "RG8";
    case VK_FORMAT_R16_SFLOAT: return "R16F";
    case VK_FORMAT_R16G16_SFLOAT: return "RG16F";
    case VK_FORMAT_R32_SFLOAT: return "R32F";
    case VK_FORMAT_D16_UNORM: return "D16";
    case VK_FORMAT_D32_SFLOAT: return "D32";
    case VK_FORMAT_D24_UNORM_S8_UINT: return "D24S8";
    case VK_FORMAT_D32_SFLOAT_S8_UINT: return "D32S8";
    default: return nullptr;
    }
}

uint32_t query(VkPipelineStageFlagBits stage) {
    if (!g_cur || g_cur->used >= pool_queries(*g_cur)) return UINT32_MAX;
    uint32_t q = g_cur->used++;
    vkCmdWriteTimestamp(R.cmd, stage, g_cur->pool, q);
    return q;
}

void begin_timed(std::string label, bool op) {
    if (g_cur->used + 4 > kQueries) return;
    g_cur->passes.push_back({query(VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT), UINT32_MAX, std::move(label), 0, 0, 0, op});
    g_open = (int)g_cur->passes.size() - 1;
}

void number(std::string& label) {
    const uint32_t n = ++g_seen[label];
    if (n > 1) label += n > 4 ? " #5+" : " #" + std::to_string(n);
}

// the GPU has finished the command buffer: read its timestamps and add them up
void collect(const std::shared_ptr<CmdProf>& p) {
    std::vector<uint64_t> t(p->used);
    if (p->used &&
        vkGetQueryPoolResults(R.device, p->pool, 0, p->used, t.size() * 8, t.data(), 8, VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
        auto at = [&](uint32_t q) { return t[q] & g_mask; };
        uint64_t first = at(p->cmdBegin), last = at(p->used - 1);
        if (last > first) {
            const double busy = (last - std::min(last, std::max(first, g_last_end))) * g_period;
            if (p->passesTimed) {
                g_busy_ns += busy;
                keep_span(g_busy_at, std::min(last, std::max(first, g_last_end)), last);
            }
            frame_log::g_gpu += (int64_t)busy;
            // dynamic resolution: only time no earlier command buffer covered (the next one's start
            // timestamp can come while the GPU still works on the previous one: the sum went past 100%)
            if (p->still) still_picture::gpu_interval(first * g_period, last * g_period);
            else dynres_gpu_interval(first * g_period, last * g_period);
        }
        if (p->passesTimed && g_last_end && first > g_last_end) {
            g_gap_ns += (first - g_last_end) * g_period;
            keep_span(g_gap_at, g_last_end, first);
        }
        g_last_end = last;
        for (const Pass& ps : p->passes) {
            if (ps.end == UINT32_MAX || ps.begin == UINT32_MAX || at(ps.end) < at(ps.begin)) continue;
            double ns = (at(ps.end) - at(ps.begin)) * g_period;
            Stat& s = g_stats[ps.label];
            s.ns += ns;
            s.count++;
            s.draws += ps.draws;
            (ps.op ? g_op_ns : g_pass_ns) += ns;
            (ps.op ? g_op_count : g_pass_count)++;
        }
    }
    g_free[p->passesTimed].push_back(p->pool);
}

}  // namespace

// a command buffer was begun (vk_device.cpp)
void prof_cmd_begin() {
    if (!timing()) return;
    g_cur = std::make_shared<CmdProf>();
    g_cur->passesTimed = g_on || g_sampled;
    g_cur->still = still_picture::on();
    auto& unused = g_free[g_cur->passesTimed];
    if (!unused.empty()) {
        g_cur->pool = unused.back();
        unused.pop_back();
    } else {
        VkQueryPoolCreateInfo qi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        qi.queryType = VK_QUERY_TYPE_TIMESTAMP;
        qi.queryCount = pool_queries(*g_cur);
        VK_CHECK(vkCreateQueryPool(R.device, &qi, nullptr, &g_cur->pool));
    }
    vkCmdResetQueryPool(R.cmd, g_cur->pool, 0, pool_queries(*g_cur));
    g_cur->cmdBegin = query(VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT);
    g_open = -1;
    std::shared_ptr<CmdProf> p = g_cur;
    on_complete([p] { collect(p); });
}

// before vkEndCommandBuffer
void prof_cmd_end() {
    if (!g_cur) return;
    query(VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
    g_cur.reset();
}

// a game render pass begins: its attachments describe it
void prof_pass_begin(uint32_t w, uint32_t h, const VkFormat* colors, uint32_t nColors, VkFormat depth, uint32_t addr) {
    if (!passes_timed()) return;
    std::string label = std::to_string(w) + "x" + std::to_string(h);
    for (uint32_t i = 0; i < nColors; i++) {
        const char* n = fmt_name(colors[i]);
        label += std::string(i ? "+" : " ") + (n ? n : std::to_string((int)colors[i]));
    }
    if (depth) {
        const char* n = fmt_name(depth);
        label += std::string(" depth ") + (n ? n : std::to_string((int)depth));
    }
    char at[16];
    snprintf(at, sizeof at, " @%08X", addr);
    begin_timed(label + at, false);
}

// a draw with this pixel shader (guest address) was recorded
void prof_draw(uint32_t ps) {
    if (!passes_timed() || g_open < 0) return;
    Pass& p = g_cur->passes[g_open];
    if (!p.draws++) p.firstPs = ps;
    p.lastPs = ps;
}

// the open game render pass ended
void prof_pass_end() {
    if (!passes_timed() || g_open < 0) return;
    Pass& p = g_cur->passes[g_open];
    p.end = query(VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
    if (p.draws && p.draws <= 2) {  // full-screen effects: one kind per pixel shader
        char b[24];
        snprintf(b, sizeof b, p.firstPs == p.lastPs ? " ps %08X" : " ps %08X %08X", p.firstPs, p.lastPs);
        p.label += b;
    }
    number(p.label);
    g_open = -1;
}

static const char* g_name = nullptr;
static uint32_t g_name_addr = 0;
ProfName::ProfName(const char* name, uint32_t addr) : before(std::exchange(g_name, name)), beforeAddr(std::exchange(g_name_addr, addr)) {}
ProfName::~ProfName() { g_name = before, g_name_addr = beforeAddr; }

// a transfer or compute command outside the render passes (vk_record.cpp wrappers): timed on its own
void prof_op_begin(VkCommandBuffer cmd, const char* kind, uint32_t w, uint32_t h) {
    if (cmd != R.cmd || !passes_timed() || g_open >= 0) return;
    std::string label = std::string("[") + kind + "]";
    if (w) label += " " + std::to_string(w) + "x" + std::to_string(h);
    if (g_name) label += std::string(" ") + g_name;
    if (char at[16]; g_name_addr) snprintf(at, sizeof at, " @%08X", g_name_addr), label += at;
    number(label);
    begin_timed(std::move(label), true);
}
void prof_op_end(VkCommandBuffer cmd) {
    if (cmd != R.cmd || !passes_timed() || g_open < 0 || !g_cur->passes[g_open].op) return;
    g_cur->passes[g_open].end = query(VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
    g_open = -1;
}

bool prof_timed() { return g_on || g_sampled; }

void prof_shown_begin(VkCommandBuffer cmd, uint32_t slot, bool timed, const char* kind, uint32_t w, uint32_t h) {
    std::string& label = g_shown_label[slot];
    if (!label.empty()) {
        uint64_t t[2];
        if (vkGetQueryPoolResults(R.device, g_shown_pool, 2 * slot, 2, sizeof t, t, 8, VK_QUERY_RESULT_64_BIT) == VK_SUCCESS) {
            std::lock_guard<std::mutex> lk(g_shown_mutex);
            g_shown.push_back({{t[0] & g_mask, t[1] & g_mask}, std::move(label)});
        }
        label.clear();
    }
    if (!timed) return;
    if (!g_shown_pool) {
        VkQueryPoolCreateInfo qi{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        qi.queryType = VK_QUERY_TYPE_TIMESTAMP;
        qi.queryCount = 2 * kShownSlots;
        VK_CHECK(vkCreateQueryPool(R.device, &qi, nullptr, &g_shown_pool));
    }
    label = std::string("[") + kind + "] " + std::to_string(w) + "x" + std::to_string(h) + " to the display";
    vkCmdResetQueryPool(cmd, g_shown_pool, 2 * slot, 2);
    vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, g_shown_pool, 2 * slot);
}
void prof_shown_end(VkCommandBuffer cmd, uint32_t slot) {
    if (!g_shown_label[slot].empty()) vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, g_shown_pool, 2 * slot + 1);
}

static void add_shown() {
    std::lock_guard<std::mutex> lk(g_shown_mutex);
    std::erase_if(g_shown, [](const Shown& s) {
        if (s.at.second >= g_last_end) return false;
        if (s.at.second <= s.at.first) return true;
        const double ns = (s.at.second - s.at.first) * g_period;
        Stat& stat = g_stats[s.label];
        stat.ns += ns;
        stat.count++;
        g_op_ns += ns;
        g_op_count++;
        g_busy_ns += ns - shared_ns(g_busy_at, s.at);
        g_gap_ns -= shared_ns(g_gap_at, s.at);
        return true;
    });
}

// the GPU can time command buffers (dynamic resolution needs it)
bool gpu_timestamps() {
    on();
    return g_timestamps;
}
bool dynamic_resolution_possible() { return !g_checked || g_timestamps; }

static void report() {
    const double f = (double)g_frames, all = g_busy_ns / 1e6 / f, passes = g_pass_ns / 1e6 / f, ops = g_op_ns / 1e6 / f;
    LOG("[gpuprof] %llu frames: GPU busy %.2f ms/frame (game passes %.2f in %.0f, other commands %.2f in %.0f, between them %.2f), idle between submissions %.2f ms/frame",
        (unsigned long long)g_frames, all, passes, g_pass_count / f, ops, g_op_count / f, all - passes - ops, g_gap_ns / 1e6 / f);
    std::vector<std::pair<std::string, Stat>> order(g_stats.begin(), g_stats.end());
    std::sort(order.begin(), order.end(), [](auto& a, auto& b) { return a.second.ns > b.second.ns; });
    for (size_t k = 0; k < order.size() && k < 48; k++) {
        const Stat& s = order[k].second;
        if (s.ns / 1e6 / f < 0.01) break;
        LOG("[gpuprof]   %6.2f ms/frame  %5.1f passes/frame  %6.0f draws/frame  %s", s.ns / 1e6 / f, s.count / f, s.draws / f, order[k].first.c_str());
    }
}

static void forget() {
    g_stats.clear();
    g_busy_ns = g_pass_ns = g_op_ns = g_gap_ns = 0;
    g_pass_count = g_op_count = 0;
    g_frames = 0;
}

void prof_frame() {
    g_seen.clear();
    add_shown();
    if (g_on) {
        if (++g_frames < 150) return;
        report();
        return forget();
    }
    if (g_sampled) g_frames++;
    g_sampled = false;
    if (!platform::detailed_log() || !gpu_timestamps()) {
        g_since = 0;
        if (g_frames) forget();
        return;
    }
    if (++g_since % kEvery) return;
    if (g_frames >= kSamples) {
        report();
        forget();
    }
    g_sampled = true;
}

}  // namespace gfx
