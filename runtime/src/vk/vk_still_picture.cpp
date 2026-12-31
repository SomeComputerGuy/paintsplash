#include <atomic>
#include <chrono>
#include <mutex>
#include <thread>

#include "../dynres_core.h"
#include "../gx2/gx2_cmd.h"
#include "runtime.h"
#include "still_picture.h"
#include "vk.h"

namespace gfx {
extern uint64_t g_draws_left_out;
void flush();
void close_still_picture();
void drop_still_window();
bool target_scales(const Surface* s);
}  // namespace gfx

namespace still_picture {
namespace {

using namespace gfx;
using Clock = std::chrono::steady_clock;

struct Kept {
    Surface* of;
    Image copy;
};
std::vector<Kept> g_kept;
std::atomic<bool> g_on{false};
bool g_began = false, g_no_memory = false;
Times g_times;
dynres::BusyUnion g_busy;

void copy(Image& from, Image& to) {
    prepare(from, Use::COPY_SRC);
    prepare(to, Use::COPY_DST);
    std::vector<VkImageCopy> parts;
    for (uint32_t m = 0; m < from.mips; m++) {
        VkImageCopy c{};
        c.srcSubresource = c.dstSubresource = {from.aspect, m, 0, from.layers};
        c.extent = {std::max(1u, from.width >> m), std::max(1u, from.height >> m), std::max(1u, from.depth >> m)};
        parts.push_back(c);
    }
    vkCmdCopyImage(command_buffer(), from.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, to.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, (uint32_t)parts.size(), parts.data());
}

void drop_kept() {
    for (Kept& k : g_kept) retire_image(k.copy);
    g_kept.clear();
}

// Pictures the game draws only a part of, or reads before it draws them, still hold work of earlier pictures
bool keep_lasting() {
    uint64_t bytes = 0;
    std::vector<Surface*> lasting;
    for (auto& [addr, s] : R.surfaces) {
        const Image& img = s->img;
        if (!img.image || !s->gpuWritten || img.usedIn != R.picture || img.madeAnew) continue;
        if (s->lastWriteFrame != R.frame && !target_scales(s.get())) continue;
        lasting.push_back(s.get());
        bytes += image_bytes(img);
    }
    if (const int room = memory_room(); room >= 0 && room < memory_line() + (int)(bytes >> 20)) {
        LOG("[best] no memory to keep the picture: %llu MB, %d MB free, %d stay free", (unsigned long long)(bytes >> 20), room, memory_line());
        g_no_memory = true;
        return false;
    }
    for (Surface* s : lasting) {
        const Image& img = s->img;
        Image to;
        if (!create_image(to, img.type, img.viewType, img.format, img.width, img.height, img.depth, img.layers, img.mips, VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, false, s->isDepth, s->fmt.stencil)) {
            drop_kept();
            g_no_memory = true;
            return false;
        }
        g_kept.push_back({s, to});
    }
    for (Kept& k : g_kept) copy(k.of->img, k.copy);
    LOG("[best] the last picture is drawn again: %zu pictures kept (%llu KB)", g_kept.size(), (unsigned long long)(bytes >> 10));
    return true;
}

void bring_back() {
    for (Kept& k : g_kept) {
        bool there = false;
        for (auto& [addr, s] : R.surfaces) there |= s.get() == k.of;
        const Image& now = k.of->img;
        if (!there || !now.image || now.width != k.copy.width || now.height != k.copy.height || now.format != k.copy.format) {
            LOG("[best] a kept picture has no place any more");
            continue;
        }
        copy(k.copy, k.of->img);
        mark_gpu_written(k.of);
    }
    drop_kept();
}

void draw_during(uint32_t ms, void (*draw)()) {
    g_times = {};
    g_busy.take();
    const uint64_t leftOut = g_draws_left_out;
    const Clock::time_point began = Clock::now();
    Clock::time_point last = began;
    do {
        draw();
        close_still_picture();
        const Clock::time_point now = Clock::now();
        g_times.ms.push_back(std::chrono::duration<float, std::milli>(now - last).count());
        last = now;
    } while (last - began < std::chrono::milliseconds(ms));
    g_times.gpuMs = g_busy.take() / 1e6;
    g_times.whole = g_draws_left_out == leftOut;
    g_times.bytes = scaled_bytes();
    g_times.scale = resolution_scale();
}

}  // namespace

bool on() { return g_on.load(std::memory_order_relaxed); }

void gpu_interval(double startNs, double endNs) { g_busy.add(startNs, endNs); }

void serve(uint32_t what, uint32_t ms, void (*draw)()) {
    if (what == 0) {
        end_pass();
        g_no_memory = false;
        if (!(g_began = R.device && keep_lasting())) return;
        g_on = true;
        close_still_picture();
        return;
    }
    if (!g_began) return;
    if (what == 1) return draw_during(ms, draw);
    close_still_picture();
    draw();
    end_pass();
    bring_back();
    flush();
    drop_still_window();
    g_on = g_began = false;
    LOG("[best] the picture is as the game left it");
}

Begun begin() {
    if (!gx2::picture_kept()) return Begun::No;
    gx2::still_picture(0, 0);
    return g_began ? Begun::Yes : g_no_memory ? Begun::NoMemory : Begun::No;
}

Times draw_for(int ms) {
    gx2::still_picture(1, (uint32_t)ms);
    return std::move(g_times);
}

void end() {
    draw_for(0);  // the settings asked for last count from the next picture on
    // one by one: a menu drawn by the same thread gets its turn in between
    const Clock::time_point until = Clock::now() + std::chrono::seconds(5);
    while (!draw_for(0).whole && Clock::now() < until) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    gx2::still_picture(2, 0);
}

}  // namespace still_picture
