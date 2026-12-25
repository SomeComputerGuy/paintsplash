#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <vector>

#include "../gx2/gx2.h"
#include "runtime.h"
#include "vk.h"

namespace gfx {
namespace {
struct Slot {
    VkQueryPool pool = VK_NULL_HANDLE;
    uint32_t index = 0;
};
struct Count {
    uint32_t id;
    double pixels = 0;
};
constexpr uint32_t kSlots = 64;
std::vector<Slot> g_clean, g_dirty;
std::vector<std::shared_ptr<Count>> g_open;
Slot g_ready, g_running;
double g_scale = 1;

bool precise() {
    static const bool on = [] {
        if (!R.features.occlusionQueryPrecise)
            LOG("[vk] this GPU does not count the pixels of occlusion queries: the game gets 1 for each");
        return R.features.occlusionQueryPrecise == VK_TRUE;
    }();
    return on;
}

void refill_clean(bool needOne) {
    VkCommandBuffer cb = VK_NULL_HANDLE;
    if (!g_dirty.empty()) {
        cb = command_buffer();
        for (const Slot& s : g_dirty) {
            vkCmdResetQueryPool(cb, s.pool, s.index, 1);
            g_clean.push_back(s);
        }
        g_dirty.clear();
    }
    if (needOne && g_clean.empty()) {
        if (!cb) cb = command_buffer();
        VkQueryPoolCreateInfo ci{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
        ci.queryType = VK_QUERY_TYPE_OCCLUSION;
        ci.queryCount = kSlots;
        VkQueryPool pool;
        VK_CHECK(vkCreateQueryPool(R.device, &ci, nullptr, &pool));
        vkCmdResetQueryPool(cb, pool, 0, kSlots);
        for (uint32_t i = kSlots; i > 0; i--) g_clean.push_back({pool, i - 1});
    }
}

void prepare_now() {
    if (g_ready.pool || g_open.empty()) return;
    if (!g_clean.empty()) {
        g_ready = g_clean.back();
        g_clean.pop_back();
        return;
    }
    end_pass();
    occlusion_prepare();
}
}  // namespace

void occlusion_prepare() {
    if (!g_dirty.empty() || (!g_ready.pool && !g_open.empty() && g_clean.empty()))
        refill_clean(!g_ready.pool && !g_open.empty());
    if (g_ready.pool || g_open.empty()) return;
    g_ready = g_clean.back();
    g_clean.pop_back();
}

void occlusion_draw(float scale) {
    if (g_open.empty() || g_running.pool || !g_ready.pool) return;
    g_running = g_ready;
    g_ready = {};
    g_scale = scale;
    vkCmdBeginQuery(R.cmd, g_running.pool, g_running.index, VK_QUERY_CONTROL_PRECISE_BIT);
}

void occlusion_pause() {
    if (!g_running.pool) return;
    vkCmdEndQuery(R.cmd, g_running.pool, g_running.index);
    on_complete([slot = g_running, open = g_open, scale = g_scale] {
        uint64_t n = 0;
        if (vkGetQueryPoolResults(R.device, slot.pool, slot.index, 1, sizeof n, &n, sizeof n, VK_QUERY_RESULT_64_BIT) == VK_SUCCESS)
            for (auto& c : open) c->pixels += (double)n / scale;
        g_dirty.push_back(slot);
    });
    g_running = {};
}

bool g_occlusion_asked = false;

void occlusion_begin(uint32_t id) {
    if (!precise()) return;
    occlusion_pause();
    std::erase_if(g_open, [=](auto& c) { return c->id == id; });
    g_open.push_back(std::make_shared<Count>(Count{id}));
    prepare_now();
}

bool occlusion_end(uint32_t id, std::function<void(uint64_t)> done) {
    if (!precise()) {
        done(1);
        return true;
    }
    auto it = std::find_if(g_open.begin(), g_open.end(), [=](auto& c) { return c->id == id; });
    if (it == g_open.end()) return false;
    occlusion_pause();
    command_buffer();
    on_complete([c = *it, done = std::move(done)] { done((uint64_t)std::llround(c->pixels)); });
    g_open.erase(it);
    prepare_now();
    return true;
}

void occlusion_forget() {
    occlusion_pause();
    if (g_ready.pool) {
        g_clean.push_back(g_ready);
        g_ready = {};
    }
    g_open.clear();
}

}  // namespace gfx
