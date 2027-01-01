// Vulkan renderer: device, submission, transient memory, image layouts, presentation into the
// Android window, clears, copies and debug image dumps.
#include "frame_log.h"
#include "vk.h"

#if defined(__aarch64__) && defined(__ANDROID__)
#include <adrenotools/driver.h>
#endif
#include <dlfcn.h>
#include <sys/stat.h>
#include <zlib.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <filesystem>
#include <set>
#include <shared_mutex>
#include <span>
#include <string>
#include <thread>
#include <utility>

#include "card_layout.h"
#include "cut_top.h"
#include "../fast_scene.h"
#include "drc_arrival.h"
#include "native_window.h"
#include "first_picture.h"
#include "game_state.h"
#include "../last_pictures.h"
#include "gx2/gx2.h"
#include "hdr.h"
#include "looks.h"
#include "fg_pace.h"
#include "lsfg.h"
#include "reproj.h"
#include "deep_thread.h"
#include "platform.h"
#include "native_rate.h"
#include "runtime.h"
#include "savestate.h"
#include "vk.h"
#include "vk_window.h"
#include "../../third_party/paintsplash_vk/bc_decoder_choice.h"
#include "vk_background_checkpoint.h"
#include "vk_compile_journal.h"
#include "vk_spirv_cache.h"
#include "vk_vsync.h"

namespace gfx {
Renderer R;
namespace { void count_present(); }

const char* backend_name() { return "Vulkan"; }
uint64_t current_frame() { return R.frame; }

// ---------------------------------------------------------------- transient memory
// Per-draw data comes from large host-visible buffers recycled once the GPU is done with them
// (Android GPUs can't import guest memory).
namespace {
struct Chunk {
    VkBuffer buf = VK_NULL_HANDLE;
    VmaAllocation alloc = nullptr;
    uint8_t* ptr = nullptr;
    VkDeviceSize size = 0;
};
constexpr VkDeviceSize kFirstChunk = 2ull << 20, kNextChunk = 4ull << 20;
std::vector<Chunk*> g_chunk_free, g_chunk_used;
Chunk* g_chunk_cur = nullptr;
VkDeviceSize g_chunk_pos = 0;

Chunk* new_chunk(VkDeviceSize size) {
    auto* c = new Chunk();
    c->size = size;
    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bi.size = size;
    // storage: the GPU texture decoder reads its input and writes its output here (vk_surfaces.cpp)
    bi.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT |
               VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    VmaAllocationCreateInfo ai{};
    ai.usage = VMA_MEMORY_USAGE_AUTO;
    // cached memory where the device has it coherent (mobile GPUs share memory with the CPU): draws
    // compare guest data with what earlier draws already copied here (vk_draw.cpp, copy_deduped)
    ai.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    ai.requiredFlags = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;  // written without explicit flushes
    ai.preferredFlags = VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
    VmaAllocationInfo info{};
    VK_CHECK(vmaCreateBuffer(R.vma, &bi, &ai, &c->buf, &c->alloc, &info));
    c->ptr = (uint8_t*)info.pMappedData;
    VkMemoryPropertyFlags mf = 0;
    vmaGetAllocationMemoryProperties(R.vma, c->alloc, &mf);
    static bool logged = false;
    if (!logged) {
        logged = true;
        R.uploadCached = (mf & VK_MEMORY_PROPERTY_HOST_CACHED_BIT) != 0;
        LOG("[vk] transient upload memory: %s", R.uploadCached ? "cached (copies deduplicated)" : "uncached");
    }
    return c;
}

// descriptor pools, retired with the submission that used their sets
std::vector<VkDescriptorPool> g_pool_free, g_pool_used;
VkDescriptorPool g_pool_cur = VK_NULL_HANDLE;
}  // namespace

void drop_descriptor_sets();
void drop_descriptor_sets_now();

static void trim_upload_chunks() {
    const VkDeviceSize usual = low_memory() ? kNextChunk : 32ull << 20, keep = 4 * usual;
    if (R.frame % 300) return;
    std::sort(g_chunk_free.begin(), g_chunk_free.end(), [](const Chunk* a, const Chunk* b) { return a->size < b->size; });
    std::vector<Chunk*> doomed;
    VkDeviceSize bytes = 0, held = 0;
    for (const Chunk* c : g_chunk_free) held += c->size;
    while (!g_chunk_free.empty() && (held > keep || g_chunk_free.back()->size > usual)) {
        Chunk* c = g_chunk_free.back();
        held -= c->size;
        g_chunk_free.pop_back();
        bytes += c->size;
        doomed.push_back(c);
    }
    if (!doomed.empty()) {
        drop_descriptor_sets();
        on_complete([doomed] {
            for (Chunk* c : doomed) {
                vmaDestroyBuffer(R.vma, c->buf, c->alloc);
                delete c;
            }
        });
        LOG("[vk] gave back %zu upload chunks (%llu MB)", doomed.size(), (unsigned long long)(bytes >> 20));
    }
}

Upload upload_alloc(VkDeviceSize size, VkDeviceSize align) {
    align = std::max<VkDeviceSize>(align, 4);
    VkDeviceSize start = g_chunk_cur ? (g_chunk_pos + align - 1) & ~(align - 1) : 0;
    if (!g_chunk_cur || start + size > g_chunk_cur->size) {
        if (g_chunk_cur) g_chunk_used.push_back(g_chunk_cur);
        VkDeviceSize want = std::max(g_chunk_used.empty() ? kFirstChunk : kNextChunk, size);
        g_chunk_cur = nullptr;
        size_t best = g_chunk_free.size();
        for (size_t i = 0; i < g_chunk_free.size(); i++)
            if (g_chunk_free[i]->size >= want && (best == g_chunk_free.size() || g_chunk_free[i]->size < g_chunk_free[best]->size)) best = i;
        if (best < g_chunk_free.size()) {
            g_chunk_cur = g_chunk_free[best];
            g_chunk_free.erase(g_chunk_free.begin() + best);
        }
        if (!g_chunk_cur) g_chunk_cur = new_chunk(want);
        start = 0;
    }
    g_chunk_pos = start + size;
    return Upload{g_chunk_cur->buf, start, g_chunk_cur->ptr + start};
}

Upload upload(const void* data, VkDeviceSize size, VkDeviceSize align) {
    Upload u = upload_alloc(size, align);
    memcpy(u.ptr, data, size);
    return u;
}


VkDescriptorSet alloc_descriptor_set(VkDescriptorSetLayout layout) {
    for (int attempt = 0; attempt < 2; attempt++) {
        if (!g_pool_cur) {
            if (!g_pool_free.empty()) {
                g_pool_cur = g_pool_free.back();
                g_pool_free.pop_back();
            } else {
                VkDescriptorPoolSize sizes[] = {{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 8192},
                                                {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 8192},
                                                {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, 8192},
                                                {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2048}};
                VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
                pi.maxSets = 2048;
                pi.poolSizeCount = 4;
                pi.pPoolSizes = sizes;
                VK_CHECK(vkCreateDescriptorPool(R.device, &pi, nullptr, &g_pool_cur));
            }
        }
        VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        ai.descriptorPool = g_pool_cur;
        ai.descriptorSetCount = 1;
        ai.pSetLayouts = &layout;
        VkDescriptorSet set = VK_NULL_HANDLE;
        if (vkAllocateDescriptorSets(R.device, &ai, &set) == VK_SUCCESS) return set;
        g_pool_used.push_back(g_pool_cur);  // full
        g_pool_cur = VK_NULL_HANDLE;
    }
    fatal("cannot allocate a descriptor set");
}

// ---------------------------------------------------------------- submission
namespace {
struct InFlight {
    VkFence fence;
    VkCommandBuffer cmd;
    std::vector<Chunk*> chunks;
    std::vector<VkDescriptorPool> pools;
    std::vector<std::function<void()>> done;
};
std::deque<InFlight> g_inflight;
std::vector<std::function<void()>> g_pending_done;
std::vector<VkFence> g_fence_free;
std::vector<VkCommandBuffer> g_cmd_free;
uint32_t g_draws_since_commit_ = 0;
constexpr uint32_t kDrawsPerSubmit = 1024, kDrawsForIdleGpu = 80;

void retire(InFlight& f) {
    for (auto& fn : f.done) fn();
    for (Chunk* c : f.chunks) g_chunk_free.push_back(c);
    for (VkDescriptorPool p : f.pools) {
        vkResetDescriptorPool(R.device, p, 0);
        g_pool_free.push_back(p);
    }
    vkResetFences(R.device, 1, &f.fence);
    g_fence_free.push_back(f.fence);
    vkResetCommandBuffer(f.cmd, 0);
    g_cmd_free.push_back(f.cmd);
}

struct HandOver {
    VkSwapchainKHR swapchain = VK_NULL_HANDLE;
    uint32_t image = 0, timingId = 0;
    VkSemaphore drawn = VK_NULL_HANDLE;
    uint64_t shownId = 0;
    int64_t desired = 0;
};
VkResult hand_over(const HandOver& p, const VkSubmitInfo* drawing = nullptr, VkFence fence = VK_NULL_HANDLE) {
    VkPresentInfoKHR pi{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    pi.waitSemaphoreCount = 1;
    pi.pWaitSemaphores = &p.drawn;
    pi.swapchainCount = 1;
    pi.pSwapchains = &p.swapchain;
    pi.pImageIndices = &p.image;
    const VkPresentTimeGOOGLE when{p.timingId, (uint64_t)(p.desired ? p.desired - native_window::slept() : 0)};
    const VkPresentTimesInfoGOOGLE times{VK_STRUCTURE_TYPE_PRESENT_TIMES_INFO_GOOGLE, nullptr, 1, &when};
    if (p.timingId) pi.pNext = &times;
    const VkPresentIdKHR shown{VK_STRUCTURE_TYPE_PRESENT_ID_KHR, pi.pNext, 1, &p.shownId};
    if (p.shownId) pi.pNext = &shown;
    std::lock_guard<std::mutex> sl(R.swapchainMutex);
    std::lock_guard<std::mutex> lk(R.queueMutex);
    if (drawing) VK_CHECK(vkQueueSubmit(R.queue, 1, drawing, fence));
    return vkQueuePresentKHR(R.queue, &pi);
}

// With deferred recording, the render thread owns transient allocations until it seals a stream.
// The record thread then records/submits that stream and returns the allocations only after its GPU
// fence signals. Completion callbacks remain on the render thread because they mutate renderer caches.
struct RecordJob {
    uint64_t id = 0;
    uint64_t presentId = 0, after = 0;
    bool countPresent = false;
    rec::Stream stream;
    std::vector<VkSemaphore> waits, signals;
    HandOver picture;
    std::atomic<VkResult>* presentFailed = nullptr;
    VkFence frameEnd = VK_NULL_HANDLE;
    std::vector<Chunk*> chunks;
    std::vector<VkDescriptorPool> pools;
    std::vector<std::function<void()>> done;
};
struct RecordDone {
    uint64_t id = 0;
    std::vector<Chunk*> chunks;
    std::vector<VkDescriptorPool> pools;
    std::vector<std::function<void()>> done;
};
struct RecordFlight {
    RecordJob job;
    VkFence fence = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
};
std::mutex g_record_mutex;
std::condition_variable g_record_cv;
std::deque<RecordJob> g_record_jobs;
std::deque<RecordDone> g_record_done;
uint64_t g_record_next_id = 0, g_record_submitted_id = 0, g_record_finished_id = 0, g_record_complete_id = 0;
uint64_t g_record_present_next = 0, g_record_present_done = 0;
std::chrono::steady_clock::time_point g_record_submitted_at[128];
std::atomic<uint64_t> g_record_cpu_ns{0}, g_record_stream_bytes{0}, g_record_streams{0};

uint64_t thread_cpu_ns() {
    timespec ts{};
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
    return uint64_t(ts.tv_sec) * 1000000000ull + ts.tv_nsec;
}

void submit_frame_end(VkFence f);
void wait_for_gpu(VkFence f, uint64_t record, int64_t sent);
void start_frame_waiter();

void record_thread_main() {
    platform::set_thread_name("GX2 record");
    platform::set_record_priority();
    std::deque<RecordFlight> flights;
    std::vector<VkFence> fences;
    std::vector<VkCommandBuffer> commands;
    for (;;) {
        RecordJob job;
        {
            std::unique_lock<std::mutex> lk(g_record_mutex);
            if (g_record_jobs.empty()) {
                g_record_cv.wait(lk, [&] {
                    return !g_record_jobs.empty() || (!flights.empty() && g_record_finished_id >= flights.front().job.id);
                });
            }
            if (!g_record_jobs.empty()) {
                job = std::move(g_record_jobs.front());
                g_record_jobs.pop_front();
            }
        }
        if (job.picture.swapchain) {
            {
                std::unique_lock<std::mutex> lk(g_record_mutex);
                g_record_cv.wait(lk, [&] { return g_record_finished_id >= job.after; });
            }
            const VkResult r = hand_over(job.picture);
            if ((r == VK_ERROR_OUT_OF_DATE_KHR || r == VK_ERROR_SURFACE_LOST_KHR) && job.presentFailed)
                job.presentFailed->store(r, std::memory_order_release);
            else if (VkResult none = VK_SUCCESS; r == VK_SUBOPTIMAL_KHR && job.presentFailed)
                job.presentFailed->compare_exchange_strong(none, r);
            if (job.countPresent) count_present();
            {
                std::lock_guard<std::mutex> lk(g_record_mutex);
                g_record_present_done = job.presentId;
            }
            g_record_cv.notify_all();
        } else if (job.frameEnd) {
            submit_frame_end(job.frameEnd);
            {
                std::lock_guard<std::mutex> lk(g_record_mutex);
                g_record_present_done = job.presentId;
            }
            g_record_cv.notify_all();
        } else if (job.id) {
            const bool counts = platform::detailed_log();
            const uint64_t cpu0 = counts ? thread_cpu_ns() : 0;
            VkCommandBuffer cmd;
            if (!commands.empty()) {
                cmd = commands.back();
                commands.pop_back();
            } else {
                VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
                ai.commandPool = R.cmdPool;
                ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
                ai.commandBufferCount = 1;
                VK_CHECK(vkAllocateCommandBuffers(R.device, &ai, &cmd));
            }
            VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
            bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            VK_CHECK(vkBeginCommandBuffer(cmd, &bi));
            size_t streamBytes = job.stream.data.size();
            rec::replay(job.stream, cmd);
            rec::recycle(std::move(job.stream));
            VK_CHECK(vkEndCommandBuffer(cmd));
            VkFence fence;
            if (!fences.empty()) {
                fence = fences.back();
                fences.pop_back();
            } else {
                VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
                VK_CHECK(vkCreateFence(R.device, &fi, nullptr, &fence));
            }
            VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
            const std::vector<VkPipelineStageFlags> stages(job.waits.size(), VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
            si.commandBufferCount = 1;
            si.pCommandBuffers = &cmd;
            si.waitSemaphoreCount = (uint32_t)job.waits.size();
            si.pWaitSemaphores = job.waits.data();
            si.pWaitDstStageMask = stages.data();
            si.signalSemaphoreCount = (uint32_t)job.signals.size();
            si.pSignalSemaphores = job.signals.data();
            {
                std::lock_guard<std::mutex> lk(R.queueMutex);
                VK_CHECK(vkQueueSubmit(R.queue, 1, &si, fence));
            }
            rec::crumbs_submitted();
            if (counts) {
                g_record_cpu_ns.fetch_add(thread_cpu_ns() - cpu0, std::memory_order_relaxed);
                g_record_stream_bytes.fetch_add(streamBytes, std::memory_order_relaxed);
                g_record_streams.fetch_add(1, std::memory_order_relaxed);
            }
            uint64_t id = job.id;
            flights.push_back(RecordFlight{std::move(job), fence, cmd});
            {
                std::lock_guard<std::mutex> lk(g_record_mutex);
                g_record_submitted_id = id;
                g_record_submitted_at[id % 128] = std::chrono::steady_clock::now();
            }
            g_record_cv.notify_all();
            wait_for_gpu(fence, id, 0);
        }
        while (!flights.empty()) {
            RecordFlight& f = flights.front();
            {
                std::unique_lock<std::mutex> lk(g_record_mutex);
                if (flights.size() > 16) g_record_cv.wait(lk, [&] { return g_record_finished_id >= f.job.id; });
                else if (g_record_finished_id < f.job.id) break;
            }
            RecordDone done;
            done.id = f.job.id;
            done.chunks = std::move(f.job.chunks);
            done.pools = std::move(f.job.pools);
            done.done = std::move(f.job.done);
            for (VkDescriptorPool p : done.pools) vkResetDescriptorPool(R.device, p, 0);
            vkResetFences(R.device, 1, &f.fence);
            vkResetCommandBuffer(f.cmd, 0);
            fences.push_back(f.fence);
            commands.push_back(f.cmd);
            flights.pop_front();
            {
                std::lock_guard<std::mutex> lk(g_record_mutex);
                g_record_complete_id = done.id;
                g_record_done.push_back(std::move(done));
            }
            g_record_cv.notify_all();
        }
    }
}

void start_record_thread() {
    static std::once_flag once;
    std::call_once(once, [] {
        start_frame_waiter();
        pthread_detach(platform::deep_thread(record_thread_main));
    });
}

void drain_record_done() {
    std::deque<RecordDone> done;
    {
        std::lock_guard<std::mutex> lk(g_record_mutex);
        done.swap(g_record_done);
    }
    for (auto& f : done) {
        for (auto& fn : f.done) fn();
        for (Chunk* c : f.chunks) g_chunk_free.push_back(c);
        for (VkDescriptorPool p : f.pools) g_pool_free.push_back(p);
    }
}

uint64_t enqueue_record(RecordJob job) {
    start_record_thread();
    std::unique_lock<std::mutex> lk(g_record_mutex);
    g_record_cv.wait(lk, [] { return g_record_next_id - g_record_complete_id < 16; });
    job.id = ++g_record_next_id;
    uint64_t id = job.id;
    g_record_jobs.push_back(std::move(job));
    lk.unlock();
    g_record_cv.notify_all();
    return id;
}

void enqueue_record_present(const HandOver& picture, uint64_t after, std::atomic<VkResult>* failed, bool count) {
    start_record_thread();
    RecordJob job;
    job.picture = picture;
    job.after = after;
    job.countPresent = count;
    job.presentFailed = failed;
    {
        std::lock_guard<std::mutex> lk(g_record_mutex);
        job.presentId = ++g_record_present_next;
        g_record_jobs.push_back(std::move(job));
    }
    g_record_cv.notify_all();
}

void enqueue_record_frame_end(VkFence f) {
    start_record_thread();
    RecordJob job;
    job.frameEnd = f;
    {
        std::lock_guard<std::mutex> lk(g_record_mutex);
        job.presentId = ++g_record_present_next;
        g_record_jobs.push_back(std::move(job));
    }
    g_record_cv.notify_all();
}

std::chrono::steady_clock::time_point wait_record_submitted(uint64_t id) {
    if (!id) return std::chrono::steady_clock::now();
    std::unique_lock<std::mutex> lk(g_record_mutex);
    g_record_cv.wait(lk, [=] { return g_record_submitted_id >= id; });
    return g_record_submitted_at[id % 128];
}

void wait_record_idle(bool drain = true) {
    uint64_t id, presentId;
    {
        std::lock_guard<std::mutex> lk(g_record_mutex);
        id = g_record_next_id;
        presentId = g_record_present_next;
    }
    if (id || presentId) {
        std::unique_lock<std::mutex> lk(g_record_mutex);
        g_record_cv.wait(lk, [=] { return g_record_complete_id >= id && g_record_present_done >= presentId; });
    }
    if (drain) drain_record_done();
}

// retire finished submissions; `wait` blocks for all of them
void poll(bool wait = false) {
    while (!g_inflight.empty()) {
        InFlight& f = g_inflight.front();
        if (wait) wait_fence(f.fence);
        else if (vkGetFenceStatus(R.device, f.fence) != VK_SUCCESS) break;
        InFlight done = std::move(f);
        g_inflight.pop_front();
        retire(done);
    }
}

uint64_t submit(std::vector<VkSemaphore> waits = {}, std::vector<VkSemaphore> signals = {}, bool goesOn = false) {
    end_pass();
    if (!R.cmd) {
        if (waits.empty() && signals.empty()) return 0;
        command_buffer();
    }
    prof_cmd_end();
    if (rec::enabled()) {
        RecordJob job;
        job.stream = rec::finish();
        job.waits = std::move(waits);
        job.signals = std::move(signals);
        R.cmd = VK_NULL_HANDLE;
        if (goesOn) return enqueue_record(std::move(job));
        if (g_chunk_cur) {
            g_chunk_used.push_back(g_chunk_cur);
            g_chunk_cur = nullptr;
        }
        job.chunks.swap(g_chunk_used);
        if (g_pool_cur) {
            g_pool_used.push_back(g_pool_cur);
            g_pool_cur = VK_NULL_HANDLE;
        }
        job.pools.swap(g_pool_used);
        job.done.swap(g_pending_done);
        g_draws_since_commit_ = 0;
        drain_record_done();
        return enqueue_record(std::move(job));
    }
    VK_CHECK(vkEndCommandBuffer(R.cmd));
    InFlight f;
    f.cmd = R.cmd;
    R.cmd = VK_NULL_HANDLE;
    if (!g_fence_free.empty()) {
        f.fence = g_fence_free.back();
        g_fence_free.pop_back();
    } else {
        VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        VK_CHECK(vkCreateFence(R.device, &fi, nullptr, &f.fence));
    }
    if (g_chunk_cur) {
        g_chunk_used.push_back(g_chunk_cur);
        g_chunk_cur = nullptr;
    }
    f.chunks.swap(g_chunk_used);
    if (g_pool_cur) {
        g_pool_used.push_back(g_pool_cur);
        g_pool_cur = VK_NULL_HANDLE;
    }
    f.pools.swap(g_pool_used);
    f.done.swap(g_pending_done);
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    const std::vector<VkPipelineStageFlags> stages(waits.size(), VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
    si.commandBufferCount = 1;
    si.pCommandBuffers = &f.cmd;
    si.waitSemaphoreCount = (uint32_t)waits.size();
    si.pWaitSemaphores = waits.data();
    si.pWaitDstStageMask = stages.data();
    si.signalSemaphoreCount = (uint32_t)signals.size();
    si.pSignalSemaphores = signals.data();
    {
        std::lock_guard<std::mutex> lk(R.queueMutex);
        VK_CHECK(vkQueueSubmit(R.queue, 1, &si, f.fence));
    }
    g_inflight.push_back(std::move(f));
    g_draws_since_commit_ = 0;
    // bound the work in flight (memory held by transient buffers)
    while (g_inflight.size() > 16) {
        wait_fence(g_inflight.front().fence);
        poll();
    }
    poll();
    return 0;
}
}  // namespace

static bool gpu_idle() {
    if (!rec::enabled()) return g_inflight.empty() || vkGetFenceStatus(R.device, g_inflight.back().fence) == VK_SUCCESS;
    std::lock_guard<std::mutex> lk(g_record_mutex);
    return g_record_finished_id >= g_record_next_id;
}

uint32_t& draws_since_commit() { return g_draws_since_commit_; }

VkCommandBuffer command_buffer() {
    if (R.cmd) return R.cmd;
    if (rec::enabled()) {
        drain_record_done();
        rec::begin();
        R.cmd = rec::virtual_command_buffer();
        R.cmdSerial++;
        prof_cmd_begin();
        return R.cmd;
    }
    if (!g_cmd_free.empty()) {
        R.cmd = g_cmd_free.back();
        g_cmd_free.pop_back();
    } else {
        VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ai.commandPool = R.cmdPool;
        ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        ai.commandBufferCount = 1;
        VK_CHECK(vkAllocateCommandBuffers(R.device, &ai, &R.cmd));
    }
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    VK_CHECK(vkBeginCommandBuffer(R.cmd, &bi));
    R.cmdSerial++;
    prof_cmd_begin();
    return R.cmd;
}

void on_complete(std::function<void()> fn) { g_pending_done.push_back(std::move(fn)); }

static struct WaitingCopy {
    const Image* to = nullptr;
    int64_t draws = 0;
} g_waiting_copy;

static bool copy_verdict_near() {
    return g_waiting_copy.to && g_waiting_copy.to->unreadCopy.commands == R.cmdSerial && (int64_t)g_draws_since_commit_ - g_waiting_copy.draws < 256;
}

void end_pass() {
    if (R.pass) {
        occlusion_pause();
        vkCmdEndRenderPass(R.cmd);
        prof_pass_end();
        R.pass = VK_NULL_HANDLE;
        occlusion_prepare();
        // submit work in chunks so the GPU starts while the frame is still being built (like the
        // hardware command processor), instead of all at once on swap
        static const bool chunked = getenv("PAINTSPLASH_NO_CHUNK") == nullptr;
        if (chunked && !copy_verdict_near() && (g_draws_since_commit_ >= kDrawsPerSubmit || (g_draws_since_commit_ >= kDrawsForIdleGpu && gpu_idle()))) submit();
    }
    for (auto& c : R.passColor) c = nullptr;
    R.passDepth = nullptr;
    R.passDepthRead = false;
}

void flush() { submit(); }

void wait_idle() {
    submit();
    if (rec::enabled()) wait_record_idle();
    else poll(true);
}

void draw_done(bool idle) {
    static const bool strict = getenv("PAINTSPLASH_STRICT_DRAWDONE") != nullptr;
    if (idle || strict) wait_idle();
    else submit();
    write_back_linear();
}

// ---------------------------------------------------------------- image layouts
static VkImageLayout layout_for(Use u, const Image& img) {
    switch (u) {
    case Use::SAMPLED: return VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    case Use::COLOR: return VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    case Use::DEPTH: return VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    case Use::DEPTH_READ: return VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_STENCIL_ATTACHMENT_OPTIMAL;
    case Use::COPY_SRC: return VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    case Use::COPY_DST: return VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    default: return VK_IMAGE_LAYOUT_GENERAL;
    }
}

static bool broad_barriers() {
    static const bool b = getenv("PAINTSPLASH_BROAD_BARRIERS") != nullptr;
    return b;
}
static VkPipelineStageFlags use_stages(Use u) {
    switch (u) {
    case Use::SAMPLED: return VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    case Use::COLOR: return VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    case Use::DEPTH: return VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    case Use::DEPTH_READ: return VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    case Use::COPY_SRC: case Use::COPY_DST: return VK_PIPELINE_STAGE_TRANSFER_BIT;
    default: return VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
    }
}
static VkAccessFlags use_writes(Use u) {
    switch (u) {
    case Use::COLOR: return VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    case Use::DEPTH: case Use::DEPTH_READ: return VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    case Use::COPY_DST: return VK_ACCESS_TRANSFER_WRITE_BIT;
    default: return 0;  // reads: an execution dependency is enough
    }
}
static VkAccessFlags use_accesses(Use u) {
    switch (u) {
    case Use::SAMPLED: return VK_ACCESS_SHADER_READ_BIT;
    case Use::COLOR: return VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    case Use::DEPTH: return VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    case Use::DEPTH_READ: return VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT;
    case Use::COPY_SRC: return VK_ACCESS_TRANSFER_READ_BIT;
    case Use::COPY_DST: return VK_ACCESS_TRANSFER_WRITE_BIT;
    default: return 0;
    }
}

static void record_pending_clear(Image& img);
static void transition(Image& img, Use use, VkPipelineStageFlags readStages);

void prepare(Image& img, Use use) { transition(img, use, use == Use::SAMPLED ? use_stages(Use::SAMPLED) : 0); }

void prepare_read(Image& img, VkPipelineStageFlags stages) {
    transition(img, Use::SAMPLED, stages);
}

static std::vector<KeptImage*> g_kept;

uint64_t g_keeps = 0;
void keep_later(KeptImage& k, Image& from, const char* name, std::vector<VkRect2D> areas) {
    g_keeps++;
    if (scene_unseen()) {
        k.at = nullptr;
        return;
    }
    if (from.pendingClear.on) prepare(from, Use::SAMPLED);
    if (from.aspect == VK_IMAGE_ASPECT_COLOR_BIT) end_pass();
    from.unreadCopy = {};
    if (std::find(g_kept.begin(), g_kept.end(), &k) == g_kept.end()) g_kept.push_back(&k);
    k.at = &from;
    k.frame = R.frame;
    k.areas = std::move(areas);
    k.name = name;
}

Image* kept_in(KeptImage& k, uint64_t frame) { return k.frame == frame && k.at && k.at->image ? k.at : nullptr; }

void forget(KeptImage& k) {
    std::erase(g_kept, &k);
    k.at = nullptr;
    if (k.own.image) retire_image(std::exchange(k.own, Image{}));
}

void forget_image(const Image& old) {
    for (KeptImage* k : g_kept)
        if (k->at && (!k->at->image || k->at->image == old.image)) k->at = nullptr;
}

PictureTwin g_twin;

uint64_t g_image_swap_gen = 0;

void swap_images(Image& a, Image& b) {
    if (g_twin.of == &a || g_twin.of == &b) g_twin.of = nullptr;
    std::swap(a, b);
    for (KeptImage* k : g_kept) k->at = k->at == &a ? &b : k->at == &b ? &a : k->at;
    g_image_swap_gen++;
}

static Image* same_elsewhere(const Image& img) {
    if (img.aspect != VK_IMAGE_ASPECT_COLOR_BIT && !depth_read_while_attached(img.format)) return nullptr;
    if (const DepthCopy& d = g_depth_copy; d.made && !d.usedOtherwise && &img == &d.from->img) return &d.to->img;
    if (!img.contents) return nullptr;
    for (Surface* s : {g_game_copy.first, g_game_copy.second, g_depth_copy.from, g_depth_copy.to})
        if (s && &s->img != &img && s->img.image && s->img.contents == img.contents && !s->img.pendingClear.on) return &s->img;
    return nullptr;
}

void before_write(Image& img, bool replaced) {
    if (replaced && g_depth_copy.waits && &img == &g_depth_copy.from->img) make_depth_copy();
    if (g_color_copy.waits) {
        if (&img == &g_color_copy.from->img) {
            if (replaced) {
                end_pass();
                swap_images(g_color_copy.from->img, g_color_copy.to->img);
                g_color_copy.from->img.contents = g_color_copy.to->img.contents = 0;
                g_color_copy.waits = false;
            } else {
                make_color_copy();
            }
        } else if (&img == &g_color_copy.to->img) {
            if (replaced) g_color_copy.waits = false;
            else make_color_copy();
        }
    }
    Image* const twin = g_twin.of == &img ? &g_twin.target.img : nullptr;
    if (twin) g_twin.of = nullptr;
    std::vector<KeptImage*> waiting;
    for (KeptImage* k : g_kept) {
        if (k->at != &img) continue;
        if (k->frame == R.frame) waiting.push_back(k);
        else k->at = nullptr;
    }
    if (waiting.empty()) return;
    if (Image* same = same_elsewhere(img)) {
        same->unreadCopy = {};
        for (KeptImage* k : waiting) k->at = same;
        return;
    }
    if (!replaced && img.aspect == VK_IMAGE_ASPECT_COLOR_BIT && std::any_of(waiting.begin(), waiting.end(), [](const KeptImage* k) { return k->areas.empty(); })) g_twin.asked = &img;
    if (twin) {
        for (KeptImage* k : waiting) {
            if (k->own.image) retire_image(std::exchange(k->own, Image{}));
            k->at = twin;
        }
        return;
    }
    end_pass();
    std::stable_partition(waiting.begin(), waiting.end(), [](const KeptImage* k) { return k->areas.empty(); });
    KeptImage* whole = nullptr;
    for (KeptImage* k : waiting) {
        if (whole) {
            k->at = whole->at;
            continue;
        }
        Image& own = k->areas.empty() && !k->own.image && !g_twin.of && &img != &g_twin.target.img && interchangeable(g_twin.target.img, img) ? g_twin.target.img : k->own;
        if (!interchangeable(own, img)) {
            if (k->own.image) retire_image(std::exchange(k->own, Image{}));
            if (!create_image(k->own, img.type, img.viewType, img.format, img.width, img.height, img.depth, img.layers, img.mips, img.usage, img.cube, img.aspect != VK_IMAGE_ASPECT_COLOR_BIT, (img.aspect & VK_IMAGE_ASPECT_STENCIL_BIT) != 0)) {
                k->own = Image{};
                k->at = nullptr;
                continue;
            }
        }
        before_write(own, true);
        if (replaced && interchangeable(own, img)) {
            std::swap(own, img);
            own.lastPass = img.lastPass = {};
            img.unreadCopy = {};
            k->at = &own;
            whole = k;
            continue;
        }
        if (k->areas.empty()) whole = k;
        const ProfName name(k->name);
        prepare(img, Use::COPY_SRC);
        prepare(own, Use::COPY_DST);
        std::vector<VkImageCopy> parts;
        for (const VkRect2D& a : whole ? std::vector<VkRect2D>{{{0, 0}, {img.width, img.height}}} : k->areas) {
            VkImageCopy& c = parts.emplace_back();
            c.srcSubresource = c.dstSubresource = {img.aspect & ~(VkImageAspectFlags)VK_IMAGE_ASPECT_STENCIL_BIT, 0, 0, 1};
            c.srcOffset = c.dstOffset = {a.offset.x, a.offset.y, 0};
            c.extent = {a.extent.width, a.extent.height, 1};
        }
        vkCmdCopyImage(command_buffer(), img.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, own.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, (uint32_t)parts.size(), parts.data());
        k->at = &own;
    }
}

static void drop_unread_copy(Image& img) {
    if (R.cmd && img.unreadCopy.commands == R.cmdSerial) rec::drop_copy(img.unreadCopy.at);
    img.unreadCopy = {};
}

bool copy_whole(Image& from, Image& to) {
    const auto one = [](const Image& i) { return i.type == VK_IMAGE_TYPE_2D && i.depth == 1 && i.layers == 1 && i.mips == 1; };
    if (!one(from) || !one(to) || from.width != to.width || from.height != to.height || from.format != to.format) return false;
    static uint64_t contents = 0;
    if (from.contents && from.contents == to.contents && !from.pendingClear.on && !to.pendingClear.on) return true;
    before_write(to, true);
    drop_unread_copy(to);
    prepare(from, Use::COPY_SRC);
    first_use(to, true);
    prepare(to, Use::COPY_DST);
    VkImageCopy c{};
    c.srcSubresource = {from.aspect, 0, 0, 1};
    c.dstSubresource = {to.aspect, 0, 0, 1};
    c.extent = {from.width, from.height, 1};
    vkCmdCopyImage(command_buffer(), from.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, to.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
    if (!from.contents) from.contents = ++contents;
    to.contents = from.contents;
    if (rec::enabled()) {
        to.unreadCopy = {R.cmdSerial, rec::last_copy()};
        g_waiting_copy = {&to, (int64_t)g_draws_since_commit_};
    }
    return true;
}

DepthCopy g_depth_copy;

bool leave_depth_copy(Surface* from, Surface* to) {
    DepthCopy& d = g_depth_copy;
    if (d.from != from || d.to != to) {
        forget_depth_copy();
        d = {from, to};
    }
    if (to->img.contents && to->img.contents == from->img.contents) return false;
    if (d.made && !d.usedOtherwise) return true;
    if (d.usedOtherwise || !from->fmt.stencil || from->img.pendingClear.on || !interchangeable(from->img, to->img)) {
        d.waits = d.made = false;
        return false;
    }
    before_write(to->img, true);
    drop_unread_copy(to->img);
    to->img.pendingClear = {};
    to->img.contents = 0;
    d.waits = true;
    return true;
}

void make_depth_copy() {
    if (!g_depth_copy.waits) return;
    g_depth_copy.waits = false;
    const ProfName name("made by the game", g_depth_copy.from->addr);
    copy_whole(g_depth_copy.from->img, g_depth_copy.to->img);
    g_depth_copy.made = true;
}

void forget_depth_copy() {
    make_depth_copy();
    g_depth_copy.made = false;
}

ColorCopy g_color_copy;

bool leave_color_copy(Surface* from, Surface* to) {
    if (from->isDepth || to->isDepth || from->img.pendingClear.on || !interchangeable(from->img, to->img)) return false;
    if (to->img.contents && to->img.contents == from->img.contents) return false;
    if (g_color_copy.waits) {
        if (g_color_copy.to == to) g_color_copy.waits = false;
        else make_color_copy();
    }
    before_write(to->img, true);
    drop_unread_copy(to->img);
    to->img.pendingClear = {};
    to->img.contents = 0;
    g_color_copy = {from, to, true};
    return true;
}

void make_color_copy() {
    if (!g_color_copy.waits) return;
    Surface* from = g_color_copy.from;
    Surface* to = g_color_copy.to;
    g_color_copy.waits = false;
    const ProfName name("made by the game", from->addr);
    copy_whole(from->img, to->img);
}

void forget_color_copy() { make_color_copy(); }

static void transition(Image& img, Use use, VkPipelineStageFlags readStages) {
    if (!img.image) return;
    if (g_depth_copy.waits && (&img == &g_depth_copy.to->img || (&img == &g_depth_copy.from->img && use == Use::COPY_DST))) make_depth_copy();
    if (g_color_copy.waits && (&img == &g_color_copy.to->img || (&img == &g_color_copy.from->img && (use == Use::COLOR || use == Use::COPY_DST))))
        make_color_copy();
    if (use == Use::COLOR || use == Use::COPY_DST) before_write(img);
    if (use == Use::COPY_DST && g_depth_copy.made && (&img == &g_depth_copy.from->img || &img == &g_depth_copy.to->img)) g_depth_copy.made = false;
    first_use(img, false);
    if (img.pendingClear.on) record_pending_clear(img);
    // render passes order attachment writes among themselves (subpass dependencies); reads after reads need nothing
    if (img.use == use && (use == Use::COLOR || use == Use::DEPTH || use == Use::DEPTH_READ)) return;
    const bool broad = broad_barriers();
    if (img.use == use && use == Use::SAMPLED) {
        if ((img.readStages & readStages) == readStages || broad) return;
        // a reader in another stage: the last write must be made visible to it too (same layout)
        end_pass();
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        b.srcAccessMask = use_writes(img.writtenAs);
        b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        b.oldLayout = b.newLayout = img.layout;
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = img.image;
        b.subresourceRange = {img.aspect, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS};
        vkCmdPipelineBarrier(command_buffer(), use_stages(img.writtenAs) | img.readStages, readStages & ~img.readStages, 0, 0, nullptr, 0, nullptr, 1, &b);
        img.readStages |= readStages;
        return;
    }
    end_pass();
    img.lastPass = {};
    img.unreadCopy = {};
    if (use == Use::COLOR || use == Use::COPY_DST) img.contents = 0;
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    VkPipelineStageFlags srcStage = broad ? VK_PIPELINE_STAGE_ALL_COMMANDS_BIT
                                    : img.use == Use::SAMPLED && img.readStages ? img.readStages
                                                                                : use_stages(img.use);
    VkPipelineStageFlags dstStage = broad ? VK_PIPELINE_STAGE_ALL_COMMANDS_BIT : use == Use::SAMPLED ? readStages : use_stages(use);
    if (broad) {
        b.srcAccessMask = img.use == Use::NONE ? 0 : VK_ACCESS_MEMORY_WRITE_BIT;
        b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    } else {
        b.srcAccessMask = use_writes(img.use);
        b.dstAccessMask = use_accesses(use);
    }
    b.oldLayout = img.layout;
    b.newLayout = layout_for(use, img);
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = img.image;
    b.subresourceRange = {img.aspect, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS};
    vkCmdPipelineBarrier(command_buffer(), srcStage, dstStage, 0, 0, nullptr, 0, nullptr, 1, &b);
    img.layout = b.newLayout;
    if (use == Use::SAMPLED) {
        img.writtenAs = img.use;
        img.readStages = readStages;
    }
    img.use = use;
}

// ---------------------------------------------------------------- images
bool create_image(Image& img, VkImageType type, VkImageViewType viewType, VkFormat format, uint32_t w, uint32_t h, uint32_t depth,
                  uint32_t layers, uint32_t mips, VkImageUsageFlags usage, bool cube, bool isDepth, bool stencil,
                  bool dedicated) {
    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.imageType = type;
    ci.format = format;
    ci.extent = {w, h, depth};
    ci.mipLevels = mips;
    ci.arrayLayers = layers;
    ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    ci.usage = usage;
    ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (cube) ci.flags |= VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
    VmaAllocationCreateInfo ai{};
    ai.usage = VMA_MEMORY_USAGE_AUTO;
    if (dedicated) ai.flags |= VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
    if (usage & VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT) ai.preferredFlags |= VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT;
    if (vmaCreateImage(R.vma, &ci, &ai, &img.image, &img.alloc, nullptr) != VK_SUCCESS) {
        img.image = VK_NULL_HANDLE;
        return false;
    }
    img.format = format;
    img.type = type;
    img.viewType = viewType;
    img.width = w;
    img.height = h;
    img.depth = depth;
    img.layers = layers;
    img.mips = mips;
    img.cube = cube;
    img.aspect = isDepth ? (VK_IMAGE_ASPECT_DEPTH_BIT | (stencil ? VK_IMAGE_ASPECT_STENCIL_BIT : 0)) : VK_IMAGE_ASPECT_COLOR_BIT;
    img.usage = usage;
    img.layout = VK_IMAGE_LAYOUT_UNDEFINED;
    img.use = Use::NONE;
    img.attachViews.assign(layers, VK_NULL_HANDLE);
    return true;
}

VkImageView make_view(Image& img, VkImageViewType type, uint32_t baseLayer, uint32_t layers, VkComponentMapping sw,
                      VkImageAspectFlags aspect) {
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = img.image;
    vi.viewType = type;
    vi.format = img.format;
    vi.components = sw;
    vi.subresourceRange = {aspect, 0, img.mips, baseLayer, layers};
    VkImageView v = VK_NULL_HANDLE;
    if (vkCreateImageView(R.device, &vi, nullptr, &v) != VK_SUCCESS) return VK_NULL_HANDLE;
    return v;
}

VkImageView attachment_view(Image& img, uint32_t layer) {
    if (layer >= img.attachViews.size()) return VK_NULL_HANDLE;
    VkImageView& v = img.attachViews[layer];
    if (!v) {
        VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vi.image = img.image;
        vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vi.format = img.format;
        vi.subresourceRange = {img.aspect, 0, 1, layer, 1};
        static const bool explicitUsage = [] {
            const char* e = getenv("PAINTSPLASH_VK_ATTACHMENT_VIEW_USAGE");
            if (e && !strcmp(e, "1")) return true;
            if (e && !strcmp(e, "0")) return false;
            return R.props.vendorID == 0x8086;
        }();
        VkImageViewUsageCreateInfo vu{VK_STRUCTURE_TYPE_IMAGE_VIEW_USAGE_CREATE_INFO};
        if (explicitUsage) {
            const bool depth = (img.aspect & VK_IMAGE_ASPECT_DEPTH_BIT) != 0;
            const VkImageUsageFlags want = depth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
            vu.usage = img.usage & want;
            if (vu.usage) vi.pNext = &vu;
        }
        VK_CHECK(vkCreateImageView(R.device, &vi, nullptr, &v));
    }
    return v;
}

// ---------------------------------------------------------------- device
static bool has_ext(const std::vector<VkExtensionProperties>& exts, const char* name) {
    for (auto& e : exts)
        if (!strcmp(e.extensionName, name)) return true;
    return false;
}

static std::string pipeline_cache_dir() {
    std::string dir = config::cache_dir.empty() ? "." : config::cache_dir;
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return dir;
}
static std::string pipeline_cache_path() {
    uint64_t h = 0xcbf29ce484222325ull;
    auto mix = [&](uint8_t byte) { h ^= byte; h *= 0x100000001b3ull; };
    for (unsigned i = 0; i < 4; ++i) mix(uint8_t(R.props.vendorID >> (i * 8)));
    for (unsigned i = 0; i < 4; ++i) mix(uint8_t(R.props.deviceID >> (i * 8)));
    for (auto byte : R.props.pipelineCacheUUID) mix(byte);
    char name[32];
    snprintf(name, sizeof name, "vk-%012llx.bin", (unsigned long long)(h >> 16));
    return pipeline_cache_dir() + "/" + name;
}
static bool compatible_pipeline_cache(const std::vector<uint8_t>& bytes) {
    if (bytes.size() < 16 + VK_UUID_SIZE) return false;
    auto word = [&](size_t offset) {
        return uint32_t(bytes[offset]) | uint32_t(bytes[offset + 1]) << 8 | uint32_t(bytes[offset + 2]) << 16 |
               uint32_t(bytes[offset + 3]) << 24;
    };
    uint32_t headerSize = word(0);
    return headerSize >= 16 + VK_UUID_SIZE && headerSize <= bytes.size() &&
           word(4) == VK_PIPELINE_CACHE_HEADER_VERSION_ONE && word(8) == R.props.vendorID &&
           word(12) == R.props.deviceID && !memcmp(bytes.data() + 16, R.props.pipelineCacheUUID, VK_UUID_SIZE);
}
static constexpr size_t kPcWrapperSize = 32;
static constexpr size_t kPcMaxBytes = 64u * 1024u * 1024u;
static std::vector<uint8_t> pipeline_cache_head(const std::vector<uint8_t>& bytes, size_t driverBytes) {
    std::vector<uint8_t> out(kPcWrapperSize);
    memcpy(out.data(), "PSVKPC01", 8);
    auto put64 = [&](size_t at, uint64_t v) {
        for (unsigned i = 0; i < 8; ++i) out[at + i] = uint8_t(v >> (i * 8));
    };
    auto put32 = [&](size_t at, uint32_t v) {
        for (unsigned i = 0; i < 4; ++i) out[at + i] = uint8_t(v >> (i * 8));
    };
    put64(8, driverBytes);
    put64(16, spirv_cache::checksum(bytes.data(), bytes.size()));
    put32(24, R.props.driverVersion);
    put32(28, 2);
    return out;
}
static bool unpack_pipeline_cache(std::vector<uint8_t>& file, std::unordered_set<uint64_t>& contents) {
    if (file.size() < kPcWrapperSize || memcmp(file.data(), "PSVKPC01", 8)) return false;
    auto get64 = [&](size_t offset) {
        uint64_t v = 0;
        for (unsigned i = 0; i < 8; ++i) v |= uint64_t(file[offset + i]) << (i * 8);
        return v;
    };
    auto get32 = [&](size_t offset) {
        uint32_t v = 0;
        for (unsigned i = 0; i < 4; ++i) v |= uint32_t(file[offset + i]) << (i * 8);
        return v;
    };
    uint64_t size = get64(8);
    const size_t held = file.size() - kPcWrapperSize;
    if (size < 16 + VK_UUID_SIZE || size > kPcMaxBytes || size > held || (held - size) % 8) return false;
    if (get64(16) != spirv_cache::checksum(file.data() + kPcWrapperSize, held)) return false;
    if (get32(24) != R.props.driverVersion || get32(28) != 2 && (get32(28) != 1 || held != size)) return false;
    for (size_t at = kPcWrapperSize + size_t(size); at < file.size(); at += 8) contents.insert(get64(at));
    file.resize(kPcWrapperSize + size_t(size));
    file.erase(file.begin(), file.begin() + (long)kPcWrapperSize);
    return compatible_pipeline_cache(file);
}
static bool read_whole_file(const std::string& path, std::vector<uint8_t>& data) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n <= 0 || (size_t)n > 2 * kPcMaxBytes) {
        fclose(f);
        return false;
    }
    data.resize(size_t(n));
    bool ok = fread(data.data(), 1, size_t(n), f) == (size_t)n;
    fclose(f);
    return ok;
}

static bool serial_pipelines() {
    static const bool on = [] {
        if (const char* e = getenv("PAINTSPLASH_SERIAL_PIPELINES")) {
            if (!strcmp(e, "0")) return false;
            if (!strcmp(e, "1")) return true;
        }
        return R.driverID == VK_DRIVER_ID_QUALCOMM_PROPRIETARY && qualcomm_driver_release(R.props.driverVersion) < 700;
    }();
    return on;
}
static std::shared_mutex g_pipeline_mutex;

VkResult create_graphics_pipeline(const VkGraphicsPipelineCreateInfo* ci, VkPipeline* out) {
    if (serial_pipelines()) {
        std::unique_lock lk(g_pipeline_mutex);
        return vkCreateGraphicsPipelines(R.device, R.pipelineCache, 1, ci, nullptr, out);
    }
    std::shared_lock lk(g_pipeline_mutex);
    return vkCreateGraphicsPipelines(R.device, R.pipelineCache, 1, ci, nullptr, out);
}

VkResult create_compute_pipelines(uint32_t count, const VkComputePipelineCreateInfo* cis, VkPipeline* out) {
    if (serial_pipelines()) {
        std::unique_lock lk(g_pipeline_mutex);
        return vkCreateComputePipelines(R.device, R.pipelineCache, count, cis, nullptr, out);
    }
    std::shared_lock lk(g_pipeline_mutex);
    return vkCreateComputePipelines(R.device, R.pipelineCache, count, cis, nullptr, out);
}

static std::atomic<size_t> g_pipeline_cache_saved{0}, g_cached_pipelines_saved{0};
static std::mutex g_cached_pipelines_mutex;
static std::unordered_set<uint64_t> g_cached_pipelines;
bool pipeline_cached(uint64_t content) {
    std::lock_guard lk(g_cached_pipelines_mutex);
    return g_cached_pipelines.count(content) != 0;
}
void note_cached_pipeline(uint64_t content) {
    std::lock_guard lk(g_cached_pipelines_mutex);
    g_cached_pipelines.insert(content);
}
bool cached_pipelines_known() {
    std::lock_guard lk(g_cached_pipelines_mutex);
    return !g_cached_pipelines.empty();
}
VkPipelineCache renew_pipeline_cache() {
    std::unique_lock lk(g_pipeline_mutex);
    VkPipelineCacheCreateInfo ci{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
    VkPipelineCache made;
    if (vkCreatePipelineCache(R.device, &ci, nullptr, &made) != VK_SUCCESS) return VK_NULL_HANDLE;
    std::lock_guard known(g_cached_pipelines_mutex);
    g_cached_pipelines.clear();
    g_pipeline_cache_saved = g_cached_pipelines_saved = 0;
    return std::exchange(R.pipelineCache, made);
}

static void load_pipeline_cache() {
    std::vector<uint8_t> data;
    if (const char* e = getenv("PAINTSPLASH_SHADER_CACHE"); !(e && !strcmp(e, "0"))) {
        std::vector<uint8_t> file;
        if (read_whole_file(pipeline_cache_path(), file)) {
            if (unpack_pipeline_cache(file, g_cached_pipelines)) data = std::move(file);
            else {
                g_cached_pipelines.clear();
                LOG("[vk] pipeline cache failed its checks: starting empty");
            }
        }
    }
    if (getenv("PAINTSPLASH_NO_PIPELINE_CACHE")) {
        LOG("[vk] pipeline cache off (PAINTSPLASH_NO_PIPELINE_CACHE)");
        return;
    }
    VkPipelineCacheCreateInfo ci{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
    ci.initialDataSize = data.size();
    ci.pInitialData = data.empty() ? nullptr : data.data();
    if (vkCreatePipelineCache(R.device, &ci, nullptr, &R.pipelineCache) != VK_SUCCESS) {
        ci.initialDataSize = 0;
        ci.pInitialData = nullptr;
        g_cached_pipelines.clear();
        VK_CHECK(vkCreatePipelineCache(R.device, &ci, nullptr, &R.pipelineCache));
    }
    g_cached_pipelines_saved = g_cached_pipelines.size();
    size_t held = 0;
    if (!data.empty() && vkGetPipelineCacheData(R.device, R.pipelineCache, &held, nullptr) == VK_SUCCESS) g_pipeline_cache_saved = held;
    if (!data.empty()) LOG("[vk] pipeline cache: %zu KiB", data.size() / 1024);
    if (serial_pipelines()) LOG("[vk] pipelines are created one at a time (%s)", R.driverInfo.c_str());
}

static void save_pipeline_cache_work() {
    if (!R.pipelineCache) return;
    if (const char* e = getenv("PAINTSPLASH_SHADER_CACHE"); e && !strcmp(e, "0")) return;
    const std::string path = pipeline_cache_path(), tmp = path + ".tmp";
    std::vector<uint8_t> data;
    std::vector<uint64_t> contents;
    {
        std::lock_guard lk(g_cached_pipelines_mutex);
        contents.assign(g_cached_pipelines.begin(), g_cached_pipelines.end());
    }
    {
        std::unique_lock<std::shared_mutex> lk(g_pipeline_mutex);
        size_t n = 0;
        if (vkGetPipelineCacheData(R.device, R.pipelineCache, &n, nullptr) != VK_SUCCESS || n < 16 + VK_UUID_SIZE ||
            (n == g_pipeline_cache_saved.load(std::memory_order_relaxed) && contents.size() == g_cached_pipelines_saved.load(std::memory_order_relaxed))) return;
        if (n > kPcMaxBytes) {
            LOG("[vk] pipeline cache too large (%zu MB): the next start makes a new one", n >> 20);
            remove(path.c_str());
            return;
        }
        data.resize(n);
        if (vkGetPipelineCacheData(R.device, R.pipelineCache, &n, data.data()) != VK_SUCCESS) return;
        data.resize(n);
        if (!compatible_pipeline_cache(data)) return;
    }
    platform::LowPriority low;
    const size_t driverBytes = data.size();
    data.insert(data.end(), (const uint8_t*)contents.data(), (const uint8_t*)(contents.data() + contents.size()));
    const std::vector<uint8_t> head = pipeline_cache_head(data, driverBytes);
    if (FILE* f = fopen(tmp.c_str(), "wb")) {
        bool ok = fwrite(head.data(), 1, head.size(), f) == head.size() && fwrite(data.data(), 1, data.size(), f) == data.size() && fflush(f) == 0 && fsync(fileno(f)) == 0;
        ok = fclose(f) == 0 && ok;
        if (ok && rename(tmp.c_str(), path.c_str()) == 0) g_pipeline_cache_saved = driverBytes, g_cached_pipelines_saved = contents.size();
        else remove(tmp.c_str());
    }
}
static BackgroundCheckpoint& pipeline_saver() {
    static BackgroundCheckpoint saver(save_pipeline_cache_work);
    return saver;
}

void request_cache_saves() {
    pipeline_saver().request();
    spirv_cache_request_save();
}

void save_caches() {
    pipeline_saver().request();
    pipeline_saver().wait_idle();
    spirv_cache_save_and_wait();
    shader_cache_flush();
}

static std::string g_driver_file;  // the installed driver asked for ("dir/lib"), or ""
static bool g_driver_fallback = false;  // ... but the system's runs (libadrenotools falls back when it can't load it)
namespace { ANativeWindow* present_window_snapshot(); ANativeWindow* drc_window_snapshot(); }

#ifdef __ANDROID__
extern "C" void crash_cache_driver_maps();
#endif

static void load_vulkan() {
    void* lib = nullptr;
#if defined(__aarch64__) && defined(__ANDROID__)
    const char* dir = getenv("PAINTSPLASH_GPU_DRIVER_DIR");
    const char* name = getenv("PAINTSPLASH_GPU_DRIVER_LIB");
    const char* hooks = getenv("PAINTSPLASH_GPU_HOOK_DIR");
    if (dir && *dir && name && *name && hooks && *hooks && !g_driver_fallback) {
        g_driver_file = std::string(dir) + name;
        lib = adrenotools_open_libvulkan(RTLD_NOW | RTLD_LOCAL, ADRENOTOOLS_DRIVER_CUSTOM, nullptr, hooks, dir, name, nullptr, nullptr);
        if (!lib) g_driver_fallback = true;
        LOG("[vk] GPU driver %s%s: %s", dir, name, lib ? "loading" : "could not be loaded, using the system driver");
    }
#endif
    if (!lib) lib = dlopen(native_window::vulkan_library(), RTLD_NOW | RTLD_LOCAL);
    auto gipa = lib ? (PFN_vkGetInstanceProcAddr)dlsym(lib, "vkGetInstanceProcAddr") : nullptr;
    if (!gipa) fatal("Vulkan is not available");
    volkInitializeCustom(gipa);
#ifdef __ANDROID__
    crash_cache_driver_maps();
#endif
}

// true if the installed driver's library is mapped into the process (the driver loads with the instance)
static bool driver_file_mapped() {
    // its directory and file name (the linker may report the path as /data/data/... or /data/user/0/...)
    std::string tail = g_driver_file.substr(g_driver_file.rfind('/', g_driver_file.rfind('/') - 1));
    FILE* f = fopen("/proc/self/maps", "r");
    if (!f) return true;
    char line[512];
    bool found = false;
    while (!found && fgets(line, sizeof line, f)) found = strstr(line, tail.c_str()) != nullptr;
    fclose(f);
    return found;
}

// the driver's name and version for people: Qualcomm's own version number (as V@0762.24 in its
// build string) and date instead of its four-line build information
static std::string describe_driver(const VkPhysicalDeviceDriverProperties& dp) {
    std::string info = dp.driverInfo;
    if (dp.driverID == VK_DRIVER_ID_QUALCOMM_PROPRIETARY) {
        uint32_t v = R.props.driverVersion;
        char s[96];
        snprintf(s, sizeof s, "Qualcomm Adreno driver v%u.%02u", qualcomm_driver_release(v), v & 0xFFF);
        std::string out = s;
        size_t d = info.find("Date: ");
        if (d != std::string::npos) out += " (" + info.substr(d + 6, info.find('\n', d) - d - 6) + ")";
        return out;
    }
    return std::string(dp.driverName) + (info.empty() ? "" : " " + info.substr(0, info.find('\n')));
}

static bool custom_driver_runs() { return !g_driver_file.empty() && !g_driver_fallback; }

static std::string g_driver_failed_step;

static bool custom_driver_failed(const char* step, const std::string& cause) {
    g_driver_failed_step = step;
    LOG("[vk] GPU driver %s failed at %s (%s): switching to the system driver", g_driver_file.c_str(), step, cause.c_str());
    return false;
}

static std::string vk_result_text(VkResult r) { return "VkResult " + std::to_string((int)r); }

static bool g_display_timing = false, g_present_wait = false;
bool g_store_none = false;
static bool open_device() {
    load_vulkan();
    uint32_t apiVersion = VK_API_VERSION_1_0;
    vkEnumerateInstanceVersion(&apiVersion);
    if (apiVersion < VK_API_VERSION_1_1 && custom_driver_runs())
        return custom_driver_failed("vkEnumerateInstanceVersion", "found Vulkan " + std::to_string(VK_API_VERSION_MAJOR(apiVersion)) + "." +
                                                                      std::to_string(VK_API_VERSION_MINOR(apiVersion)) + ", 1.1 required");
    if (apiVersion < VK_API_VERSION_1_1) fatal("Vulkan 1.1 is required (device has %u.%u)", VK_API_VERSION_MAJOR(apiVersion),
                                               VK_API_VERSION_MINOR(apiVersion));
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "Paint Splash";
    app.apiVersion = VK_API_VERSION_1_1;
    std::vector<const char*> instExts = native_window::instance_extensions();
    hdr::instance_extensions(instExts);
    VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ici.pApplicationInfo = &app;
    ici.enabledExtensionCount = (uint32_t)instExts.size();
    ici.ppEnabledExtensionNames = instExts.data();
    const char* layer = "VK_LAYER_KHRONOS_validation";
    if (getenv("PAINTSPLASH_VK_VALIDATION")) {
        ici.enabledLayerCount = 1;
        ici.ppEnabledLayerNames = &layer;
    }
    if (vkCreateInstance(&ici, nullptr, &R.instance) != VK_SUCCESS) {
        ici.enabledLayerCount = 0;
        VkResult ir = vkCreateInstance(&ici, nullptr, &R.instance);
        if (ir != VK_SUCCESS && custom_driver_runs()) return custom_driver_failed("vkCreateInstance", vk_result_text(ir));
        if (ir != VK_SUCCESS) fatal("vkCreateInstance failed: VkResult %d", (int)ir);
    }
    volkLoadInstance(R.instance);
#ifdef __ANDROID__
    crash_cache_driver_maps();
#endif

    uint32_t n = 0;
    VkResult er = vkEnumeratePhysicalDevices(R.instance, &n, nullptr);
    if (!n && custom_driver_runs()) return custom_driver_failed("vkEnumeratePhysicalDevices", er == VK_SUCCESS ? "no Vulkan device" : vk_result_text(er));
    if (!n) fatal("no Vulkan device");
    std::vector<VkPhysicalDevice> pds(n);
    vkEnumeratePhysicalDevices(R.instance, &n, pds.data());
    std::stable_partition(pds.begin(), pds.end(), [](VkPhysicalDevice pd) {
        VkPhysicalDeviceProperties pr{};
        vkGetPhysicalDeviceProperties(pd, &pr);
        return pr.deviceType != VK_PHYSICAL_DEVICE_TYPE_CPU;
    });
    std::stable_partition(pds.begin(), pds.end(), [](VkPhysicalDevice pd) {
        VkPhysicalDeviceProperties pr{};
        vkGetPhysicalDeviceProperties(pd, &pr);
        return pr.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
    });
    VkSurfaceKHR probeSurface = VK_NULL_HANDLE;
    if (ANativeWindow* presentWindow = present_window_snapshot()) {
        if (native_window::create_surface(R.instance, presentWindow, &probeSurface) != VK_SUCCESS) {
            probeSurface = VK_NULL_HANDLE;
            LOG("[vk] probe surface creation failed: present support untested, the first graphics queue is accepted");
        }
        ANativeWindow_release(presentWindow);
    }
    VkSurfaceKHR drcProbeSurface = VK_NULL_HANDLE;
    if (ANativeWindow* drcWindow = drc_window_snapshot()) {
        if (native_window::create_surface(R.instance, drcWindow, &drcProbeSurface) != VK_SUCCESS) {
            drcProbeSurface = VK_NULL_HANDLE;
            LOG("[vk] GamePad probe surface creation failed: its present support is untested");
        }
        ANativeWindow_release(drcWindow);
    }
    const bool probeTested = probeSurface != VK_NULL_HANDLE;
    const bool drcProbeTested = drcProbeSurface != VK_NULL_HANDLE;
    R.queueFamily = UINT32_MAX;
    for (auto pd : pds) {
        VkPhysicalDeviceProperties pr{};
        vkGetPhysicalDeviceProperties(pd, &pr);
        uint32_t qn = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(pd, &qn, nullptr);
        std::vector<VkQueueFamilyProperties> qf(qn);
        vkGetPhysicalDeviceQueueFamilyProperties(pd, &qn, qf.data());
        uint32_t fam = UINT32_MAX;
        for (uint32_t i = 0; i < qn && fam == UINT32_MAX; i++) {
            if (!(qf[i].queueFlags & VK_QUEUE_GRAPHICS_BIT)) continue;
            if (drcProbeTested) {
                VkBool32 drcPresent = VK_FALSE;
                if (vkGetPhysicalDeviceSurfaceSupportKHR(pd, i, drcProbeSurface, &drcPresent) != VK_SUCCESS || !drcPresent) continue;
            }
            if (probeTested) {
                VkBool32 present = VK_FALSE;
                if (vkGetPhysicalDeviceSurfaceSupportKHR(pd, i, probeSurface, &present) != VK_SUCCESS || !present) continue;
            }
            fam = i;
        }
        LOG("[vk] device: %s (Vulkan %u.%u.%u, vendor %04X device %04X, driver %08X)%s", pr.deviceName,
            VK_API_VERSION_MAJOR(pr.apiVersion), VK_API_VERSION_MINOR(pr.apiVersion), VK_API_VERSION_PATCH(pr.apiVersion),
            pr.vendorID, pr.deviceID, pr.driverVersion,
            fam == UINT32_MAX ? ": no graphics queue with present support, skipped" : probeTested ? "" : ": present support untested");
        if (fam != UINT32_MAX && !R.pd) {
            R.pd = pd;
            R.props = pr;
            R.queueFamily = fam;
        }
    }
    if (!R.pd && custom_driver_runs()) {
        if (probeSurface) vkDestroySurfaceKHR(R.instance, probeSurface, nullptr);
        if (drcProbeSurface) vkDestroySurfaceKHR(R.instance, drcProbeSurface, nullptr);
        return custom_driver_failed("finding a graphics queue that can present", "no suitable queue");
    }
    if (!R.pd) fatal("no Vulkan device with a graphics queue that can present");
    if (probeSurface) vkDestroySurfaceKHR(R.instance, probeSurface, nullptr);
    if (drcProbeSurface) vkDestroySurfaceKHR(R.instance, drcProbeSurface, nullptr);
    LOG("[vk] using: %s, queue family %u", R.props.deviceName, R.queueFamily);
    // which driver actually runs (an installed one may have fallen back to the system's)
    R.driverInfo = R.props.deviceName;
    {
        uint32_t m = 0;
        vkEnumerateDeviceExtensionProperties(R.pd, nullptr, &m, nullptr);
        std::vector<VkExtensionProperties> e(m);
        vkEnumerateDeviceExtensionProperties(R.pd, nullptr, &m, e.data());
        if (R.props.apiVersion >= VK_API_VERSION_1_2 || has_ext(e, VK_KHR_DRIVER_PROPERTIES_EXTENSION_NAME)) {
            VkPhysicalDeviceDriverProperties dp{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
            VkPhysicalDeviceProperties2 p2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
            p2.pNext = &dp;
            vkGetPhysicalDeviceProperties2(R.pd, &p2);
            R.driverInfo = describe_driver(dp);
            R.driverID = dp.driverID;
        }
        if (!g_driver_file.empty() && !g_driver_fallback && !driver_file_mapped()) g_driver_fallback = true;
        if (g_driver_fallback && g_driver_failed_step.empty()) LOG("[vk] the installed GPU driver could not be loaded; the system driver runs");
        if (g_driver_fallback && !g_driver_failed_step.empty())
            LOG("[vk] the installed GPU driver failed at %s; the system driver runs", g_driver_failed_step.c_str());
        LOG("[vk] driver: %s (Vulkan %u.%u.%u)", R.driverInfo.c_str(), VK_API_VERSION_MAJOR(R.props.apiVersion),
            VK_API_VERSION_MINOR(R.props.apiVersion), VK_API_VERSION_PATCH(R.props.apiVersion));
    }

    VkPhysicalDeviceFeatures avail{};
    vkGetPhysicalDeviceFeatures(R.pd, &avail);
    VkPhysicalDeviceFeatures& en = R.features;
    en.textureCompressionBC = avail.textureCompressionBC;
    en.samplerAnisotropy = avail.samplerAnisotropy;
    en.depthClamp = avail.depthClamp;
    en.depthBiasClamp = avail.depthBiasClamp;
    en.imageCubeArray = avail.imageCubeArray;
    en.independentBlend = avail.independentBlend;
    en.dualSrcBlend = avail.dualSrcBlend;
    en.logicOp = avail.logicOp;
    en.largePoints = avail.largePoints;
    en.occlusionQueryPrecise = avail.occlusionQueryPrecise;
    en.wideLines = avail.wideLines;
    en.shaderClipDistance = avail.shaderClipDistance;
    en.fragmentStoresAndAtomics = avail.fragmentStoresAndAtomics;
    en.vertexPipelineStoresAndAtomics = avail.vertexPipelineStoresAndAtomics;
    en.shaderStorageImageExtendedFormats = avail.shaderStorageImageExtendedFormats;  // r8 for frame generation

    vkEnumerateDeviceExtensionProperties(R.pd, nullptr, &n, nullptr);
    std::vector<VkExtensionProperties> exts(n);
    vkEnumerateDeviceExtensionProperties(R.pd, nullptr, &n, exts.data());
    std::vector<const char*> devExts = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    {  // the device's extensions, once (what a driver offers decides workarounds; e.g. depth clip control)
        std::string all;
        for (auto& e : exts) all += std::string(all.empty() ? "" : " ") + e.extensionName;
        LOG("[vk] device extensions: %s", all.c_str());
    }
    if (has_ext(exts, VK_KHR_SAMPLER_MIRROR_CLAMP_TO_EDGE_EXTENSION_NAME)) {
        devExts.push_back(VK_KHR_SAMPLER_MIRROR_CLAMP_TO_EDGE_EXTENSION_NAME);
        R.mirrorClampToEdge = true;
    }
    g_store_none = has_ext(exts, VK_EXT_LOAD_STORE_OP_NONE_EXTENSION_NAME);
    if (g_store_none) devExts.push_back(VK_EXT_LOAD_STORE_OP_NONE_EXTENSION_NAME);
    g_display_timing = has_ext(exts, VK_GOOGLE_DISPLAY_TIMING_EXTENSION_NAME);
    if (g_display_timing) devExts.push_back(VK_GOOGLE_DISPLAY_TIMING_EXTENSION_NAME);
    hdr::device_extensions(exts, devExts);
    if (has_ext(exts, "VK_KHR_portability_subset")) devExts.push_back("VK_KHR_portability_subset");

    // frame generation runs 16-bit float shaders where the GPU supports them
    VkPhysicalDeviceShaderFloat16Int8Features f16{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SHADER_FLOAT16_INT8_FEATURES};
    if (has_ext(exts, VK_KHR_SHADER_FLOAT16_INT8_EXTENSION_NAME)) {
        VkPhysicalDeviceFeatures2 f2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        f2.pNext = &f16;
        vkGetPhysicalDeviceFeatures2(R.pd, &f2);
        f16.pNext = nullptr;
        f16.shaderInt8 = VK_FALSE;
        if (f16.shaderFloat16) {
            devExts.push_back(VK_KHR_SHADER_FLOAT16_INT8_EXTENSION_NAME);
            R.shaderFloat16 = true;
        }
    }

    VkPhysicalDevicePresentIdFeaturesKHR presentId{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_ID_FEATURES_KHR};
    VkPhysicalDevicePresentWaitFeaturesKHR presentWait{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_WAIT_FEATURES_KHR, &presentId};
    if (native_window::kHiddenBlocks && has_ext(exts, VK_KHR_PRESENT_ID_EXTENSION_NAME) && has_ext(exts, VK_KHR_PRESENT_WAIT_EXTENSION_NAME)) {
        VkPhysicalDeviceFeatures2 f2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &presentWait};
        vkGetPhysicalDeviceFeatures2(R.pd, &f2);
        g_present_wait = presentId.presentId && presentWait.presentWait;
    }
    if (g_present_wait) devExts.insert(devExts.end(), {VK_KHR_PRESENT_ID_EXTENSION_NAME, VK_KHR_PRESENT_WAIT_EXTENSION_NAME});

    const float prio = 1;
    VkDeviceQueueCreateInfo qi{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qi.queueFamilyIndex = R.queueFamily;
    qi.queueCount = 1;
    qi.pQueuePriorities = &prio;
    VkDeviceCreateInfo di{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    di.queueCreateInfoCount = 1;
    di.pQueueCreateInfos = &qi;
    di.enabledExtensionCount = (uint32_t)devExts.size();
    di.ppEnabledExtensionNames = devExts.data();
    di.pEnabledFeatures = &en;
    if (R.shaderFloat16) di.pNext = &f16;
    if (g_present_wait) {
        presentId.pNext = (void*)di.pNext;
        di.pNext = &presentWait;
    }
    platform::set_record_priority();
    VkResult dr = vkCreateDevice(R.pd, &di, nullptr, &R.device);
    platform::set_critical_priority();
    if (dr != VK_SUCCESS && custom_driver_runs()) return custom_driver_failed("vkCreateDevice", vk_result_text(dr));
    if (dr == VK_ERROR_DEVICE_LOST) vk_note_device_lost();
    if (dr != VK_SUCCESS) fatal("vkCreateDevice failed: VkResult %d", (int)dr);
    volkLoadDevice(R.device);
    vkGetDeviceQueue(R.device, R.queueFamily, 0, &R.queue);

    VmaVulkanFunctions vf{};
    vf.vkGetInstanceProcAddr = vkGetInstanceProcAddr;
    vf.vkGetDeviceProcAddr = vkGetDeviceProcAddr;
    VmaAllocatorCreateInfo vi{};
    vi.pVulkanFunctions = &vf;
    vi.vulkanApiVersion = VK_API_VERSION_1_1;
    vi.physicalDevice = R.pd;
    vi.device = R.device;
    vi.instance = R.instance;
    // 16 MB blocks instead of 256 MB: with textures freed (evict_unused_textures) most blocks stayed
    // partly used, and a block goes back to the system only when empty
    vi.preferredLargeHeapBlockSize = low_memory() ? 8ull << 20 : 16ull << 20;
    VK_CHECK(vmaCreateAllocator(&vi, &R.vma));

    VkCommandPoolCreateInfo pi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pi.queueFamilyIndex = R.queueFamily;
    VK_CHECK(vkCreateCommandPool(R.device, &pi, nullptr, &R.cmdPool));
    LOG("[vk] command recording: %s", rec::enabled() ? "GX2 record thread" : "direct (PAINTSPLASH_RECORD_THREAD=0)");

    formats_init(R.pd);
    load_pipeline_cache();
    // an installed driver: note its pipeline cache in its folder, so removing the driver removes it too (GpuDrivers.java)
    if (!g_driver_file.empty() && !g_driver_fallback) {
        std::string note = g_driver_file.substr(0, g_driver_file.rfind('/') + 1) + ".pipeline_cache";
        if (FILE* f = fopen(note.c_str(), "w")) {
            fputs(pipeline_cache_path().c_str(), f);
            fclose(f);
        }
    }
    LOG("[vk] device: %s (Vulkan %u.%u.%u, driver %08X); BC %s, aniso %s, depth clamp %s, cube arrays %s, mirror-clamp %s, uniform range %u",
        R.props.deviceName, VK_API_VERSION_MAJOR(R.props.apiVersion), VK_API_VERSION_MINOR(R.props.apiVersion),
        VK_API_VERSION_PATCH(R.props.apiVersion), R.props.driverVersion, en.textureCompressionBC ? "yes" : "no (unpacked)",
        en.samplerAnisotropy ? "yes" : "no", en.depthClamp ? "yes" : "no", en.imageCubeArray ? "yes" : "no",
        R.mirrorClampToEdge ? "yes" : "no", R.props.limits.maxUniformBufferRange);
    return true;
}

static void create_device() {
    if (open_device()) return;
    if (R.instance) vkDestroyInstance(R.instance, nullptr);
    R.instance = VK_NULL_HANDLE;
    R.pd = VK_NULL_HANDLE;
    R.device = VK_NULL_HANDLE;
    R.driverID = (VkDriverId)0;
    R.mirrorClampToEdge = R.shaderFloat16 = false;
    g_driver_fallback = true;
    open_device();
}

// ---------------------------------------------------------------- presentation
namespace {
// Graphics > Advanced > VSync on: FIFO always (frames wait for the display's refresh), for devices whose
// mailbox presentation falls out of step with the display (issue #54: a slideshow). Off: mailbox where offered
std::atomic<bool> g_vsync{false}, g_vsync_chosen{false}, g_vsync_by_rate{false}, g_refresh_too_slow{false}, g_has_mailbox{true}, g_has_immediate{false};
bool vsync_by_rate() { return g_vsync_by_rate.load() && !g_refresh_too_slow.load(); }
// runtime/shaders/present.vert and .frag, compiled to SPIR-V at build time
const uint32_t kPresentVS[] = {
#include "present.vert.inc"
};
const uint32_t kPresentFS[] = {
#include "present.frag.inc"
};
const uint32_t kPresentFastFS[] = {
#include "present_fast.frag.inc"
};
const uint32_t kPresentHdrFS[] = {
#include "present_hdr.frag.inc"
};

struct Swapchain {
    ANativeWindow* window = nullptr;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VkSwapchainKHR sc = VK_NULL_HANDLE;
    VkFormat format = VK_FORMAT_UNDEFINED;
    bool hdr = false;
    VkExtent2D extent{};
    int turn = 0;
    bool turnOnly = false;
    std::vector<VkImage> images;
    std::vector<VkImageView> views;
    std::vector<VkFramebuffer> fbs;
    uint64_t life = 0;
    std::vector<VkSemaphore> renderDone;  // per image
    VkRenderPass pass = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;
    VkPipeline pipelineFast = VK_NULL_HANDLE;
    VkRenderPass passNoClear = VK_NULL_HANDLE;
    VkPipeline pipelineNoClear = VK_NULL_HANDLE;
    VkPipeline pipelineNoClearFast = VK_NULL_HANDLE;
    std::vector<VkFramebuffer> fbsNoClear;
    uint64_t generation = 0;
    uint64_t hiddenGeneration = 0;
    uint32_t hiddenBack = 0;
    bool stale = false;  // out of date: recreate before the next present
    bool surfaceLost = false;
    bool fifo = false, covered = false;
    uint64_t shownId = 0, seenId = 0, drawnBefore = 0;
    int64_t seenAt = 0, wished[16] = {}, behind = INT64_MAX;
    uint32_t atOnce = 1;
    // the GamePad's window: an image acquired with a fence, drawn into only once the fence says it is free
    VkFence acquireFence = VK_NULL_HANDLE;
    bool acquirePending = false;
    uint32_t acquiredIdx = 0;
};
Swapchain g_sc;
Swapchain g_sc_drc;  // the GamePad picture on a second display (dual-screen devices), if the app gives one
std::mutex g_window_mutex;  // g_sc, g_sc_drc and the layout; held by the render thread while presenting
std::unique_lock<std::mutex> window_for_drawing() {
    const frame_log::Timed timed(frame_log::g_window);
    return std::unique_lock<std::mutex>(g_window_mutex);
}
ANativeWindow* present_window_snapshot() {
    std::lock_guard<std::mutex> wl(g_window_mutex);
    if (g_sc.window) ANativeWindow_acquire(g_sc.window);
    return g_sc.window;
}
ANativeWindow* drc_window_snapshot() {
    std::lock_guard<std::mutex> wl(g_window_mutex);
    if (g_sc_drc.window) ANativeWindow_acquire(g_sc_drc.window);
    return g_sc_drc.window;
}
ScreenRect g_tv_rect, g_drc_rect;
bool g_drc_visible = false;
std::vector<VkSemaphore> g_acquire_free;
VkDescriptorSetLayout g_present_dsl = VK_NULL_HANDLE;
VkPipelineLayout g_present_layout = VK_NULL_HANDLE;
VkShaderModule g_present_vs = VK_NULL_HANDLE, g_present_fs = VK_NULL_HANDLE, g_present_fs_fast = VK_NULL_HANDLE, g_present_fs_hdr = VK_NULL_HANDLE;
constexpr uint32_t kPresentPush = 56, kPresentPushHdr = 72;

template <size_t N> VkShaderModule make_module(const uint32_t (&spv)[N]) {
    VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    ci.codeSize = sizeof spv;
    ci.pCode = spv;
    const uint64_t journalId = compile_journal::module_id(spv, sizeof spv);
    if (compile_journal::left_out(compile_journal::kModule, journalId)) return VK_NULL_HANDLE;
    VkShaderModule m = VK_NULL_HANDLE;
    VkResult r;
    {
        compile_journal::Scope journal(compile_journal::kModule, journalId);
        r = vkCreateShaderModule(R.device, &ci, nullptr, &m);
    }
    if (r != VK_SUCCESS) return VK_NULL_HANDLE;
    return m;
}

void create_present_objects() {
    g_present_vs = make_module(kPresentVS);
    g_present_fs = make_module(kPresentFS);
    g_present_fs_fast = make_module(kPresentFastFS);
    if (hdr::wanted()) g_present_fs_hdr = make_module(kPresentHdrFS);
    VkDescriptorSetLayoutBinding b{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    VkDescriptorSetLayoutCreateInfo dl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    dl.bindingCount = 1;
    dl.pBindings = &b;
    VK_CHECK(vkCreateDescriptorSetLayout(R.device, &dl, nullptr, &g_present_dsl));
    VkPushConstantRange pc{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, hdr::wanted() ? kPresentPushHdr : kPresentPush};
    VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pl.setLayoutCount = 1;
    pl.pSetLayouts = &g_present_dsl;
    pl.pushConstantRangeCount = 1;
    pl.pPushConstantRanges = &pc;
    VK_CHECK(vkCreatePipelineLayout(R.device, &pl, nullptr, &g_present_layout));
    VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    si.magFilter = si.minFilter = VK_FILTER_LINEAR;
    si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    si.maxLod = 0.25f;
    VK_CHECK(vkCreateSampler(R.device, &si, nullptr, &R.linearClamp));
}

VkPipeline create_present_pipeline(VkRenderPass pass, bool over = false, bool fast = false, bool hdrWindow = false) {
    VkShaderModule fs = hdrWindow ? g_present_fs_hdr : fast ? g_present_fs_fast : g_present_fs;
    if (!g_present_vs || !fs) return VK_NULL_HANDLE;
    VkPipelineShaderStageCreateInfo st[2] = {{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO},
                                             {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}};
    st[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    st[0].module = g_present_vs;
    st[0].pName = "main";
    st[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    st[1].module = fs;
    st[1].pName = "main";
    VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;
    VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vp.viewportCount = vp.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = VK_CULL_MODE_NONE;
    rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineColorBlendAttachmentState cba{};
    cba.colorWriteMask = 0xF;
    if (over) {  // darkens what is there
        cba.blendEnable = VK_TRUE;
        cba.srcColorBlendFactor = cba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
        cba.dstColorBlendFactor = VK_BLEND_FACTOR_SRC_COLOR;
        cba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    }
    VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    cb.attachmentCount = 1;
    cb.pAttachments = &cba;
    VkDynamicState dyn[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    ds.dynamicStateCount = 2;
    ds.pDynamicStates = dyn;
    VkGraphicsPipelineCreateInfo pi{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    pi.stageCount = 2;
    pi.pStages = st;
    pi.pVertexInputState = &vi;
    pi.pInputAssemblyState = &ia;
    pi.pViewportState = &vp;
    pi.pRasterizationState = &rs;
    pi.pMultisampleState = &ms;
    const VkPipelineDepthStencilStateCreateInfo zs{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    pi.pDepthStencilState = &zs;
    pi.pColorBlendState = &cb;
    pi.pDynamicState = &ds;
    pi.layout = g_present_layout;
    pi.renderPass = pass;
    const uint64_t stageIds[2]{compile_journal::module_id(kPresentVS, sizeof kPresentVS),
                              hdrWindow ? compile_journal::module_id(kPresentHdrFS, sizeof kPresentHdrFS)
                              : fast ? compile_journal::module_id(kPresentFastFS, sizeof kPresentFastFS)
                                   : compile_journal::module_id(kPresentFS, sizeof kPresentFS)};
    const uint64_t journalId = compile_journal::pipeline_id(stageIds, 2);
    if (compile_journal::left_out(compile_journal::kPipeline, journalId)) return VK_NULL_HANDLE;
    VkPipeline p = VK_NULL_HANDLE;
    VkResult r;
    {
        compile_journal::Scope journal(compile_journal::kPipeline, journalId);
        r = create_graphics_pipeline(&pi, &p);
    }
    if (r != VK_SUCCESS) return VK_NULL_HANDLE;
    return p;
}

void destroy_swapchain_objects(Swapchain& sc) {
    if (&sc == &g_sc) rp::forget_window_views(true);
    if (sc.acquirePending) {  // (an image acquired, not drawn yet: its fence settles first)
        if (vkWaitForFences(R.device, 1, &sc.acquireFence, VK_TRUE, 200 * 1000000ull) == VK_SUCCESS) {
            vkResetFences(R.device, 1, &sc.acquireFence);
        } else {
            vkDestroyFence(R.device, sc.acquireFence, nullptr);
            sc.acquireFence = VK_NULL_HANDLE;
        }
        sc.acquirePending = false;
    }
    sc.life++;
    for (auto fb : sc.fbs) vkDestroyFramebuffer(R.device, fb, nullptr);
    for (auto fb : sc.fbsNoClear) vkDestroyFramebuffer(R.device, fb, nullptr);
    for (auto v : sc.views) vkDestroyImageView(R.device, v, nullptr);
    for (auto s : sc.renderDone) vkDestroySemaphore(R.device, s, nullptr);
    sc.fbs.clear();
    sc.fbsNoClear.clear();
    sc.views.clear();
    sc.renderDone.clear();
    sc.images.clear();
}

void swapchain_failed(Swapchain& sc, VkResult r) {
    sc.stale = true;
    if (r == VK_ERROR_SURFACE_LOST_KHR) sc.surfaceLost = true;
}

void destroy_swapchain(Swapchain& sc, bool keepSurface) {
    hdr::closed(&sc == &g_sc ? hdr::kGame : hdr::kSecond);
    destroy_swapchain_objects(sc);
    if (sc.sc) vkDestroySwapchainKHR(R.device, sc.sc, nullptr);
    sc.sc = VK_NULL_HANDLE;
    if (!keepSurface && sc.surface) {
        vkDestroySurfaceKHR(R.instance, sc.surface, nullptr);
        sc.surface = VK_NULL_HANDLE;
        sc.surfaceLost = false;
    }
}

// g_window_mutex held; true if a swapchain is ready. `main`: the game window (frame generation
static bool no_60hz_request() {
    static const bool off = getenv("PAINTSPLASH_NO_60HZ") != nullptr;
    return off;
}
static bool gen_on() { return fg::loaded() || rp::enabled(); }
static int gen_multiplier() { return rp::enabled() ? rp::multiplier() : fg::config().multiplier; }
static bool gen_paced() { return gen_on() && (gen_multiplier() > 2 || native_window::kAsksTimes || native_window::mailbox_never_tears() || g_present_wait || g_display_timing); }
static float g_rate_requested = -1.0f;
static void request_display_rate(ANativeWindow* window, bool force) {
    if (!window) return;
    const int shown = native_rate::pictures(30);
    float rate;
    int8_t compat = ANATIVEWINDOW_FRAME_RATE_COMPATIBILITY_DEFAULT;
    if (gen_on()) {
        rate = (float)(shown * gen_multiplier());
        compat = ANATIVEWINDOW_FRAME_RATE_COMPATIBILITY_FIXED_SOURCE;
    } else {
        rate = no_60hz_request() ? 0.0f : (float)std::max(60, shown);
    }
    static const float testRate = getenv("PAINTSPLASH_DISPLAY_RATE") ? (float)atof(getenv("PAINTSPLASH_DISPLAY_RATE")) : 0.0f;
    if (testRate > 0) {
        rate = testRate;
        compat = ANATIVEWINDOW_FRAME_RATE_COMPATIBILITY_FIXED_SOURCE;
    }
    if (!force && rate == g_rate_requested) return;
    g_rate_requested = rate;
    ANativeWindow_setFrameRate(window, rate, compat);
    LOG("[vk] display rate requested: %.0f Hz%s", rate, gen_on() ? " (frame generation)" : "");
}

bool turned_here() {
    static const char* e = getenv("PAINTSPLASH_DRC_TURN");
    return native_window::kTurned && !(e && *e && std::atoi(e) == 0);
}
int quarter_turns(const VkSurfaceCapabilitiesKHR& caps) {
    if (!(caps.supportedTransforms & caps.currentTransform)) return 0;
    return caps.currentTransform == VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR ? 1 : caps.currentTransform == VK_SURFACE_TRANSFORM_ROTATE_180_BIT_KHR ? 2
         : caps.currentTransform == VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR ? 3 : 0;
}
VkExtent2D turned(VkExtent2D e, int turn) { return turn & 1 ? VkExtent2D{e.height, e.width} : e; }
VkRect2D turned(const VkRect2D& r, VkExtent2D window, int turn) {
    const int32_t x = r.offset.x, y = r.offset.y;
    const int32_t right = (int32_t)(window.width - r.extent.width) - x, below = (int32_t)(window.height - r.extent.height) - y;
    const VkOffset2D at[4] = {{x, y}, {below, x}, {right, below}, {y, right}};
    return {at[turn], turned(r.extent, turn)};
}
void look_for_turn(Swapchain& sc) {
    if (!turned_here() || !sc.sc || sc.stale) return;
    VkSurfaceCapabilitiesKHR caps{};
    if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(R.pd, sc.surface, &caps) == VK_SUCCESS && quarter_turns(caps) != sc.turn) sc.stale = sc.turnOnly = true;
}

std::vector<VkSurfaceFormatKHR> surface_formats(VkSurfaceKHR surface) {
    uint32_t n = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(R.pd, surface, &n, nullptr);
    std::vector<VkSurfaceFormatKHR> all(n);
    vkGetPhysicalDeviceSurfaceFormatsKHR(R.pd, surface, &n, all.data());
    all.resize(n);
    return all;
}

// presents there); else the GamePad's own display
bool ensure_swapchain(Swapchain& sc, bool main = true) {
    if (!sc.window) return false;
    const hdr::Window window = main ? hdr::kGame : hdr::kSecond;
    if (hdr::changed(window) && sc.sc) {
        if (hdr::wanted()) sc.stale = true;
        else hdr::look_at(window, surface_formats(sc.surface));
    }
    if (sc.sc && !sc.stale) {
        hdr::tell_peak(window, sc.sc, false);
        return true;
    }
    const bool turnOnly = std::exchange(sc.turnOnly, false);
    VkSwapchainKHR oldSc = VK_NULL_HANDLE;
    auto retireOld = [&] { if (oldSc) vkDestroySwapchainKHR(R.device, oldSc, nullptr); };
    if (sc.sc) {
        wait_record_idle(false);
        std::lock_guard<std::mutex> lk(R.queueMutex);
        vkQueueWaitIdle(R.queue);
        destroy_swapchain_objects(sc);
        oldSc = sc.sc;
        sc.sc = VK_NULL_HANDLE;
    }
    if (sc.surfaceLost) {
        if (oldSc) LOG("[vk] %ssurface lost: made again", main ? "" : "GamePad display ");
        retireOld();
        oldSc = VK_NULL_HANDLE;
        destroy_swapchain(sc, false);
    }
    if (!sc.surface) {
        if (native_window::create_surface(R.instance, sc.window, &sc.surface) != VK_SUCCESS) { retireOld(); return false; }
        VkBool32 ok = VK_FALSE;
        vkGetPhysicalDeviceSurfaceSupportKHR(R.pd, R.queueFamily, sc.surface, &ok);
        if (!ok) LOG("[vk] warning: queue family %u reports no present support", R.queueFamily);
    }
    if (main) request_display_rate(sc.window, true);
    VkSurfaceCapabilitiesKHR caps{};
    if (const VkResult r = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(R.pd, sc.surface, &caps); r == VK_ERROR_SURFACE_LOST_KHR) {
        swapchain_failed(sc, r);
        retireOld();
        return false;
    }
    uint32_t n = 0;
    const std::vector<VkSurfaceFormatKHR> fmts = surface_formats(sc.surface);
    if (fmts.empty()) { retireOld(); return false; }
    VkSurfaceFormatKHR fmt = fmts[0];
    for (auto& f : fmts)
        if ((f.format == VK_FORMAT_R8G8B8A8_UNORM || f.format == VK_FORMAT_B8G8R8A8_UNORM) &&
            f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
            fmt = f;
            if (sc.format == VK_FORMAT_UNDEFINED || f.format == sc.format) break;
        }
    hdr::look_at(window, fmts);
    const bool inHdr = hdr::choose(window, fmts, fmt);
    // the window's size in its current orientation; the compositor applies any rotation not drawn here
    VkExtent2D ext = native_window::extent(sc.window, caps);
    if (!ext.width || !ext.height) { retireOld(); return false; }
    vkGetPhysicalDeviceSurfacePresentModesKHR(R.pd, sc.surface, &n, nullptr);
    std::vector<VkPresentModeKHR> modes(n);
    vkGetPhysicalDeviceSurfacePresentModesKHR(R.pd, sc.surface, &n, modes.data());
    // the game paces itself (GX2 flips are timed in gx2_core.cpp): don't let presentation block it.
    // With frame generation the present thread paces the frames and each one must be shown: FIFO.
    const auto offers = [&](VkPresentModeKHR m) { return std::find(modes.begin(), modes.end(), m) != modes.end(); };
    if (main) {
        g_has_mailbox = offers(VK_PRESENT_MODE_MAILBOX_KHR);
        g_has_immediate = offers(VK_PRESENT_MODE_IMMEDIATE_KHR);
    }
    VkPresentModeKHR mode = VK_PRESENT_MODE_FIFO_KHR;
    const bool vsync = g_vsync_chosen.load() ? g_vsync.load() : vsync_by_rate();
    if (native_window::kCanTear && g_vsync_chosen.load() && !g_vsync.load() && !(main && gen_on()) && offers(VK_PRESENT_MODE_IMMEDIATE_KHR)) mode = VK_PRESENT_MODE_IMMEDIATE_KHR;
    for (auto m : modes)
        if (m == VK_PRESENT_MODE_MAILBOX_KHR && (native_window::mailbox_never_tears() || !(main && gen_on()) && !(vsync && (main || !native_window::kHiddenBlocks)))) mode = m;

    VkSwapchainCreateInfoKHR ci{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    ci.surface = sc.surface;
    ci.minImageCount = std::max(caps.minImageCount, !main || !gen_paced() || mode != VK_PRESENT_MODE_FIFO_KHR ? 3u : gen_multiplier() > 2 ? 10u : rp::enabled() ? 8u : 6u);
    if (main && rp::enabled()) ci.minImageCount = std::max(ci.minImageCount, caps.minImageCount + (uint32_t)rp::multiplier());
    if (caps.maxImageCount) ci.minImageCount = std::min(ci.minImageCount, caps.maxImageCount);
    ci.imageFormat = fmt.format;
    ci.imageColorSpace = fmt.colorSpace;
    // in HDR the main window too: a display chip may turn a picture by way of a copy with 8 bits, before it knows of HDR
    const int turn = (!main || inHdr) && turned_here() ? quarter_turns(caps) : 0;
    ci.imageExtent = turned(ext, turn);
    ci.imageArrayLayers = 1;
    ci.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    ci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ci.preTransform = (caps.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR) ? VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR
                                                                                        : caps.currentTransform;
    if (turn) ci.preTransform = caps.currentTransform;
    ci.compositeAlpha = VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;  // Android often offers only INHERIT
    for (VkCompositeAlphaFlagBitsKHR a : {VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR, VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR,
                                          VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR, VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR})
        if (caps.supportedCompositeAlpha & a) {
            ci.compositeAlpha = a;
            break;
        }
    ci.presentMode = mode;
    ci.clipped = VK_TRUE;
    ci.oldSwapchain = oldSc;
    if (const VkResult r = vkCreateSwapchainKHR(R.device, &ci, nullptr, &sc.sc); r != VK_SUCCESS) {
        sc.sc = VK_NULL_HANDLE;
        if (inHdr) hdr::refused(window, r);
        swapchain_failed(sc, r);
        retireOld();
        return false;
    }
    retireOld();
    hdr::created(window, fmt, inHdr);
    hdr::tell_peak(window, sc.sc, true);
    const bool hdrWindow = hdr::live(window);
    if (!turnOnly || ext.width != sc.extent.width || ext.height != sc.extent.height) sc.generation++;
    if (sc.format != fmt.format || sc.hdr != hdrWindow) {
        if (sc.pass) vkDestroyRenderPass(R.device, sc.pass, nullptr);
        if (sc.pipeline) vkDestroyPipeline(R.device, sc.pipeline, nullptr);
        if (sc.pipelineFast) vkDestroyPipeline(R.device, sc.pipelineFast, nullptr);
        if (sc.passNoClear) vkDestroyRenderPass(R.device, sc.passNoClear, nullptr);
        if (sc.pipelineNoClear) vkDestroyPipeline(R.device, sc.pipelineNoClear, nullptr);
        if (sc.pipelineNoClearFast) vkDestroyPipeline(R.device, sc.pipelineNoClearFast, nullptr);
        auto make_pass = [&](VkAttachmentLoadOp loadOp, VkRenderPass& pass, VkPipeline& pipe, VkPipeline& fastPipe) {
            VkAttachmentDescription a{};
            a.format = fmt.format; a.samples = VK_SAMPLE_COUNT_1_BIT;
            a.loadOp = loadOp; a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE; a.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
            a.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED; a.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
            VkAttachmentReference ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
            VkSubpassDescription sp{};
            sp.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS; sp.colorAttachmentCount = 1; sp.pColorAttachments = &ref;
            VkSubpassDependency dep{VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                                    VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 0};
            VkRenderPassCreateInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
            rp.attachmentCount = 1; rp.pAttachments = &a; rp.subpassCount = 1; rp.pSubpasses = &sp; rp.dependencyCount = 1; rp.pDependencies = &dep;
            VK_CHECK(vkCreateRenderPass(R.device, &rp, nullptr, &pass));
            pipe = create_present_pipeline(pass, false, false, hdrWindow);
            fastPipe = hdrWindow ? VK_NULL_HANDLE : create_present_pipeline(pass, false, true);
        };
        make_pass(VK_ATTACHMENT_LOAD_OP_CLEAR, sc.pass, sc.pipeline, sc.pipelineFast);
        make_pass(VK_ATTACHMENT_LOAD_OP_DONT_CARE, sc.passNoClear, sc.pipelineNoClear, sc.pipelineNoClearFast);
        sc.format = fmt.format;
        sc.hdr = hdrWindow;
    }
    sc.extent = ext;
    sc.turn = turn;
    vkGetSwapchainImagesKHR(R.device, sc.sc, &n, nullptr);
    sc.images.resize(n);
    vkGetSwapchainImagesKHR(R.device, sc.sc, &n, sc.images.data());
    for (VkImage img : sc.images) {
        VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vi.image = img;
        vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vi.format = fmt.format;
        vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VkImageView v;
        VK_CHECK(vkCreateImageView(R.device, &vi, nullptr, &v));
        sc.views.push_back(v);
        VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        fi.renderPass = sc.pass;
        fi.attachmentCount = 1;
        fi.pAttachments = &v;
        fi.width = ci.imageExtent.width;
        fi.height = ci.imageExtent.height;
        fi.layers = 1;
        VkFramebuffer fb;
        VK_CHECK(vkCreateFramebuffer(R.device, &fi, nullptr, &fb));
        sc.fbs.push_back(fb);
        fi.renderPass = sc.passNoClear; VkFramebuffer fbNc;
        VK_CHECK(vkCreateFramebuffer(R.device, &fi, nullptr, &fbNc)); sc.fbsNoClear.push_back(fbNc);
        VkSemaphoreCreateInfo si{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        VkSemaphore s;
        VK_CHECK(vkCreateSemaphore(R.device, &si, nullptr, &s));
        sc.renderDone.push_back(s);
    }
    sc.stale = sc.covered = false;
    sc.fifo = mode == VK_PRESENT_MODE_FIFO_KHR;
    sc.shownId = sc.seenId = 0;
    sc.behind = INT64_MAX;
    sc.seenAt = std::chrono::steady_clock::now().time_since_epoch() / std::chrono::nanoseconds(1);
    sc.atOnce = n > caps.minImageCount ? n - caps.minImageCount + 1 : 1;
    LOG("[vk] %sswapchain %ux%u, %u images, format %d, %s, display transform %d%s, generation %llu", main ? "" : "GamePad display ", ext.width, ext.height, n, (int)fmt.format,
        mode == VK_PRESENT_MODE_MAILBOX_KHR ? "mailbox" : mode == VK_PRESENT_MODE_IMMEDIATE_KHR ? "immediate" : "fifo", (int)caps.currentTransform, turn ? " (drawn turned)" : "", (unsigned long long)sc.generation);
    return true;
}

constexpr uint64_t kCoveredAfter = 100 * 1000000ull;
bool takes_picture(Swapchain& sc, uint64_t waitNs, uint64_t mayWait = 0) {  // mayWait: so many pictures may still be waiting for the display
    if (native_window::covered(sc.window)) return false;
    if (!g_present_wait || !sc.fifo || sc.shownId <= mayWait) return true;
    const VkResult r = vkWaitForPresentKHR(R.device, sc.sc, sc.shownId - mayWait, sc.covered ? 0 : waitNs);
    if ((r == VK_TIMEOUT) != sc.covered && (waitNs || r != VK_TIMEOUT)) {
        sc.covered = r == VK_TIMEOUT;
        LOG("[vk] the window %s", sc.covered ? "is covered: the game goes on without it" : "is seen again");
    }
    return r != VK_TIMEOUT;
}
uint64_t next_shown_id(Swapchain& sc) { return g_present_wait ? ++sc.shownId : 0; }
uint64_t show_drawn(Swapchain& sc, uint32_t image, uint64_t submission, std::atomic<VkResult>& failed, bool count, uint32_t timingId = 0, int64_t desired = 0) {
    const uint64_t before = std::exchange(sc.drawnBefore, submission), after = native_window::kAsksTimes ? before : 0;
    enqueue_record_present({sc.sc, image, timingId, sc.renderDone[image], next_shown_id(sc), desired}, after, &failed, count);
    return after;
}

// letterboxed rect for an image of aspect `a` in the given pixel rect, in 0..1 units of a window of `ext`
// how the TV picture fills its rect (the app's setting): 0 keeps its aspect ratio with bars,
// 1 stretches it over the rect, 2 fills the rect keeping the aspect ratio (the overflow is cut), 3 is a taller or a wider picture (tv_taller, tv_wider)
constexpr int kTaller = 3;
std::atomic<int> g_tv_aspect{0};
std::atomic<float> g_tv_shown_tall{0}, g_dark_sides{0};
float wide_of(const Screen& scr) { return (float)scr.img.width * 9 / ((float)scr.img.height * 16); }
int tv_fit_mode() {
    const int mode = g_tv_aspect.load(std::memory_order_relaxed);
    return mode == kTaller ? 0 : mode;
}
std::atomic<int> g_drc_shape{0};
std::atomic<float> g_drc_spread_aspect{0};
std::atomic<bool> g_drc_spread_whole{false};
float spread_aspect(uint32_t w, uint32_t h) {
    return card_layout::shown_aspect(g_drc_spread_aspect.load(std::memory_order_relaxed), g_drc_spread_whole.load(std::memory_order_relaxed), (float)w, (float)h);
}
std::atomic<bool> g_drc_hidden{false}, g_drc_asleep{false}, g_drc_unseen{false};
std::atomic<uint32_t> g_drc_back{0};
drc_arrival::Arrival g_drc_arrival;
int drc_fit_mode(int shape) { return shape == 1 ? 1 : 0; }

// rect for an image of aspect `a` in the given pixel rect, in 0..1 units of a window of `ext`
void fit(const ScreenRect& r, float a, float out[4], VkExtent2D ext, int mode = 0) {
    float W = (float)ext.width, H = (float)ext.height;
    float x = r.x, y = r.y, w = r.w, h = r.h;
    if (w <= 0 || h <= 0) { x = 0; y = 0; w = W; h = H; }
    bool wider = w / h > a;
    if (mode == 0 ? wider : mode == 2 ? !wider : false) { x += (w - h * a) / 2; w = h * a; }
    else if (mode != 1) { y += (h - w / a) / 2; h = w / a; }
    out[0] = x / W; out[1] = y / H; out[2] = w / W; out[3] = h / H;
}

void fit(const ScreenRect& r, const Screen& scr, float out[4], VkExtent2D ext, int mode) {
    fit(r, (float)scr.img.width / scr.img.height * scr.tall / scr.wide, out, ext, mode);
    out[0] -= out[2] * (scr.wide - 1) / 2;
    out[2] *= scr.wide;
    out[1] -= out[3] * (scr.tall - 1) / 2;
    out[3] *= scr.tall;
    if (!scr.exact) return;
    out[0] = std::round(out[0] * (float)ext.width) / (float)ext.width, out[1] = std::round(out[1] * (float)ext.height) / (float)ext.height;
    out[2] = (float)scr.img.width / (float)ext.width, out[3] = (float)scr.img.height / (float)ext.height;
}

struct TrimRect { int x0 = 0, y0 = 0, x1 = 0, y1 = 0; };
TrimRect trim_pixels(float x, float y, float w, float h, const TrimRect& scissor) {
    constexpr float e = 5e-3f;
    if (!(w > 0) || !(h > 0) || !std::isfinite(x + y + w + h)) return {};
    TrimRect r{int(std::floor(x - 0.5f + e)) + 1, int(std::floor(y - 0.5f + e)) + 1, int(std::ceil(x + w - 0.5f - e)),
               int(std::ceil(y + h - 0.5f - e))};
    r.x0 = std::max(r.x0, scissor.x0), r.y0 = std::max(r.y0, scissor.y0);
    r.x1 = std::min(r.x1, scissor.x1), r.y1 = std::min(r.y1, scissor.y1);
    if (r.x1 <= r.x0 || r.y1 <= r.y0) return {};
    return r;
}
TrimRect trim_outer(float x, float y, float w, float h, const TrimRect& scissor) {
    if (!(w > 0) || !(h > 0) || !std::isfinite(x + y + w + h)) return {};
    TrimRect r{int(std::floor(x)) - 1, int(std::floor(y)) - 1, int(std::ceil(x + w)) + 1, int(std::ceil(y + h)) + 1};
    r.x0 = std::max(r.x0, scissor.x0), r.y0 = std::max(r.y0, scissor.y0);
    r.x1 = std::min(r.x1, scissor.x1), r.y1 = std::min(r.y1, scissor.y1);
    if (r.x1 <= r.x0 || r.y1 <= r.y0) return {};
    return r;
}
bool trim_covers(const std::vector<TrimRect>& opaque, const TrimRect& region) {
    if (region.x1 <= region.x0 || region.y1 <= region.y0) return true;
    if (opaque.empty()) return false;
    std::vector<int> xs{region.x0, region.x1}, ys{region.y0, region.y1};
    for (const auto& r : opaque) {
        if (r.x1 <= r.x0 || r.y1 <= r.y0) continue;
        xs.push_back(std::clamp(r.x0, region.x0, region.x1)), xs.push_back(std::clamp(r.x1, region.x0, region.x1));
        ys.push_back(std::clamp(r.y0, region.y0, region.y1)), ys.push_back(std::clamp(r.y1, region.y0, region.y1));
    }
    std::sort(xs.begin(), xs.end()), xs.erase(std::unique(xs.begin(), xs.end()), xs.end());
    std::sort(ys.begin(), ys.end()), ys.erase(std::unique(ys.begin(), ys.end()), ys.end());
    for (size_t j = 0; j + 1 < ys.size(); ++j)
        for (size_t i = 0; i + 1 < xs.size(); ++i) {
            bool in = false;
            for (const auto& r : opaque)
                if (xs[i] >= r.x0 && xs[i] < r.x1 && ys[j] >= r.y0 && ys[j] < r.y1) { in = true; break; }
            if (!in) return false;
        }
    return true;
}
TrimRect quad_pixels(Screen& scr, const ScreenRect& r, VkExtent2D ext, int mode, bool outer) {
    float pc[4];
    fit(r, scr, pc, ext, mode);
    TrimRect scissor{0, 0, (int)ext.width, (int)ext.height};
    if ((mode == 2 || scr.tall > 1 || scr.wide > 1) && r.w > 0 && r.h > 0) {
        int32_t x0 = std::max(0, (int32_t)r.x), y0 = std::max(0, (int32_t)r.y);
        int32_t x1 = std::min((int32_t)ext.width, (int32_t)(r.x + r.w)), y1 = std::min((int32_t)ext.height, (int32_t)(r.y + r.h));
        scissor = {x0, y0, std::max(x0, x1), std::max(y0, y1)};
    }
    float W = (float)ext.width, H = (float)ext.height;
    return outer ? trim_outer(pc[0] * W, pc[1] * H, pc[2] * W, pc[3] * H, scissor)
                 : trim_pixels(pc[0] * W, pc[1] * H, pc[2] * W, pc[3] * H, scissor);
}

constexpr float kUpscaleSharpness = 0.5f;

std::atomic<uint32_t> g_cut{0};
std::array<float, 2> g_cut_missing{};
float g_cut_white = 0;
bool cut_slides() { return g_cut_missing[0] > 0 || g_cut_missing[1] > 0; }
bool cut_on_top(const ScreenRect& tv, bool drcVisible) {
    return (g_cut.load(std::memory_order_relaxed) & cut_top::kTop) && tv.w >= 0 && !drcVisible && R.tv.img.image && R.drc.img.image;
}

// the console's GamePad view while the game is on another screen, in its controller view (app option "TV picture
// in the controller view"): the TV picture, whole, in the GamePad picture's place (the app dims it over that). Only
// while the TV picture itself is not drawn here and the GamePad picture would be
std::atomic<bool> g_backdrop_tv{false};
static bool backdrop_tv(const ScreenRect& tv, bool drcVisible) {
    return g_backdrop_tv.load(std::memory_order_relaxed) && tv.w < 0 && drcVisible && R.tv.img.image;
}

// present_hdr.frag needs the brightness of white too; the other shaders of this layout do not read it
uint32_t push_size(float (&pc)[18], float scale, hdr::Window window = hdr::kGame) {
    if (!hdr::live(window)) return kPresentPush;
    hdr::push(window, pc + 14, scale);
    return kPresentPushHdr;
}

VkImageView view_of(Screen& scr) {
    if (scr.viewed != scr.img.image) {
        if (scr.view) on_complete([old = scr.view] { vkDestroyImageView(R.device, old, nullptr); });
        scr.view = make_view(scr.img, VK_IMAGE_VIEW_TYPE_2D, 0, 1, {}, VK_IMAGE_ASPECT_COLOR_BIT);
        scr.viewed = scr.img.image;
    }
    return scr.view;
}

// FSR 1: the size a picture is drawn at, if that is larger than it is
constexpr int kTvPlace = 0, kPadPlace = 1, kSecondDisplayPlace = 2;
std::optional<VkExtent2D> drawn_larger(const Screen& scr, const ScreenRect& r, VkExtent2D ext, int mode) {
    if (!looks::enlarges() || !scr.img.image) return std::nullopt;
    float at[4];
    fit(r, scr, at, ext, mode);
    const float w = at[2] * (float)ext.width, h = at[3] * (float)ext.height, most = (float)R.props.limits.maxImageDimension2D;
    if (w < (float)scr.img.width * 1.05f || h < (float)scr.img.height * 1.05f || w > most || h > most) return std::nullopt;
    return VkExtent2D{(uint32_t)std::lround(w), (uint32_t)std::lround(h)};
}
Screen& enlarge(Screen& scr, const looks::Source& from, VkExtent2D size, bool bright, int place, bool between = false) {
    static Screen large[looks::kPlaces][2];
    const looks::Enlarged made = looks::enlarge(from, size.width, size.height, bright, place, between);
    if (!made.img) return scr;
    Screen& to = large[place][between];
    to.img = *made.img;
    to.view = made.view;
    to.viewed = made.img->image;
    to.fill = scr.fill, to.dark = scr.dark, to.tall = scr.tall, to.wide = scr.wide;
    to.exact = true;
    to.scale = bright ? 1 / hdr::kKept : 1;
    return to;
}
// The picture to draw instead of `scr`, which is ready to be sampled; before the pass that draws it
Screen& enlarged(Screen& scr, const ScreenRect& r, VkExtent2D ext, int mode, bool bright, int place) {
    const auto size = drawn_larger(scr, r, ext, mode);
    return size ? enlarge(scr, {view_of(scr), scr.img.width, scr.img.height, scr.srgb}, *size, bright, place) : scr;
}

void turn_push(float* pc, int turn) {
    constexpr float kTurn[4] = {1, 0, -1, 0};
    pc[10] = kTurn[turn], pc[11] = turn ? kTurn[turn - 1] : 0;
}

void draw_screen(VkCommandBuffer cmd, Screen& scr, const ScreenRect& r, VkExtent2D ext, int mode = 0, float aspect = 0, bool edges = false, std::array<float, 2> cut = {}, int turn = 0, bool shade = false, VkPipeline fullPipe = VK_NULL_HANDLE, VkPipeline fastPipe = VK_NULL_HANDLE, hdr::Window window = hdr::kGame) {
    if (!scr.img.image) return;
    float pc[18];
    if (aspect > 0) fit(r, aspect, pc, ext, mode);
    else fit(r, scr, pc, ext, mode);
    const bool larger = mode == 2 || (aspect <= 0 && (scr.tall > 1 || scr.wide > 1));
    if (larger) {  // than its rect: cut at the rect
        VkRect2D sc{{0, 0}, ext};
        if (r.w > 0 && r.h > 0) {
            int32_t x0 = std::max(0, (int32_t)r.x), y0 = std::max(0, (int32_t)r.y);
            int32_t x1 = std::min((int32_t)ext.width, (int32_t)(r.x + r.w)), y1 = std::min((int32_t)ext.height, (int32_t)(r.y + r.h));
            sc = {{x0, y0}, {(uint32_t)std::max(0, x1 - x0), (uint32_t)std::max(0, y1 - y0)}};
        }
        sc = turned(sc, ext, turn);
        vkCmdSetScissor(cmd, 0, 1, &sc);
    }
    pc[4] = scr.srgb ? 1.0f : 0.0f;
    pc[5] = shade ? -1 : kUpscaleSharpness;
    pc[6] = shade ? 0 : scr.dark;
    pc[7] = edges ? 1.0f : 0.0f;
    pc[8] = cut[0], pc[9] = cut[1];
    turn_push(pc, turn);
    pc[12] = wide_of(scr), pc[13] = pc[12] > 1.01f ? g_dark_sides.load(std::memory_order_relaxed) : 0;
    const bool useFast = fastPipe && !shade && pc[4] == 0.0f && pc[6] == 0.0f && pc[13] == 0.0f && cut[0] == 0.0f && cut[1] == 0.0f &&
                         (float)scr.img.width >= (float)ext.width * std::abs(pc[2]) * 0.96f &&
                         (float)scr.img.height >= (float)ext.height * std::abs(pc[3]) * 0.96f;
    if (useFast) vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, fastPipe);
    else if (fullPipe) vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, fullPipe);
    VkDescriptorSet set = alloc_descriptor_set(g_present_dsl);
    VkDescriptorImageInfo ii{R.linearClamp, view_of(scr), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    w.dstSet = set;
    w.descriptorCount = 1;
    w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    w.pImageInfo = &ii;
    vkUpdateDescriptorSets(R.device, 1, &w, 0, nullptr);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g_present_layout, 0, 1, &set, 0, nullptr);
    vkCmdPushConstants(cmd, g_present_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, push_size(pc, scr.scale, window), pc);
    vkCmdDraw(cmd, 4, 1, 0, 0);
    if (larger) {
        VkRect2D full{{0, 0}, turned(ext, turn)};
        vkCmdSetScissor(cmd, 0, 1, &full);
    }
}

// performance overlay: frames presented (game frames, or with frame generation all presented frames)
std::atomic<uint64_t> g_presents{0};
void count_present() { g_presents.fetch_add(1, std::memory_order_relaxed); }
std::atomic<VkResult> g_present_failed{VK_SUCCESS}, g_drc_present_failed{VK_SUCCESS};

constexpr uint32_t kMainWindow = 1, kDrcWindow = 2;
std::atomic<uint32_t> g_unshown{0};
std::atomic<int> g_show_tries{0};

bool g_off_tv_drawn = false, g_off_tv_layout = false, g_page_drawn = false, g_scene_covered = false;
uint64_t g_tv_from = 0, g_pad_from = 0;
bool g_pad_left_out = false, g_pad_old = false;

bool keep_last_picture() {
    constexpr int kPatience = 30;
    static int kept = 0;
    const std::unique_lock<std::mutex> wl = window_for_drawing();
    if (g_off_tv_drawn == g_off_tv_layout && !(g_pad_old && (g_drc_visible || (g_cut.load(std::memory_order_relaxed) & cut_top::kTop)))) kept = 0;
    else if (kept < native_rate::pictures(kPatience)) return ++kept;
    return false;
}

// With one picture the game draws it as the GamePad's: the setting for the TV picture shapes that one too.
// Fill never cuts a page that is there to be touched: its buttons are at the edges.
std::atomic<bool> g_only_picture{false};  // set with the layout, read by the render thread and the app without the window lock
int only_picture_mode() {
    if (!g_only_picture.load(std::memory_order_relaxed) || g_backdrop_tv.load(std::memory_order_relaxed)) return 0;
    const int mode = tv_fit_mode();
    using namespace game_state;
    return mode == 2 && (now() & (kMenu | kChoosing | kLooking | kCardsLeaving | kCutout)) ? 0 : mode;
}

std::atomic<DrcPage*> g_page{nullptr};
DrcPage* page_over_game() {
    DrcPage* const page = g_page.load(std::memory_order_acquire);
    if (!page) return nullptr;
    page->changed();
    return page->covers() ? page : nullptr;
}

struct WindowPicture {
    uint32_t image = 0;
    uint64_t life = 0, submitId = 0;
    VkSemaphore free = VK_NULL_HANDLE;
    const Image* own = nullptr;
};
bool take_window_picture(WindowPicture& to, uint64_t waitNs) {
    VkSemaphore acquire;
    if (!g_acquire_free.empty()) {
        acquire = g_acquire_free.back();
        g_acquire_free.pop_back();
    } else {
        VkSemaphoreCreateInfo si{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        VK_CHECK(vkCreateSemaphore(R.device, &si, nullptr, &acquire));
    }
    uint32_t idx = 0;
    // a short timeout: a window that isn't being composited must not stall the game
    VkResult r;
    {
        std::lock_guard<std::mutex> sl(R.swapchainMutex);
        r = vkAcquireNextImageKHR(R.device, g_sc.sc, waitNs, acquire,
                                  VK_NULL_HANDLE, &idx);
    }
    if (r == VK_ERROR_OUT_OF_DATE_KHR || r == VK_TIMEOUT || r == VK_NOT_READY || r < 0) {
        if (r != VK_TIMEOUT && r != VK_NOT_READY) swapchain_failed(g_sc, r);
        g_acquire_free.push_back(acquire);  // unsignaled
        return false;
    }
    // SUBOPTIMAL is normal on Android when the compositor rotates the image (identity pre-transform):
    // recreate only when the window size changed
    if (r == VK_SUBOPTIMAL_KHR && ((uint32_t)ANativeWindow_getWidth(g_sc.window) != g_sc.extent.width ||
                                   (uint32_t)ANativeWindow_getHeight(g_sc.window) != g_sc.extent.height))
        g_sc.stale = true;
    to = {idx, g_sc.life, 0, acquire};
    return true;
}

struct Composed {
    ScreenRect first, second;
    int tvMode = 0, secondMode = 0;
    bool tv = false, hidden = false, second_drawn = false, cut = false, backdrop = false;
    Screen* pad = nullptr;  // the GamePad's picture, or that enlarged
};

// our own pages are blended display encoded: in HDR they are drawn aside first, with what is `under` them
Screen g_page_aside[2];
Screen& page_aside(DrcPage& page, VkExtent2D size, hdr::Window window = hdr::kGame, const std::function<void(VkCommandBuffer, VkRenderPass)>& under = {}) {
    static VkRenderPass pass = VK_NULL_HANDLE;
    static VkFramebuffer frames[2] = {};
    VkFramebuffer& frame = frames[window];
    constexpr VkFormat kFormat = VK_FORMAT_R8G8B8A8_UNORM;
    if (!pass) {
        VkAttachmentDescription a{0, kFormat, VK_SAMPLE_COUNT_1_BIT, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_ATTACHMENT_STORE_OP_STORE, VK_ATTACHMENT_LOAD_OP_DONT_CARE,
                                  VK_ATTACHMENT_STORE_OP_DONT_CARE, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        const VkAttachmentReference ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkSubpassDescription sp{};
        sp.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        sp.colorAttachmentCount = 1;
        sp.pColorAttachments = &ref;
        VkRenderPassCreateInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        rp.attachmentCount = rp.subpassCount = 1;
        rp.pAttachments = &a;
        rp.pSubpasses = &sp;
        VK_CHECK(vkCreateRenderPass(R.device, &rp, nullptr, &pass));
    }
    Screen& to = g_page_aside[window];
    if (!to.img.image || to.img.width != size.width || to.img.height != size.height) {
        if (to.img.image) retire_image(std::exchange(to.img, Image{}));
        if (frame) on_complete([frame = std::exchange(frame, VK_NULL_HANDLE)] { vkDestroyFramebuffer(R.device, frame, nullptr); });
        if (!create_image(to.img, VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D, kFormat, size.width, size.height, 1, 1, 1, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                          false, false, false))
            fatal("no memory for the menu (%u x %u)", size.width, size.height);
        if (to.view) on_complete([old = to.view] { vkDestroyImageView(R.device, old, nullptr); });
        to.view = make_view(to.img, VK_IMAGE_VIEW_TYPE_2D, 0, 1, {}, VK_IMAGE_ASPECT_COLOR_BIT);
        to.viewed = to.img.image;
        VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        fi.renderPass = pass;
        fi.attachmentCount = 1;
        fi.pAttachments = &to.view;
        fi.width = size.width;
        fi.height = size.height;
        fi.layers = 1;
        VK_CHECK(vkCreateFramebuffer(R.device, &fi, nullptr, &frame));
    }
    prepare(to.img, Use::COLOR);
    end_pass();
    VkCommandBuffer cmd = command_buffer();
    VkClearValue clear{};
    clear.color = {{0, 0, 0, 1}};
    VkRenderPassBeginInfo bi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    bi.renderPass = pass;
    bi.framebuffer = frame;
    bi.renderArea = {{0, 0}, size};
    bi.clearValueCount = 1;
    bi.pClearValues = &clear;
    vkCmdBeginRenderPass(cmd, &bi, VK_SUBPASS_CONTENTS_INLINE);
    if (under) under(cmd, pass);
    page.draw(cmd, pass, kFormat, size);
    vkCmdEndRenderPass(cmd);
    prepare(to.img, Use::SAMPLED);
    return to;
}

// gamescope tells a new refresh rate or a limit only here, not to the window
void look_at_refresh(Swapchain& sc) {
    constexpr uint64_t kNotToldYet = 16666666;  // what the layer says of a new swapchain; before 3.17.4 gamescope tells it only a rate that has changed
    static uint32_t pictures = 0;
    static uint64_t told = 0;
    if (!native_window::kCanTear || !g_display_timing || ++pictures % 64) return;
    VkRefreshCycleDurationGOOGLE cycle{};
    {
        std::unique_lock<std::mutex> sl(R.swapchainMutex, std::try_to_lock);
        if (!sl || vkGetRefreshCycleDurationGOOGLE(R.device, sc.sc, &cycle) != VK_SUCCESS) return;
    }
    if (cycle.refreshDuration != kNotToldYet) told = cycle.refreshDuration;
    if (!told) return;
    const bool slow = 1e9 / told < 30 * native_rate::parts() * 0.998;
    if (g_refresh_too_slow.exchange(slow) != slow && g_vsync_by_rate.load() && !g_vsync_chosen.load()) g_present_failed = VK_ERROR_OUT_OF_DATE_KHR;
}

// record the window image and submit the frame; false if there is no window to present to
bool draw_window(WindowPicture& to, uint64_t waitNs, const char* what, DrcPage* page = nullptr, Composed* composed = nullptr) {
    if (const VkResult r = g_present_failed.exchange(VK_SUCCESS, std::memory_order_acquire); r < 0) swapchain_failed(g_sc, r);
    else if (r == VK_SUBOPTIMAL_KHR && g_sc.hdr) look_for_turn(g_sc);
    if (!ensure_swapchain(g_sc)) return false;
    request_display_rate(g_sc.window, false);
    if (native_window::covered(g_sc.window) || ((waitNs || g_sc.covered) && !takes_picture(g_sc, waitNs ? kCoveredAfter : 0, 1))) return false;
    look_at_refresh(g_sc);
    if (!take_window_picture(to, waitNs)) return false;
    const uint32_t idx = to.image;
    if (R.tv.img.image) prepare(R.tv.img, Use::SAMPLED);
    if (R.drc.img.image) prepare(R.drc.img, Use::SAMPLED);
    if (page) page->prepare();
    Screen* const aside = page && hdr::live() ? &page_aside(*page, g_sc.extent) : nullptr;
    if (!page && g_page_aside[hdr::kGame].img.image) retire_image(std::exchange(g_page_aside[hdr::kGame].img, Image{}));
    VkClearValue clear{};
    clear.color = {{0, 0, 0, 1}};
    const int tvMode = tv_fit_mode();
    const bool backdrop = backdrop_tv(g_tv_rect, g_drc_visible);
    const bool cut = cut_on_top(g_tv_rect, g_drc_visible), drcVisible = g_drc_visible || cut;
    const ScreenRect drcRect = cut ? g_tv_rect : g_drc_rect;
    const bool secondDrawn = backdrop ? (bool)R.tv.img.image : (drcVisible && (bool)R.drc.img.image);
    const int secondMode = only_picture_mode();
    Screen& tv = !page && g_tv_rect.w >= 0 ? enlarged(R.tv, g_tv_rect, g_sc.extent, tvMode, hdr::live(), kTvPlace) : R.tv;
    Screen& pad = !page && !backdrop && drcVisible ? enlarged(R.drc, drcRect, g_sc.extent, secondMode, hdr::live(), kPadPlace) : R.drc;
    Screen& secondScr = backdrop ? R.tv : pad;
    end_pass();
    VkCommandBuffer cmd = command_buffer();
    TrimRect secondPx = secondDrawn ? quad_pixels(secondScr, drcRect, g_sc.extent, secondMode, false) : TrimRect{};
    const bool tvDrawn = g_tv_rect.w >= 0 && R.tv.img.image && !(cut && !cut_slides() && trim_covers({secondPx}, quad_pixels(tv, g_tv_rect, g_sc.extent, tvMode, true)));
    TrimRect tvPx = tvDrawn ? quad_pixels(tv, g_tv_rect, g_sc.extent, tvMode, false) : TrimRect{};
    const bool hideTv = !cut && tvDrawn && secondDrawn && trim_covers({secondPx}, quad_pixels(tv, g_tv_rect, g_sc.extent, tvMode, true));
    std::vector<TrimRect> drawnPx;
    if (tvDrawn) drawnPx.push_back(tvPx); if (secondDrawn) drawnPx.push_back(secondPx);
    const bool covered = !page && g_sc.passNoClear && trim_covers(drawnPx, TrimRect{0, 0, (int)g_sc.extent.width, (int)g_sc.extent.height});
    const VkExtent2D out = turned(g_sc.extent, g_sc.turn);
    VkRenderPassBeginInfo bi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    bi.renderPass = covered ? g_sc.passNoClear : g_sc.pass;
    bi.framebuffer = covered ? g_sc.fbsNoClear[idx] : g_sc.fbs[idx];
    bi.renderArea = {{0, 0}, out};
    bi.clearValueCount = 1;
    bi.pClearValues = &clear;
    const ProfName name(what);
    vkCmdBeginRenderPass(cmd, &bi, VK_SUBPASS_CONTENTS_INLINE);
    VkViewport vp{0, 0, (float)out.width, (float)out.height, 0, 1};
    VkRect2D sc{{0, 0}, out};
    vkCmdSetViewport(cmd, 0, 1, &vp);
    vkCmdSetScissor(cmd, 0, 1, &sc);
    if (aside && g_sc.pipeline) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g_sc.pipeline);
        draw_screen(cmd, *aside, {0, 0, (float)g_sc.extent.width, (float)g_sc.extent.height}, g_sc.extent, 1, 0, false, {}, g_sc.turn);
    } else if (page) page->draw(cmd, g_sc.pass, g_sc.format, g_sc.extent);
    else if (VkPipeline pipe = covered ? g_sc.pipelineNoClear : g_sc.pipeline) {
        VkPipeline fastPipe = covered ? g_sc.pipelineNoClearFast : g_sc.pipelineFast;
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
        if (tvDrawn && !hideTv) draw_screen(cmd, tv, g_tv_rect, g_sc.extent, tvMode, 0, false, {}, g_sc.turn, false, pipe, fastPipe);
        if (backdrop) draw_screen(cmd, R.tv, g_drc_rect, g_sc.extent, 0, 0, false, {}, g_sc.turn, false, pipe, fastPipe);
        else if (drcVisible) draw_screen(cmd, pad, drcRect, g_sc.extent, secondMode, 0, false, cut ? g_cut_missing : std::array<float, 2>{}, g_sc.turn, false, pipe, fastPipe);
        if (hideTv) draw_screen(cmd, tv, g_tv_rect, g_sc.extent, tvMode, 0, false, {}, g_sc.turn, false, pipe, fastPipe);
    }
    vkCmdEndRenderPass(cmd);
    on_complete([free = to.free] { g_acquire_free.push_back(free); });
    to.submitId = submit({to.free}, {g_sc.renderDone[idx]});
    if (composed) *composed = {g_tv_rect, drcRect, tvMode, secondMode, tvDrawn, hideTv, secondDrawn, cut, backdrop, &pad};
    return true;
}

bool present_frame(DrcPage* page = nullptr) {
    const std::unique_lock<std::mutex> wl = window_for_drawing();
    WindowPicture picture;
    if (!draw_window(picture, 100 * 1000000ull, "to the display", page)) return false;
    show_drawn(g_sc, picture.image, picture.submitId, g_present_failed, true);
    g_unshown &= ~kMainWindow;
    return true;
}

// The GamePad picture on its own display (dual-screen devices): once per game frame, after the main
// window. It must never hold up the game: a short acquire timeout, mailbox where offered, and a
// frame that can't be shown is skipped.
std::atomic<bool> g_drc_window_tv{false}, g_drc_entry{false};
float g_drc_entry_paper = 1;

// the GamePad window's cost on this thread (the detailed log): time waiting for a free image, time handing the
// picture over, pictures skipped for want of a free image
std::atomic<uint64_t> g_extra_acquire_ns{0}, g_extra_present_ns{0}, g_extra_skipped{0}, g_extra_shown{0};

// when the pictures of a window were on the display, each told once
uint32_t past_times(VkSwapchainKHR of, VkPastPresentationTimingGOOGLE (&t)[16]) {
    // never room for more than there are: gamescope's layer before 3.17 removes as many as there is room for and destroys memory
    uint32_t n = 0;
    if (vkGetPastPresentationTimingGOOGLE(R.device, of, &n, nullptr) != VK_SUCCESS || !n) return 0;
    n = std::min<uint32_t>(n, std::size(t));
    const VkResult r = vkGetPastPresentationTimingGOOGLE(R.device, of, &n, t);
    return r == VK_SUCCESS || r == VK_INCOMPLETE ? n : 0;
}

drc_arrival::State look_for_drc_picture() {
    if (std::unique_lock<std::mutex> sl(R.swapchainMutex, std::try_to_lock); sl && g_drc_arrival.timed() && g_sc_drc.sc && !g_sc_drc.stale) {
        VkPastPresentationTimingGOOGLE t[16];
        for (uint32_t i = 0, n = past_times(g_sc_drc.sc, t); i < n; i++)
            if (g_drc_arrival.reported(t[i].presentID)) LOG("[vk] GamePad display: Android has displayed the picture for its new size");
    }
    return g_drc_arrival.look(frames_finished(), std::chrono::steady_clock::now(), drc_physical(), g_sc_drc.generation);
}

std::atomic<DrcPage*> g_drc_page{nullptr};
std::atomic<DrcMarks*> g_drc_marks{nullptr};

bool begin_over(VkCommandBuffer cmd, VkRenderPass pass, bool shade);
void present_drc_window() {
    const std::unique_lock<std::mutex> wl = window_for_drawing();
    Swapchain& sc = g_sc_drc;
    if (g_drc_unseen.load(std::memory_order_relaxed)) return;
    if (const VkResult r = g_drc_present_failed.exchange(VK_SUCCESS, std::memory_order_acquire); r < 0) swapchain_failed(sc, r);
    else if (r == VK_SUBOPTIMAL_KHR) look_for_turn(sc);
    DrcPage* const page = g_drc_page.load(std::memory_order_acquire);
    if (page && !page->changed() && !sc.stale && !(g_unshown & kDrcWindow)) return;
    const uint32_t cut = !R.tv.img.image ? 0 : g_cut.load(std::memory_order_relaxed);
    const bool paper = cut & cut_top::kTop;
    const bool entry = !paper && R.tv.img.image && g_drc_entry.load(std::memory_order_relaxed);
    const bool tvInDrc = paper || entry || g_drc_window_tv.load(std::memory_order_relaxed);
    const bool around = (cut & cut_top::kSheet) && !tvInDrc && g_drc_shape.load(std::memory_order_relaxed) == 2 && g_drc_spread_aspect.load(std::memory_order_relaxed) <= 0;
    Screen& shown = tvInDrc ? R.tv : R.drc;
    if (!sc.window || !shown.img.image || !ensure_swapchain(sc, false)) return;
    const bool covered = !tvInDrc && (g_pad_old || (!(cut & cut_top::kSheet) && g_drc_hidden.load(std::memory_order_relaxed)));
    const uint32_t back = covered ? g_drc_back.load(std::memory_order_relaxed) : 0;
    if (covered && !page && sc.hiddenGeneration == sc.generation && sc.hiddenBack == back && !(g_unshown & kDrcWindow) &&
        look_for_drc_picture() == drc_arrival::kShown) return;
    if (!sc.acquireFence) {
        VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        VK_CHECK(vkCreateFence(R.device, &fi, nullptr, &sc.acquireFence));
    }
    uint32_t idx = 0;
    VkResult r;
    const auto clock = [counts = platform::detailed_log()] { return counts ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{}; };
    auto t0 = clock();
    if (!sc.acquirePending) {
        if (!takes_picture(sc, 0)) {
            g_extra_skipped.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        // no waiting: without a free image this picture is skipped
        {
            std::lock_guard<std::mutex> sl(R.swapchainMutex);
            r = vkAcquireNextImageKHR(R.device, sc.sc, 0, VK_NULL_HANDLE, sc.acquireFence, &idx);
        }
        if (r == VK_TIMEOUT || r == VK_NOT_READY) {
            g_extra_skipped.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        if (r == VK_ERROR_OUT_OF_DATE_KHR || r < 0) {
            swapchain_failed(sc, r);
            return;
        }
        if (r == VK_SUBOPTIMAL_KHR && ((uint32_t)ANativeWindow_getWidth(sc.window) != sc.extent.width ||
                                       (uint32_t)ANativeWindow_getHeight(sc.window) != sc.extent.height))
            sc.stale = true;
        sc.acquirePending = true;
        sc.acquiredIdx = idx;
    }
    // the image is ours once its fence is signalled; until then later frames look again
    r = vkGetFenceStatus(R.device, sc.acquireFence);
    auto t1 = clock();
    g_extra_acquire_ns.fetch_add((uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count(), std::memory_order_relaxed);
    if (r != VK_SUCCESS) {
        g_extra_skipped.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    vkResetFences(R.device, 1, &sc.acquireFence);
    sc.acquirePending = false;
    idx = sc.acquiredIdx;
    g_extra_shown.fetch_add(1, std::memory_order_relaxed);
    prepare(shown.img, Use::SAMPLED);
    if (around) prepare(R.tv.img, Use::SAMPLED);
    if (page) page->prepare();
    const float made = g_drc_spread_aspect.load(std::memory_order_relaxed);
    const bool right = tvInDrc || card_layout::made_for(made, g_drc_spread_whole.load(std::memory_order_relaxed), (float)sc.extent.width, (float)sc.extent.height);
    const uint32_t size = drc_physical();
    look_for_drc_picture();
    const uint32_t timingId = g_drc_arrival.presented(right && size == (sc.extent.width << 16 | sc.extent.height), size, sc.generation, frames_submitted() + 1, g_display_timing);
    const int mode = paper ? 2 : tvInDrc ? 0 : shown.fill ? 1 : drc_fit_mode(g_drc_shape.load(std::memory_order_relaxed));
    const float aspect = tvInDrc ? 0 : spread_aspect(sc.extent.width, sc.extent.height);
    Screen& large = !page && !covered && !entry && right && !around && aspect <= 0 ? enlarged(shown, ScreenRect{}, sc.extent, mode, hdr::live(hdr::kSecond), kSecondDisplayPlace) : shown;
    const auto picture = [&](VkCommandBuffer cmd, int turn, VkPipeline pipe, VkPipeline fast) {
        if (entry) {
            const float w = (float)sc.extent.width, h = (float)sc.extent.height, k = std::max(w / 16, h / 9);
            const ScreenRect all{(w - 16 * k) / 2, h - 9 * k, 16 * k, 9 * k};
            draw_screen(cmd, shown, all, sc.extent, 0, 0, false, {}, turn, false, pipe, fast, hdr::kSecond);
            if (const float edge = std::floor(all.x + all.w * g_drc_entry_paper); g_drc_entry_paper < 1 && edge < w) {
                const int32_t x = (int32_t)std::max(0.0f, edge);
                const VkRect2D rest = turned({{x, 0}, {sc.extent.width - x, sc.extent.height}}, sc.extent, turn);
                vkCmdSetScissor(cmd, 0, 1, &rest);
                draw_screen(cmd, shown, {(float)x, all.y, all.w * 40, all.h}, sc.extent, 1, 0, false, {}, turn, false, pipe, fast, hdr::kSecond);
            }
        } else if (!right && !covered) {
            draw_screen(cmd, shown, ScreenRect{}, sc.extent, 0, made, true, {}, turn, false, pipe, fast, hdr::kSecond);
        } else if (!covered) {
            if (around) draw_screen(cmd, R.tv, ScreenRect{}, sc.extent, 2, 0, false, {}, turn, false, pipe, fast, hdr::kSecond);
            draw_screen(cmd, large, ScreenRect{}, sc.extent, mode, aspect, false, around ? g_cut_missing : std::array<float, 2>{}, turn, false, pipe, fast, hdr::kSecond);
        }
    };
    float ground[3] = {(back >> 16 & 0xFF) / 255.0f, (back >> 8 & 0xFF) / 255.0f, (back & 0xFF) / 255.0f};
    if (!covered && g_cut_white > 0) std::fill_n(ground, 3, g_cut_white);
    Screen* aside = nullptr;
    if (page && sc.hdr) {
        aside = &page_aside(*page, sc.extent, hdr::kSecond, [&](VkCommandBuffer cmd, VkRenderPass pass) {
            if (page->covers()) return;
            const VkRect2D all{{0, 0}, sc.extent};
            const VkClearAttachment fill{VK_IMAGE_ASPECT_COLOR_BIT, 0, {.color = {{ground[0], ground[1], ground[2], 1}}}};
            const VkClearRect whole{all, 0, 1};
            vkCmdClearAttachments(cmd, 1, &fill, 1, &whole);
            if (!begin_over(cmd, pass, false)) return;
            const VkViewport vp{0, 0, (float)all.extent.width, (float)all.extent.height, 0, 1};
            vkCmdSetViewport(cmd, 0, 1, &vp);
            vkCmdSetScissor(cmd, 0, 1, &all);
            picture(cmd, 0, VK_NULL_HANDLE, VK_NULL_HANDLE);
        });
    } else if (g_page_aside[hdr::kSecond].img.image) {
        retire_image(std::exchange(g_page_aside[hdr::kSecond].img, Image{}));
    }
    end_pass();
    VkCommandBuffer cmd = command_buffer();
    hdr::encode(hdr::kSecond, ground);
    VkClearValue clear{};
    clear.color = {{ground[0], ground[1], ground[2], 1}};
    const VkExtent2D out = turned(sc.extent, sc.turn);
    const bool drcNoClear = !page && !covered && sc.passNoClear && sc.pipelineNoClear && idx < sc.fbsNoClear.size() &&
                            shown.img.image && (!around || R.tv.img.image) &&
                            ((entry && shown.tall <= 1.0f) || (right && (around || paper || shown.fill)));
    VkRenderPassBeginInfo bi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    bi.renderPass = drcNoClear ? sc.passNoClear : sc.pass;
    bi.framebuffer = drcNoClear ? sc.fbsNoClear[idx] : sc.fbs[idx];
    bi.renderArea = {{0, 0}, out};
    bi.clearValueCount = 1;
    bi.pClearValues = &clear;
    const ProfName name("to the second display");
    vkCmdBeginRenderPass(cmd, &bi, VK_SUBPASS_CONTENTS_INLINE);
    VkViewport vp{0, 0, (float)out.width, (float)out.height, 0, 1};
    const VkRect2D scissor{{0, 0}, out};
    vkCmdSetViewport(cmd, 0, 1, &vp);
    vkCmdSetScissor(cmd, 0, 1, &scissor);
    if (VkPipeline drcPipe = drcNoClear ? sc.pipelineNoClear : sc.pipeline; drcPipe && !(page && page->covers() && !aside)) {
        VkPipeline drcFast = drcNoClear ? sc.pipelineNoClearFast : sc.pipelineFast;
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, drcPipe);
        if (aside) draw_screen(cmd, *aside, {0, 0, (float)sc.extent.width, (float)sc.extent.height}, sc.extent, 1, 0, false, {}, sc.turn, false, drcPipe, drcFast, hdr::kSecond);
        else picture(cmd, sc.turn, drcPipe, drcFast);
    }
    if (page && !aside) page->draw(cmd, sc.pass, sc.format, sc.extent);
    vkCmdEndRenderPass(cmd);
    show_drawn(sc, idx, submit({}, {sc.renderDone[idx]}), g_drc_present_failed, false, timingId);
    sc.hiddenGeneration = covered ? sc.generation : 0;
    sc.hiddenBack = back;
    g_unshown &= ~kDrcWindow;
    g_extra_present_ns.fetch_add((uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(clock() - t1).count(), std::memory_order_relaxed);
}

// ---------------------------------------------------------------- frame generation
// The render thread composes the window image off screen and runs the frame generation network on
// it (lsfg.cpp); a present thread shows the generated frames and the game frame evenly spaced over
// the game's frame interval. This delays the game frame by about one interval.
struct Composite {
    VkRenderPass pass = VK_NULL_HANDLE, passNoClear = VK_NULL_HANDLE;
    std::vector<VkFramebuffer> fbs;
    uint32_t w = 0, h = 0;
    VkPipeline pipeline = VK_NULL_HANDLE;
};
Composite g_comp;

using Clock = std::chrono::steady_clock;
int64_t g_game_step = 33'366'667;
constexpr int64_t kFgBlit = 1'000'000;
struct FgShot {
    WindowPicture picture;
    Clock::time_point at;
    int64_t desired = 0;
    bool real = true, near = false;
    uint32_t timingId = 0;
};
struct FgJob {
    std::vector<FgShot> shots;
    std::vector<const Image*> images;
    Clock::time_point arrival;
    bool paced = false;
    int real = 0;
    uint64_t frame = 0, submission = 0;
    bool timed = false, planned = false;
    int64_t at[FgPacer::kMaxSlots] = {};
    refresh_clock::Clock clock;
};
std::atomic<uint64_t> g_frames_completed{0}, g_frames_submitted{0};
std::atomic<int64_t> g_frame_done_ns[16], g_record_done_ns[128];
int64_t ns_of(Clock::time_point t) { return std::chrono::duration_cast<std::chrono::nanoseconds>(t.time_since_epoch()).count(); }
std::mutex g_fgq_mutex;
std::condition_variable g_fgq_cv;
std::deque<FgJob> g_fgq;
bool g_fg_busy = false;

// present thread
struct PresentSlot {
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    VkSemaphore acquire = VK_NULL_HANDLE;
};
VkCommandPool g_fg_cmdpool = VK_NULL_HANDLE;
PresentSlot g_fg_slots[12];
uint32_t g_fg_next = 0;
VkDescriptorPool g_fg_dpool = VK_NULL_HANDLE;
std::unordered_map<VkImageView, VkDescriptorSet> g_fg_sets;

void fg_present_init() {
    VkCommandPoolCreateInfo pi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pi.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pi.queueFamilyIndex = R.queueFamily;
    VK_CHECK(vkCreateCommandPool(R.device, &pi, nullptr, &g_fg_cmdpool));
    for (auto& s : g_fg_slots) {
        VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ai.commandPool = g_fg_cmdpool;
        ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        ai.commandBufferCount = 1;
        VK_CHECK(vkAllocateCommandBuffers(R.device, &ai, &s.cmd));
        VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        fi.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        VK_CHECK(vkCreateFence(R.device, &fi, nullptr, &s.fence));
        VkSemaphoreCreateInfo si{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        VK_CHECK(vkCreateSemaphore(R.device, &si, nullptr, &s.acquire));
    }
    VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 64};
    VkDescriptorPoolCreateInfo dp{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    dp.maxSets = 64;
    dp.poolSizeCount = 1;
    dp.pPoolSizes = &size;
    VK_CHECK(vkCreateDescriptorPool(R.device, &dp, nullptr, &g_fg_dpool));
}

// present thread: show `img` (GENERAL layout, written by compute or as an attachment) in the window
enum class FgShow { SHOWN, BUSY, FAILED };
struct FgSpread {
    double sum = 0, squares = 0;
    int count = 0;
    void add(int64_t ns) { sum += ns / 1e6, squares += ns / 1e6 * (ns / 1e6), count++; }
    double mean() const { return sum / std::max(count, 1); }
    double around() const { return std::sqrt(std::max(0.0, squares / std::max(count, 1) - mean() * mean())); }
};
struct FgShown {
    uint32_t id = 0;
    int64_t at = 0;
    uint64_t count = 0, one = 0, two = 0, more = 0;
    FgSpread real, made, delay, drawn, tookReal, tookMade;
} g_fg_shown;
struct FgSent {
    bool real = true, near = false;
    int64_t arrival = 0;
    const std::atomic<int64_t>* finished = nullptr;
    int64_t blit = 0, called = 0;
    const std::atomic<int64_t>* after = nullptr;
    uint32_t id = 0;
    uint64_t record = 0;
};
uint32_t g_fg_present_id = 0;
FgSent g_fg_sent[64];

void fg_read_shown() {
    std::lock_guard<std::mutex> wl(g_window_mutex);
    if (!g_display_timing || !g_sc.sc || g_sc.stale) return;
    VkPastPresentationTimingGOOGLE t[16];
    uint32_t n;
    refresh_clock::Clock v;
    {
        std::lock_guard<std::mutex> sl(R.swapchainMutex);
        if (!(n = past_times(g_sc.sc, t))) return;
    }
    const bool clock = refresh_clock::read(v);
    const int64_t slept = native_window::slept();
    for (uint32_t i = 0; i < n; i++) {
        if (!t[i].actualPresentTime) continue;
        const int64_t at = (int64_t)t[i].actualPresentTime + slept;
        FgSent sent = g_fg_sent[t[i].presentID % 64];
        if (sent.id != t[i].presentID) sent = {};
        if (sent.record) sent.arrival = ns_of(wait_record_submitted(sent.record));
        const int64_t finished = sent.finished ? sent.finished->load() : 0;
        if (finished > sent.arrival && t[i].presentMargin) {
            const int64_t took = (int64_t)(t[i].earliestPresentTime - t[i].presentMargin) + slept - std::max({finished, sent.called, sent.after ? sent.after->load() : 0}) - sent.blit;
            refresh_clock::took(took);
            (sent.real ? g_fg_shown.tookReal : g_fg_shown.tookMade).add(took);
        }
        if (sent.near && sent.real) {
            g_fg_shown.delay.add(at - sent.arrival);
            if (finished > sent.arrival) g_fg_shown.drawn.add(finished - sent.arrival);
        }
        if (clock && sent.near && t[i].presentID == g_fg_shown.id + 1 && at > g_fg_shown.at && at - g_fg_shown.at < 1'000'000'000) {
            (sent.real ? g_fg_shown.real : g_fg_shown.made).add(at - g_fg_shown.at);
            const int64_t d = (at - g_fg_shown.at + v.period / 2) / v.period;
            g_fg_shown.count++;
            (d <= 1 ? g_fg_shown.one : d == 2 ? g_fg_shown.two : g_fg_shown.more)++;
        }
        g_fg_shown.id = t[i].presentID;
        g_fg_shown.at = at;
    }
    refresh_clock::shown_at(g_fg_shown.at);
}

void fg_show(uint32_t idx, bool paced, int64_t desired, FgSent sent, const VkSubmitInfo* drawn = nullptr, VkFence fence = VK_NULL_HANDLE) {
    sent.id = ++g_fg_present_id;
    g_fg_sent[sent.id % 64] = sent;
    const uint64_t shownId = next_shown_id(g_sc);
    g_sc.wished[shownId % 16] = desired;
    const VkResult r = hand_over({g_sc.sc, idx, paced && g_display_timing ? sent.id : 0, g_sc.renderDone[idx], shownId, desired}, drawn, fence);
    if (r == VK_ERROR_OUT_OF_DATE_KHR || r == VK_ERROR_SURFACE_LOST_KHR) swapchain_failed(g_sc, r);
    else if (r == VK_SUBOPTIMAL_KHR && g_sc.hdr) look_for_turn(g_sc);
    count_present();
    g_unshown &= ~kMainWindow;
}

struct FgOwn {
    Image img;
    VkImageView view = VK_NULL_HANDLE;
    bool bright = false;  // keeps light above white (hdr::kBetween, hdr::kKept)
};
FgOwn g_fg_own[2][3];
const FgOwn* fg_own_of(const Image* img) {
    for (auto& set : g_fg_own)
        for (FgOwn& own : set)
            if (&own.img == img) return &own;
    return nullptr;
}

FgShow fg_present(const Image* img, bool timed, bool paced = false, int64_t desired = 0, const FgSent& sent = {}) {
    std::lock_guard<std::mutex> wl(g_window_mutex);
    if (!ensure_swapchain(g_sc)) return FgShow::FAILED;
    request_display_rate(g_sc.window, false);
    const FgOwn* const own = fg_own_of(img);
    const bool bright = own && own->bright;
    const VkImageView view = own ? own->view : fg::view_of(img);
    if (!view || (bright && !hdr::live())) return FgShow::FAILED;
    const uint32_t ring = paced ? 12 : 3;
    g_fg_next %= ring;
    const uint32_t slot = g_fg_next;
    PresentSlot& ps = g_fg_slots[slot];
    if (paced && vkGetFenceStatus(R.device, ps.fence) == VK_NOT_READY) return FgShow::BUSY;
    wait_fence(ps.fence);
    if ((!paced || g_sc.covered) && !takes_picture(g_sc, paced ? 0 : kCoveredAfter)) return FgShow::BUSY;
    uint32_t idx = 0;
    VkResult r;
    {
        std::lock_guard<std::mutex> sl(R.swapchainMutex);
        r = vkAcquireNextImageKHR(R.device, g_sc.sc, !paced ? 100 * 1000000ull : native_window::mailbox_never_tears() ? 2 * 1000000ull : 0,
                                  ps.acquire, VK_NULL_HANDLE, &idx);  // (Fast Forward: as present_frame)
    }
    if (r == VK_ERROR_OUT_OF_DATE_KHR || r == VK_TIMEOUT || r == VK_NOT_READY || r < 0) {
        if (r != VK_TIMEOUT && r != VK_NOT_READY) swapchain_failed(g_sc, r);
        return r == VK_TIMEOUT || r == VK_NOT_READY ? FgShow::BUSY : FgShow::FAILED;
    }
    if (r == VK_SUBOPTIMAL_KHR && ((uint32_t)ANativeWindow_getWidth(g_sc.window) != g_sc.extent.width ||
                                   (uint32_t)ANativeWindow_getHeight(g_sc.window) != g_sc.extent.height))
        g_sc.stale = true;
    g_fg_next = (g_fg_next + 1) % ring;
    vkResetFences(R.device, 1, &ps.fence);
    VkDescriptorSet& set = g_fg_sets[view];
    if (!set) {
        VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        ai.descriptorPool = g_fg_dpool;
        ai.descriptorSetCount = 1;
        ai.pSetLayouts = &g_present_dsl;
        VK_CHECK(vkAllocateDescriptorSets(R.device, &ai, &set));
        VkDescriptorImageInfo ii{R.linearClamp, view, VK_IMAGE_LAYOUT_GENERAL};
        VkWriteDescriptorSet w{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        w.dstSet = set;
        w.descriptorCount = 1;
        w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        w.pImageInfo = &ii;
        vkUpdateDescriptorSets(R.device, 1, &w, 0, nullptr);
    }
    VkCommandBuffer cmd = ps.cmd;
    vkResetCommandBuffer(cmd, 0);
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    VK_CHECK(vkBeginCommandBuffer(cmd, &bi));
    prof_shown_begin(cmd, slot, timed, "picture", g_sc.extent.width, g_sc.extent.height);
    // the image was written by work submitted earlier on this queue
    VkMemoryBarrier mb{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
    const bool noClear = g_sc.passNoClear && g_sc.pipelineNoClear && idx < g_sc.fbsNoClear.size();
    VkClearValue clear{};
    clear.color = {{0, 0, 0, 1}};
    const VkExtent2D out = turned(g_sc.extent, g_sc.turn);
    VkRenderPassBeginInfo rb{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    rb.renderPass = noClear ? g_sc.passNoClear : g_sc.pass;
    rb.framebuffer = noClear ? g_sc.fbsNoClear[idx] : g_sc.fbs[idx];
    rb.renderArea = {{0, 0}, out};
    if (!noClear) {
        rb.clearValueCount = 1;
        rb.pClearValues = &clear;
    }
    vkCmdBeginRenderPass(cmd, &rb, VK_SUBPASS_CONTENTS_INLINE);
    VkViewport vp{0, 0, (float)out.width, (float)out.height, 0, 1};
    VkRect2D sc{{0, 0}, out};
    vkCmdSetViewport(cmd, 0, 1, &vp);
    vkCmdSetScissor(cmd, 0, 1, &sc);
    if (VkPipeline pipe = noClear ? g_sc.pipelineNoClear : g_sc.pipeline) {
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    float pc[18] = {0, 0, 1, 1};  // the whole window; already display encoded
    turn_push(pc, g_sc.turn);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g_present_layout, 0, 1, &set, 0, nullptr);
    vkCmdPushConstants(cmd, g_present_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, push_size(pc, bright ? 1 / hdr::kKept : 1), pc);
    vkCmdDraw(cmd, 4, 1, 0, 0);
    }
    vkCmdEndRenderPass(cmd);
    prof_shown_end(cmd, slot);
    VK_CHECK(vkEndCommandBuffer(cmd));
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    VkPipelineStageFlags stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    si.waitSemaphoreCount = 1;
    si.pWaitSemaphores = &ps.acquire;
    si.pWaitDstStageMask = &stage;
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    si.signalSemaphoreCount = 1;
    si.pSignalSemaphores = &g_sc.renderDone[idx];
    fg_show(idx, paced, desired, sent, &si, ps.fence);
    return FgShow::SHOWN;
}

std::atomic<uint64_t> g_fg_dropped{0};
void fg_count_present(bool generatedFrame) {
    static Clock::time_point statStart = Clock::now(), prev{};
    static int count = 0, generated = 0;
    static double sum = 0, sumSq = 0;
    Clock::time_point t = Clock::now();
    if (prev != Clock::time_point{}) {
        double d = std::chrono::duration<double, std::milli>(t - prev).count();
        sum += d;
        sumSq += d * d;
    }
    prev = t;
    count++;
    generated += generatedFrame;
    double el = std::chrono::duration<double>(t - statStart).count();
    if (el >= 10) {
        double mean = sum / std::max(count - 1, 1);
        LOG("[fg] presented %.1f fps (%.1f generated), %llu left out late, interval %.1f ms +- %.1f", count / el, generated / el,
            (unsigned long long)g_fg_dropped.exchange(0), mean, std::sqrt(std::max(0.0, sumSq / std::max(count - 1, 1) - mean * mean)));
        refresh_clock::Clock v;
        if (g_fg_shown.count && refresh_clock::read(v))
            LOG("[fg] on the display: %llu measured, %llu one refresh after the one before, %llu two, %llu three or more; generated %.1f ms +- %.1f after the one before, real %.1f ms +- %.1f, real on the display %.1f ms +- %.1f after its hand-over, finished after %.1f ms +- %.1f, taken %.1f ms ahead (real %.1f +- %.1f, generated %.1f +- %.1f)",
                (unsigned long long)g_fg_shown.count, (unsigned long long)g_fg_shown.one, (unsigned long long)g_fg_shown.two,
                (unsigned long long)g_fg_shown.more, g_fg_shown.made.mean(), g_fg_shown.made.around(), g_fg_shown.real.mean(), g_fg_shown.real.around(),
                g_fg_shown.delay.mean(), g_fg_shown.delay.around(), g_fg_shown.drawn.mean(), g_fg_shown.drawn.around(), v.lead / 1e6, g_fg_shown.tookReal.mean(), g_fg_shown.tookReal.around(), g_fg_shown.tookMade.mean(), g_fg_shown.tookMade.around());
        g_fg_shown.count = g_fg_shown.one = g_fg_shown.two = g_fg_shown.more = 0;
        g_fg_shown.real = g_fg_shown.made = g_fg_shown.delay = g_fg_shown.drawn = g_fg_shown.tookReal = g_fg_shown.tookMade = {};
        statStart = t;
        count = generated = 0;
        sum = sumSq = 0;
    }
}

struct FgPaced {
    struct Waiting {
        uint64_t frame, record, early;
        int64_t arrival, real, first, made, moved, spare;
    };
    FgPacer pacer;
    FgLatency real, first, whole;
    std::deque<Waiting> waiting;
};

bool fg_plan(FgPaced& s, int64_t arrival, uint64_t frame, uint64_t record, int64_t blit, int n, int real, int64_t* at, float* time, refresh_clock::Clock& v) {
    if (!refresh_clock::read(v)) return false;
    const uint64_t done = g_frames_completed.load();
    while (!s.waiting.empty() && s.waiting.front().frame < done) {
        const FgPaced::Waiting w = s.waiting.front();
        s.waiting.pop_front();
        if (w.frame + 12 <= done) continue;
        const int64_t whole = g_frame_done_ns[w.frame % 16].load(), real = w.record ? g_record_done_ns[w.record % 128].load() : whole;
        const int64_t early = w.early ? g_record_done_ns[w.early % 128].load() : whole;
        s.whole.add(whole - w.arrival);
        s.first.add(early - w.arrival);
        s.real.add(real - w.arrival);
        s.pacer.finished(std::min({w.real - real, w.first - early, w.made - whole}) - blit - v.lead, w.spare, w.moved);
    }
    const int64_t ahead = g_game_step, first = s.pacer.made(ahead, v.period, n, real ? -real : 1), made = real + 1 < n ? s.pacer.made(ahead, v.period, n, 1) : first;
    s.pacer.plan(arrival + std::max({s.real.typical(), s.first.typical() - first, s.whole.typical() - made}) + blit + v.lead, ahead, v.at, v.period, n, real, at, time);
    s.waiting.push_back({frame, record, 0, arrival, s.pacer.due, s.pacer.due + first, s.pacer.due + made, s.pacer.moved, s.pacer.slack});
    return true;
}

std::atomic<bool> g_fg_behind{false};
bool g_showing_again = false;
bool fg_gives_way(FgPaced& s, Clock::time_point now, int64_t blit, const refresh_clock::Clock& v) {
    if (!g_fg_behind.exchange(false) && !s.pacer.crowded(ns_of(now) + s.real.typical() + blit + v.lead, v.at, v.period)) return false;
    s.pacer.skip(g_game_step);
    g_fg_dropped++;
    g_unshown |= kMainWindow;
    g_show_tries = 100;
    return true;
}

bool fg_seen_within(uint64_t id, uint64_t life, int64_t ns) {
    std::lock_guard<std::mutex> wl(g_window_mutex);
    std::lock_guard<std::mutex> sl(R.swapchainMutex);
    if (!g_sc.sc || g_sc.life != life || g_sc.seenId >= id || vkWaitForPresentKHR(R.device, g_sc.sc, id, (uint64_t)ns) != VK_SUCCESS) return false;
    g_sc.seenId = id;
    return true;
}

void fg_seen(Clock::time_point until) {
    static int rest = 0;
    static bool asked = false, first = false, again = false, missed = false;
    static int64_t tried = 0;
    static int vain = 0, held = 0;
    constexpr int64_t kSlack = 2'000'000, kLongest = 40'000'000;
    if (!g_present_wait) return;
    uint64_t id, last, life;
    {
        std::lock_guard<std::mutex> wl(g_window_mutex);
        if (!g_sc.sc) return;
        id = g_sc.seenId, last = g_sc.shownId, life = g_sc.life;
    }
    const uint64_t before = id;
    if (fg_seen_within(last, life, 0)) id = last;
    while (id < last && fg_seen_within(id + 1, life, 0)) id++;
    refresh_clock::Clock v;
    const bool ticking = refresh_clock::read(v);
    int64_t now = ns_of(Clock::now()), wished, behind;
    bool fifo;
    {
        std::lock_guard<std::mutex> wl(g_window_mutex);
        if (!g_sc.sc || g_sc.life != life) return;
        if (const int64_t by = g_sc.wished[id % 16]; ticking && id > before && by && g_sc.behind != INT64_MAX) g_sc.behind = std::min(g_sc.behind, now - by - v.period / 2);
        if (id > before || id == last) g_sc.seenAt = now;
        else if (g_sc.fifo && !g_sc.covered && now - g_sc.seenAt > (int64_t)kCoveredAfter) {
            g_sc.covered = true;
            LOG("[vk] the window is covered: the game goes on without it");
        }
        if (g_sc.covered || g_display_timing || id == last || rest-- > 0) return;
        wished = g_sc.wished[(id + 1) % 16], behind = g_sc.behind, fifo = g_sc.fifo;
    }
    const bool known = ticking && wished, sure = known && !missed;
    const int64_t expected = wished + v.period / 2 + (behind == INT64_MAX ? 0 : behind), end = std::min(ns_of(until) + kSlack, sure ? expected + kSlack : now + kLongest);
    if (sure && expected > end) return;
    if (sure) std::this_thread::sleep_until(Clock::time_point(std::chrono::nanoseconds(expected - kSlack)));
    bool seen = false;
    while (!(seen = fg_seen_within(id + 1, life, std::clamp<int64_t>(end - ns_of(Clock::now()), 0, 2 * kSlack))) && ns_of(Clock::now()) < end) std::this_thread::sleep_for(std::chrono::microseconds(200));
    if (!seen) {
        rest = missed ? 30 : 0;
        missed = !missed;
        return;
    }
    rest = 30;
    missed = false;
    const int64_t at = ns_of(Clock::now()), late = at - wished - v.period / 2;
    refresh_clock::shown_at(at);
    if (!fifo || !known) return;
    const bool fresh = behind == INT64_MAX;
    if (fresh) asked = false, vain = held = 0;
    const bool less = asked && tried - late > v.period * 3 / 4, more = late - std::min(behind, late) > v.period * 3 / 4;
    if (asked && !less) held = 1 << std::min(++vain, 8);
    if (!more) vain = 0;
    first = fresh || (first && less);
    asked = first || (more && again && held-- <= 0);
    again = more;
    if (asked) {
        g_fg_behind = true;
        tried = late;
    }
    std::lock_guard<std::mutex> wl(g_window_mutex);
    if (g_sc.life == life) g_sc.behind = std::min(behind, late);
}

void fg_present_by(const Image* img, bool timed, int64_t desired, int64_t giveUp, FgSent sent) {
    for (;;) {
        sent.called = ns_of(Clock::now());
        const FgShow r = fg_present(img, timed, true, desired, sent);
        if (r == FgShow::SHOWN) fg_count_present(!sent.real);
        if (r != FgShow::BUSY) return;
        if (ns_of(Clock::now()) >= giveUp) {
            g_fg_dropped++;
            return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
}

void fg_present_paced(const FgJob& job) {
    fg_read_shown();
    const int n = (int)std::min(job.images.size(), (size_t)FgPacer::kMaxSlots);
    const int64_t* const at = job.at;
    const refresh_clock::Clock& v = job.clock;
    const bool made = n - std::count(job.images.begin(), job.images.end(), nullptr) > 1;
    for (int k = 0; k < n; k++) {
        if (!job.images[k]) continue;
        if (at[k] == FgPacer::kDrop) {
            g_fg_dropped++;
            continue;
        }
        if (!g_display_timing) {
            const Clock::time_point call{std::chrono::nanoseconds(at[k] - v.lead - v.period / 2)};
            fg_seen(call);
            std::this_thread::sleep_until(call);
        }
        fg_present_by(job.images[k], job.timed, at[k] - v.period / 2, at[k] + (k == job.real ? 3 : 0) * v.period,
                      {k == job.real, made, ns_of(job.arrival), &g_frame_done_ns[job.frame % 16], kFgBlit});
    }
}

void fg_show_drawn(const FgJob& job) {
    if (job.paced) fg_read_shown();
    for (const FgShot& shot : job.shots) {
        const int64_t handed = ns_of(wait_record_submitted(shot.picture.submitId));
        fg_seen(shot.at);
        if (shot.timingId) {
            fg_count_present(!shot.real);
            continue;
        }
        std::this_thread::sleep_until(shot.at);
        if (shot.picture.own) {
            fg_present_by(shot.picture.own, false, shot.desired, std::max(shot.desired, ns_of(shot.at)), {shot.real, shot.near, handed});
            continue;
        }
        {
            std::lock_guard<std::mutex> wl(g_window_mutex);
            if (!g_sc.sc || g_sc.life != shot.picture.life) continue;
            fg_show(shot.picture.image, job.paced, shot.desired, {shot.real, shot.near, handed, &g_record_done_ns[shot.picture.submitId % 128], 0, ns_of(Clock::now())});
        }
        fg_count_present(!shot.real);
    }
}

void fg_present_thread() {
    platform::set_thread_name("paintsplash-present");
    platform::set_thread_high_priority();
    double interval = 1.0 / 30;  // the game's frame interval, smoothed
    Clock::time_point last{};
    for (;;) {
        FgJob job;
        {
            std::unique_lock<std::mutex> lk(g_fgq_mutex);
            g_fgq_cv.wait(lk, [] { return !g_fgq.empty(); });
            job = std::move(g_fgq.front());
            g_fgq.pop_front();
            g_fg_busy = true;
        }
        if (job.submission) job.arrival = wait_record_submitted(job.submission);
        if (last != Clock::time_point{}) {
            double d = std::chrono::duration<double>(job.arrival - last).count();
            if (d > 0.004 / std::max(native_rate::pictures(1) / 2, 1) && d < 0.2) interval += (d - interval) * 0.1;
        }
        last = job.arrival;
        if (!job.shots.empty()) {
            fg_show_drawn(job);
        } else if (job.planned) {
            fg_present_paced(job);
        } else {
            const Image* real = job.real >= 0 && (size_t)job.real < job.images.size() ? job.images[job.real] : nullptr;
            std::erase(job.images, nullptr);
            size_t n = job.images.size();
            for (size_t k = 0; k < n; k++) {
                if (k) std::this_thread::sleep_until(job.arrival + std::chrono::duration<double>(interval * k / n));
                if (k && job.images[k] == job.images[k - 1]) continue;
                if (fg_present(job.images[k], job.timed) == FgShow::SHOWN) fg_count_present(job.images[k] != real);
            }
        }
        refresh_clock::Clock known;
        if (job.paced && !refresh_clock::read(known)) fg_seen(Clock::now() + std::chrono::milliseconds(40));
        std::lock_guard<std::mutex> lk(g_fgq_mutex);
        g_fg_busy = false;
        g_fgq_cv.notify_all();
    }
}

// wait until the present thread has taken every job (and with `idle`, finished them)
void fg_wait_present(bool idle) {
    std::unique_lock<std::mutex> lk(g_fgq_mutex);
    auto ready = [idle] { return g_fgq.empty() && !(idle && g_fg_busy); };
    if (!idle) {
        g_fgq_cv.wait_for(lk, std::chrono::milliseconds(250), ready);
        return;
    }
    while (!g_fgq_cv.wait_for(lk, std::chrono::seconds(2), ready)) LOG("[fg] waiting for the present thread to finish");
}

void fg_wait_images() {
    std::unique_lock<std::mutex> lk(g_fgq_mutex);
    while (!g_fgq_cv.wait_for(lk, std::chrono::seconds(2), [] { return g_fgq.size() + g_fg_busy <= 1; })) LOG("[fg] waiting for the present thread");
}

void destroy_composite() {
    for (VkFramebuffer fb : g_comp.fbs) vkDestroyFramebuffer(R.device, fb, nullptr);
    g_comp.fbs.clear();
    g_comp.w = g_comp.h = 0;
}

bool create_composite(uint32_t w, uint32_t h) {
    if (!g_comp.pass) {
        VkAttachmentDescription a{};
        a.format = VK_FORMAT_R8G8B8A8_UNORM;
        a.samples = VK_SAMPLE_COUNT_1_BIT;
        a.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        a.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        a.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        a.finalLayout = VK_IMAGE_LAYOUT_GENERAL;  // read by compute and the present thread
        VkAttachmentReference ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkSubpassDescription sp{};
        sp.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        sp.colorAttachmentCount = 1;
        sp.pColorAttachments = &ref;
        // earlier reads of the image (the network's copy) before it's overwritten
        VkSubpassDependency deps[2] = {
            {VK_SUBPASS_EXTERNAL, 0, VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
             VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 0},
            {0, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
             VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
             VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_SHADER_READ_BIT, 0}};
        VkRenderPassCreateInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        rp.attachmentCount = 1;
        rp.pAttachments = &a;
        rp.subpassCount = 1;
        rp.pSubpasses = &sp;
        rp.dependencyCount = 2;
        rp.pDependencies = deps;
        VK_CHECK(vkCreateRenderPass(R.device, &rp, nullptr, &g_comp.pass));
        a.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        VK_CHECK(vkCreateRenderPass(R.device, &rp, nullptr, &g_comp.passNoClear));
        g_comp.pipeline = create_present_pipeline(g_comp.pass);
    }
    fg::resize(w, h);
    std::vector<VkImageView> views = fg::inputs();
    g_comp.w = w;
    g_comp.h = h;
    VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    fi.renderPass = g_comp.pass;
    fi.attachmentCount = 1;
    fi.width = w;
    fi.height = h;
    fi.layers = 1;
    for (VkImageView& v : views) {
        fi.pAttachments = &v;
        VK_CHECK(vkCreateFramebuffer(R.device, &fi, nullptr, &g_comp.fbs.emplace_back()));
    }
    return true;
}

// ---- frame generation settings changed in the app: applied at the next frame boundary
struct FgRequest {
    bool on = false;
    bool builtin = false;  // the built-in reprojection (reproj.cpp) instead of LSFG
    int builtinMultiplier = 2;
    fg::Config cfg;
};
FgRequest g_fg_lsfg;  // the LSFG settings asked for last: back when the built-in one goes off
std::mutex g_fg_req_mutex;
bool g_fg_req_pending = false;
FgRequest g_fg_req;

// A calculated picture before FSR 1: of the size of the game's
FgOwn g_fg_small;
void drop_small() {
    if (!g_fg_small.img.image) return;
    rp::forget_window_views();
    on_complete([view = g_fg_small.view] { vkDestroyImageView(R.device, view, nullptr); });
    retire_image(g_fg_small.img);
    g_fg_small = {};
}

void drop_composed() {
    drop_small();
    // the present thread finishes what it has; then nothing uses the network's images
    wait_idle();
    fg_wait_present(true);
    {
        std::lock_guard<std::mutex> lk(R.queueMutex);
        vkQueueWaitIdle(R.queue);
    }
    if (!rec::enabled()) poll();
    {
        std::lock_guard<std::mutex> lk(g_fgq_mutex);
        g_fg_sets.clear();
        if (g_fg_dpool) vkResetDescriptorPool(R.device, g_fg_dpool, 0);
    }
    destroy_composite();
    rp::forget_window_views(true);
    for (auto& set : g_fg_own)
        for (FgOwn& own : set) {
            if (own.view) vkDestroyImageView(R.device, own.view, nullptr);
            if (own.img.image) vmaDestroyImage(R.vma, own.img.image, own.img.alloc);
            own = {};
        }
}

FgOwn* fg_own_images(VkExtent2D size, VkFormat format, bool bright, int count) {
    static int turn = 0;
    const Image& has = g_fg_own[0][0].img;
    if (has.image && (has.width != size.width || has.height != size.height || has.format != format || g_fg_own[0][0].bright != bright)) drop_composed();
    for (auto& set : g_fg_own)
        for (FgOwn& own : std::span(set).first(count)) {
            if (own.img.image) continue;
            if (!create_image(own.img, VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D, format, size.width, size.height, 1, 1, 1, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, false, false, false)) return nullptr;
            own.view = make_view(own.img, VK_IMAGE_VIEW_TYPE_2D, 0, 1, {}, VK_IMAGE_ASPECT_COLOR_BIT);
            own.bright = bright;
        }
    turn ^= 1;
    return g_fg_own[turn];
}

void apply_frame_generation() {
    FgRequest r;
    {
        std::lock_guard<std::mutex> lk(g_fg_req_mutex);
        if (!g_fg_req_pending) return;
        r = g_fg_req;
        g_fg_req_pending = false;
    }
    if (gen_on()) {
        drop_composed();
        if (rp::enabled()) {
            rp::set_enabled(false);
            rp::destroy();
        }
        if (fg::loaded()) fg::unload();
    }
    if (r.on && r.builtin) rp::set_enabled(true, r.builtinMultiplier);
    else if (r.on) fg::load(r.cfg);  // logs why if the DLL can't be used
    refresh_clock::want(gen_paced());
    // present mode (FIFO with frame generation) and the display rate hint differ: new swapchain
    std::lock_guard<std::mutex> wl(g_window_mutex);
    request_display_rate(g_sc.window, true);
    g_sc.stale = true;
}

void start_present_thread() {
    static std::once_flag once;
    std::call_once(once, [] {
        fg_present_init();
        pthread_detach(platform::deep_thread(fg_present_thread));
    });
}

bool begin_over(VkCommandBuffer cmd, VkRenderPass pass, bool shade) {
    static std::unordered_map<VkRenderPass, VkPipeline> pipes[2];
    const auto [it, fresh] = pipes[shade].emplace(pass, VK_NULL_HANDLE);
    if (fresh) it->second = create_present_pipeline(pass, shade);
    if (!it->second) return false;
    const VkViewport vp{0, 0, (float)g_sc.extent.width, (float)g_sc.extent.height, 0, 1};
    const VkRect2D all{{0, 0}, g_sc.extent};
    vkCmdSetViewport(cmd, 0, 1, &vp);
    vkCmdSetScissor(cmd, 0, 1, &all);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, it->second);
    return true;
}

void draw_over(VkCommandBuffer cmd, VkRenderPass pass, const Composed& on, Screen* shade, bool bright) {
    if (!begin_over(cmd, pass, shade != nullptr)) return;
    if (!shade) {
        const float dark = on.pad->dark;
        if (bright && on.pad == &R.drc) on.pad->dark = 1 - (1 - dark) * hdr::kKept;
        draw_screen(cmd, *on.pad, on.second, g_sc.extent);
        on.pad->dark = dark;
    }
    else if (shade == &R.tv) draw_screen(cmd, R.tv, on.first, g_sc.extent, on.tvMode, 0, false, {}, 0, true);
    else draw_screen(cmd, R.drc, on.second, g_sc.extent, on.secondMode, 0, false, {}, 0, true);
}

bool make_small(const Image& of, VkFormat format) {
    if (g_fg_small.img.image && g_fg_small.img.width == of.width && g_fg_small.img.height == of.height && g_fg_small.img.format == format) return true;
    drop_small();
    if (!create_image(g_fg_small.img, VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D, format, of.width, of.height, 1, 1, 1, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, false, false, false)) {
        g_fg_small = {};
        return false;
    }
    g_fg_small.view = make_view(g_fg_small.img, VK_IMAGE_VIEW_TYPE_2D, 0, 1, {}, VK_IMAGE_ASPECT_COLOR_BIT);
    return true;
}

bool present_frame_between() {
    start_present_thread();
    static Clock::time_point last{};
    static double interval = 1.0 / 30;
    const Clock::time_point now = Clock::now();
    if (last != Clock::time_point{}) {
        const double d = std::chrono::duration<double>(now - last).count();
        if (d > 0.004 / std::max(native_rate::pictures(1) / 2, 1) && d < 0.2) interval += (d - interval) * 0.1;
    }
    last = now;
    const bool paced = gen_paced();
    refresh_clock::want(paced);
    static FgPaced pacing;
    if (!paced) pacing = {};
    refresh_clock::Clock clock;
    bool planned = paced && !g_showing_again && refresh_clock::read(clock);
    if (planned && fg_gives_way(pacing, now, 0, clock)) return false;
    WindowPicture real;
    Composed on;
    VkExtent2D size;
    VkFormat format;
    uint32_t atOnce;
    bool bright;
    {
        const frame_log::Timed timed(frame_log::g_display);
        fg_wait_present(false);
        for (;;) {
            {
                const std::unique_lock<std::mutex> wl = window_for_drawing();
                if (!g_sc.window) return false;
                if (draw_window(real, 0, "real picture", nullptr, &on)) {
                    size = g_sc.extent, format = g_sc.format, atOnce = g_sc.atOnce, bright = hdr::live();
                    break;
                }
                if (!g_sc.sc || g_sc.stale || g_sc.covered || native_window::covered(g_sc.window)) return false;
            }
            if (Clock::now() - now > std::chrono::milliseconds(100)) return false;
            std::this_thread::sleep_for(std::chrono::microseconds(500));
        }
    }
    const Clock::time_point arrival = Clock::now();
    std::unique_lock<std::mutex> wl;
    const bool direct = !bright && g_display_timing && (int)atOnce >= gen_multiplier();
    auto show = [&](std::vector<FgShot> shots) {
        if (direct) {
            std::unique_lock<std::mutex> here;
            if (!wl.owns_lock()) here = window_for_drawing();
            for (FgShot& s : shots) {
                if (g_sc.life != s.picture.life) continue;
                s.timingId = ++g_fg_present_id;
                FgSent& sent = g_fg_sent[s.timingId % 64];
                sent = {s.real, s.near, 0, &g_record_done_ns[s.picture.submitId % 128], 0, 0, nullptr, s.timingId, s.picture.submitId};
                if (const uint64_t after = show_drawn(g_sc, s.picture.image, s.picture.submitId, g_present_failed, true, s.timingId, s.desired)) sent.after = &g_record_done_ns[after % 128];
                g_unshown &= ~kMainWindow;
            }
        }
        FgJob job;
        job.shots = std::move(shots);
        job.arrival = arrival;
        job.paced = paced;
        {
            std::lock_guard<std::mutex> lk(g_fgq_mutex);
            g_fgq.push_back(std::move(job));
        }
        g_fgq_cv.notify_all();
    };

    int steps = gen_multiplier();
    bool generate = !g_showing_again && steps / interval <= native_window::display_rate() * 1.1;
    int64_t at[FgPacer::kMaxSlots] = {};
    float time[FgPacer::kMaxSlots] = {};
    if (planned) {
        steps = std::clamp((int)((33'366'667 / native_rate::pictures(1) + clock.period / 2) / clock.period), 2, steps);
        planned = fg_plan(pacing, ns_of(arrival), g_frames_submitted.load(), real.submitId, 0, steps, rp::real_slot(steps), at, time, clock);
    }
    const int realAt = rp::real_slot(steps);
    if (planned) generate = steps - std::count(at, at + steps, FgPacer::kDrop) > 1;
    if (bright) format = hdr::kBetween;
    FgOwn* const own = bright || (steps > 2 && (int)atOnce < steps) ? fg_own_images(size, format, bright, steps - 1) : nullptr;
    if (!bright && g_fg_own[0][0].bright) drop_composed();  // HDR has ended
    const bool padOnly = on.first.w < 0 && on.second_drawn && !on.backdrop;
    generate = generate && (own || !bright) && (padOnly ? !g_page_drawn && R.drc.dark <= 0 : on.tv && !on.hidden && !on.cut);
    auto time_of = [&](int slot) {
        if (!planned) return arrival + std::chrono::duration_cast<Clock::duration>(std::chrono::duration<double>(generate ? std::min(g_game_step / 1e9, 2 * interval) * slot / steps : 0));
        return Clock::time_point(std::chrono::nanoseconds(at[slot] - clock.lead - clock.period / 2));
    };
    auto shot = [&](const WindowPicture& p, int slot) {
        return FgShot{p, time_of(slot), planned ? at[slot] - clock.period / 2 : 0, slot == realAt, planned && generate};
    };
    bool shown = realAt == 0;
    if (shown) show({shot(real, 0)});

    std::vector<std::pair<int, WindowPicture>> drawn;
    rp::Shown to{};
    to.picture = padOnly ? &R.drc : &R.tv;
    to.size = size;
    to.format = format;
    to.bright = bright;
    to.upscale = kUpscaleSharpness;
    to.steps = steps;
    for (int k = 0; k + 1 < steps; k++) {
        const int slot = k < realAt ? k : k + 1;
        to.time[k] = planned && at[slot] != FgPacer::kDrop ? time[slot] : (float)(slot - realAt) / (float)steps;
    }
    const ScreenRect& place = padOnly ? on.second : on.first;
    const int placeMode = padOnly ? on.secondMode : on.tvMode;
    if (generate) fit(place, *to.picture, to.rect, size, placeMode);
    const std::optional<VkExtent2D> large = generate ? drawn_larger(*to.picture, place, size, placeMode) : std::nullopt;
    const bool small = large && looks::can_enlarge(large->width, large->height, bright, padOnly ? kPadPlace : kTvPlace, true) && make_small(to.picture->img, format);
    if (small) {
        to.size = {to.picture->img.width, to.picture->img.height};
        std::copy_n(std::array{0.0f, 0.0f, 1.0f, 1.0f}.data(), 4, to.rect);
    } else {
        drop_small();
    }
    VkImageView shows[3] = {};
    to.take = [&](const bool (&wanted)[3], VkImageView (&views)[3]) {
        wl = window_for_drawing();
        for (int k = 0; k + 1 < steps; k++) {
            const int slot = k < realAt ? k : k + 1;
            if (!wanted[k]) continue;
            if (planned && at[slot] == FgPacer::kDrop) {
                g_fg_dropped++;
                continue;
            }
            WindowPicture p;
            if (own) {
                p.own = &own[k].img;
                shows[k] = own[k].view;
                views[k] = small ? g_fg_small.view : shows[k];
                drawn.push_back({slot, p});
                continue;
            }
            bool got = false;
            while (g_sc.sc && !g_sc.stale && g_sc.life == real.life && !(got = take_window_picture(p, 0)) && drawn.empty() &&
                   Clock::now() < (planned ? Clock::time_point(std::chrono::nanoseconds(at[slot])) : time_of(slot))) {
                wl.unlock();
                {
                    const frame_log::Timed timed(frame_log::g_display);
                    std::this_thread::sleep_for(std::chrono::microseconds(500));
                }
                wl = window_for_drawing();
            }
            if (!got) {
                g_fg_dropped++;
                continue;
            }
            shows[k] = g_sc.views[p.image];
            views[k] = small ? g_fg_small.view : shows[k];
            drawn.push_back({slot, p});
        }
    };
    const auto over = [&](VkCommandBuffer cmd, VkRenderPass pass) {
        if (g_dark_sides.load(std::memory_order_relaxed) > 0 && wide_of(*to.picture) > 1.01f) draw_over(cmd, pass, on, to.picture, bright);
        if (on.second_drawn && !padOnly) draw_over(cmd, pass, on, nullptr, bright);
    };
    to.over = [&](VkCommandBuffer cmd, VkRenderPass pass) {
        if (!small) over(cmd, pass);
    };
    const auto enlarge_small = [&](VkCommandBuffer cmd, int k) {
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                               VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, g_fg_small.img.image, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
        Screen& made = enlarge(*to.picture, {g_fg_small.view, to.size.width, to.size.height, false, bright}, *large, bright, padOnly ? kPadPlace : kTvPlace, true);
        const ProfName name("picture in between");
        const VkRenderPass pass = rp::begin_shown(cmd, shows[k], size);
        if (&made != to.picture && begin_over(cmd, pass, false)) draw_screen(cmd, made, place, size, placeMode);
        over(cmd, pass);
        vkCmdEndRenderPass(cmd);
        // the next one is made in the same small picture
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, nullptr, 0, nullptr, 0, nullptr);
    };
    std::vector<VkSemaphore> frees, dones;
    auto hand_in = [&](const WindowPicture& p) {
        frees.push_back(p.free), dones.push_back(g_sc.renderDone[p.image]);
        on_complete([free = p.free] { g_acquire_free.push_back(free); });
    };
    to.done = [&](VkCommandBuffer cmd, int k) {
        if (small) enlarge_small(cmd, k);
        if (own || shown || k >= realAt || drawn.size() < 2 || !rec::enabled()) return cmd;
        auto [slot, p] = drawn.front();
        drawn.erase(drawn.begin());
        hand_in(p);
        p.submitId = submit(std::exchange(frees, {}), std::exchange(dones, {}), true);
        if (planned) pacing.waiting.back().early = p.submitId;
        show({shot(p, slot), shot(real, realAt)});
        shown = true;
        return command_buffer();
    };
    if (own) vkCmdPipelineBarrier(command_buffer(), VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, nullptr, 0, nullptr, 0, nullptr);
    if (generate) rp::record(command_buffer(), to);
    for (const auto& [slot, p] : drawn) {
        if (p.own) {
            VkImageMemoryBarrier done{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_LAYOUT_GENERAL,
                                      VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, p.own->image, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
            vkCmdPipelineBarrier(command_buffer(), VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &done);
            continue;
        }
        hand_in(p);
    }
    const uint64_t submitId = generate ? submit(frees, dones) : 0;
    for (auto& [slot, p] : drawn) p.submitId = submitId;
    if (!shown) drawn.push_back({realAt, real});
    std::sort(drawn.begin(), drawn.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<FgShot> shots;
    for (const auto& [slot, p] : drawn) shots.push_back(shot(p, slot));
    if (!shots.empty()) show(std::move(shots));
    return true;
}

// swap with frame generation; false if there is no window
bool present_frame_fg() {
    start_present_thread();
    uint32_t w, h;
    {
        const std::unique_lock<std::mutex> wl = window_for_drawing();
        if (!g_sc.window) return false;
        w = (uint32_t)ANativeWindow_getWidth(g_sc.window);
        h = (uint32_t)ANativeWindow_getHeight(g_sc.window);
        request_display_rate(g_sc.window, false);
    }
    if (!w || !h) return false;
    if (w != g_comp.w || h != g_comp.h) {
        wait_idle();
        fg_wait_present(true);
        {
            std::lock_guard<std::mutex> lk(R.queueMutex);
            vkQueueWaitIdle(R.queue);
        }
        if (!rec::enabled()) poll();
        std::lock_guard<std::mutex> lk(g_fgq_mutex);  // the present thread is idle
        g_fg_sets.clear();
        vkResetDescriptorPool(R.device, g_fg_dpool, 0);
        destroy_composite();
        if (!create_composite(w, h)) return false;
    }
    // the game's frame interval decides if generated frames fit the display's refresh rate
    static Clock::time_point last{};
    static double interval = 1.0 / 30;
    Clock::time_point now = Clock::now();
    if (last != Clock::time_point{}) {
        double d = std::chrono::duration<double>(now - last).count();
        if (d > 0.004 / std::max(native_rate::pictures(1) / 2, 1) && d < 0.2) interval += (d - interval) * 0.1;
    }
    last = now;
    bool generate = !g_showing_again && gen_multiplier() / interval <= native_window::display_rate() * 1.1;
    FgJob job;
    job.paced = gen_paced();
    refresh_clock::want(job.paced);
    static FgPaced pacing;
    if (!job.paced) pacing = {};
    refresh_clock::Clock clock;
    const bool plans = job.paced && !g_showing_again && refresh_clock::read(clock);
    if (plans && fg_gives_way(pacing, now, kFgBlit, clock)) return false;

    ScreenRect tvRect, drcRect;
    bool drcVisible;
    int secondMode;
    {
        const std::unique_lock<std::mutex> wl = window_for_drawing();
        tvRect = g_tv_rect;
        drcRect = g_drc_rect;
        drcVisible = g_drc_visible;
        secondMode = only_picture_mode();
    }
    const bool cut = cut_on_top(tvRect, drcVisible);
    if (cut) {
        drcRect = tvRect;
        drcVisible = true;
    }
    const bool backdrop = backdrop_tv(tvRect, drcVisible);
    const bool secondDrawn = backdrop ? (bool)R.tv.img.image : (drcVisible && (bool)R.drc.img.image);
    const int tvMode = tv_fit_mode();
    if (R.tv.img.image) prepare(R.tv.img, Use::SAMPLED);
    if (R.drc.img.image) prepare(R.drc.img, Use::SAMPLED);
    Screen& tv = tvRect.w >= 0 ? enlarged(R.tv, tvRect, {w, h}, tvMode, false, kTvPlace) : R.tv;
    Screen& pad = !backdrop && drcVisible ? enlarged(R.drc, drcRect, {w, h}, secondMode, false, kPadPlace) : R.drc;
    const bool hideTv = tvRect.w >= 0 && R.tv.img.image && secondDrawn && !(cut && cut_slides()) &&
        trim_covers({quad_pixels(pad, drcRect, {w, h}, 0, false)},
                    quad_pixels(tv, tvRect, {w, h}, tvMode, true));
    std::vector<TrimRect> drawnPx;
    if (tvRect.w >= 0 && R.tv.img.image && !(hideTv && cut)) drawnPx.push_back(quad_pixels(tv, tvRect, {w, h}, tvMode, false));
    if (secondDrawn) drawnPx.push_back(quad_pixels(backdrop ? R.tv : pad, drcRect, {w, h}, secondMode, false));
    const bool covered = g_comp.pipeline && trim_covers(drawnPx, {0, 0, (int)w, (int)h});
    end_pass();
    VkCommandBuffer cmd = command_buffer();
    VkClearValue clear{};
    clear.color = {{0, 0, 0, 1}};
    VkRenderPassBeginInfo bi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    bi.renderPass = covered ? g_comp.passNoClear : g_comp.pass;
    bi.framebuffer = g_comp.fbs[fg::input()];
    bi.renderArea = {{0, 0}, {w, h}};
    bi.clearValueCount = 1;
    bi.pClearValues = &clear;
    {
        const ProfName name("real picture");
        vkCmdBeginRenderPass(cmd, &bi, VK_SUBPASS_CONTENTS_INLINE);
    }
    VkViewport vp{0, 0, (float)w, (float)h, 0, 1};
    VkRect2D sc{{0, 0}, {w, h}};
    vkCmdSetViewport(cmd, 0, 1, &vp);
    vkCmdSetScissor(cmd, 0, 1, &sc);
    if (g_comp.pipeline) vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g_comp.pipeline);
    if (g_comp.pipeline) {
        if (tvRect.w >= 0 && !hideTv) draw_screen(cmd, tv, tvRect, {w, h}, tvMode);
        if (backdrop) draw_screen(cmd, R.tv, drcRect, {w, h});
        else if (drcVisible) draw_screen(cmd, pad, drcRect, {w, h}, secondMode, 0, false, cut ? g_cut_missing : std::array<float, 2>{});
        if (hideTv && !cut) draw_screen(cmd, tv, tvRect, {w, h}, tvMode);
    }
    vkCmdEndRenderPass(cmd);
    job.timed = prof_timed();
    {
        const frame_log::Timed timed(frame_log::g_display);
        fg_wait_images();
    }
    const int slots = gen_multiplier();
    float time[FgPacer::kMaxSlots];
    for (int k = 0; k < slots; k++) time[k] = (float)(k + 1 - slots) / (float)slots;
    if (plans) job.planned = fg_plan(pacing, ns_of(Clock::now()), job.frame = g_frames_submitted.load(), 0, kFgBlit, slots, slots - 1, job.at, time, job.clock);
    {
        const ProfName name("Lossless");
        job.images = fg::record(cmd, generate, time);
        job.real = (int)job.images.size() - 1;
        if (job.paced && job.images.size() == 1) {
            job.images.insert(job.images.begin(), gen_multiplier() - 1, nullptr);
            job.real = gen_multiplier() - 1;
        }
    }
    job.submission = submit();
    job.arrival = Clock::now();
    {
        const frame_log::Timed timed(frame_log::g_display);
        fg_wait_present(false);  // at most one frame waiting: the images are reused two frames later
    }
    {
        std::lock_guard<std::mutex> lk(g_fgq_mutex);
        g_fgq.push_back(std::move(job));
    }
    g_fgq_cv.notify_all();
    return true;
}
bool present() {
    if (fast_scene::races()) {
        if (gen_on()) fg_wait_present(true);
        return present_frame();
    }
    return rp::enabled() ? present_frame_between() : gen_on() ? present_frame_fg() : present_frame();
}
}  // namespace

bool vsync() { return g_vsync.load(std::memory_order_relaxed); }
void set_drc_page(DrcPage* page) { g_drc_page.store(page, std::memory_order_release); }
void set_page(DrcPage* page) { g_page.store(page, std::memory_order_release); }
void set_drc_marks(DrcMarks* marks) { g_drc_marks.store(marks, std::memory_order_release); }

void set_drc_window_tv(bool on) { g_drc_window_tv.store(on, std::memory_order_relaxed); }
bool vsync_usual() { return native_window::kCanTear && (!g_has_mailbox.load() || vsync_by_rate()); }
bool vsync_off_tears() { return native_window::kCanTear && !g_has_mailbox.load(); }
void set_vsync_by_rate(bool on) {
    if (g_vsync_by_rate.exchange(on) != on && !g_vsync_chosen.load()) g_present_failed = VK_ERROR_OUT_OF_DATE_KHR;
}
void forget_vsync() {
    if (!g_vsync_chosen.exchange(false)) return;
    g_vsync = false;
    g_present_failed = g_drc_present_failed = VK_ERROR_OUT_OF_DATE_KHR;
}
bool vsync_matters() { return g_has_mailbox.load() ? !native_window::mailbox_never_tears() : native_window::kCanTear && g_has_immediate.load(); }
void set_vsync(bool v) {
    const bool chosen = g_vsync_chosen.exchange(true);
    if (g_vsync.exchange(v) == v && (chosen || v || !vsync_usual())) return;
    LOG("[vk] VSync %s", v ? "on" : "automatic");
    g_present_failed = VK_ERROR_OUT_OF_DATE_KHR;  // the swapchains are made again with the new mode
    g_drc_present_failed = VK_ERROR_OUT_OF_DATE_KHR;
}


static first_picture::First g_first_picture;
static void show_soon(uint32_t window) {
    g_unshown |= window;
    g_show_tries = 100;
    ss::look_again();
}

static void replace_window(ANativeWindow* w) {
    fg_wait_present(true);
    std::lock_guard<std::mutex> wl(g_window_mutex);
    if (w == g_sc.window) {
        g_sc.stale = true;  // same window, new size
        return;
    }
    if (g_sc.sc || g_sc.surface) {
        wait_record_idle(false);
        std::lock_guard<std::mutex> lk(R.queueMutex);
        vkQueueWaitIdle(R.queue);
        destroy_swapchain(g_sc, false);
    }
    if (g_sc.window) ANativeWindow_release(g_sc.window);
    g_sc.window = w;
    g_first_picture.again();
    if (w) ANativeWindow_acquire(w);
}

void set_window(ANativeWindow* w) {
    replace_window(w);
    if (w) show_soon(kMainWindow);
    else g_unshown &= ~kMainWindow;
}

static void attach_drc_window(ANativeWindow* w) {
    std::lock_guard<std::mutex> wl(g_window_mutex);
    Swapchain& sc = g_sc_drc;
    if (w == sc.window) {
        sc.stale = true;  // same window, new size
        return;
    }
    if (sc.sc || sc.surface) {
        wait_record_idle(false);
        std::lock_guard<std::mutex> lk(R.queueMutex);
        vkQueueWaitIdle(R.queue);
        destroy_swapchain(sc, false);
    }
    if (sc.window) ANativeWindow_release(sc.window);
    sc.window = w;
    if (w) ANativeWindow_acquire(w);
    LOG("[vk] GamePad display %s", w ? "attached" : "detached");
    // the main window's swapchain made again after it: on a Tegra X1 (Nvidia) one made before an extra window's
    // held the game at 20 fps (vsync off, a GamePad device joining while playing) until it was made again (the
    // VSync switch, a restart: 28-30 fps); not understood, but this is what helped
    if (w) g_present_failed = VK_ERROR_OUT_OF_DATE_KHR;
}

void set_drc_window(ANativeWindow* w) {
    attach_drc_window(w);
    if (w) show_soon(kDrcWindow);
    else g_unshown &= ~kDrcWindow;
}

void request_frame_generation(bool on, const char* dll, bool quality, float flowScale, int multiplier, bool uiDetection) {
    std::lock_guard<std::mutex> lk(g_fg_req_mutex);
    g_fg_lsfg = FgRequest{};
    g_fg_lsfg.on = on && dll && *dll;
    g_fg_lsfg.cfg.dll = dll ? dll : "";
    g_fg_lsfg.cfg.performance = !quality;
    g_fg_lsfg.cfg.flowScale = flowScale;
    g_fg_lsfg.cfg.multiplier = multiplier;
    g_fg_lsfg.cfg.uiDetection = uiDetection;
    if (g_fg_req.builtin && g_fg_req.on) return;  // "60 fps (generated)" is on: LSFG waits until it goes off
    g_fg_req = g_fg_lsfg;
    g_fg_req_pending = true;
}

// 60 fps (generated): the built-in reprojection on or off (at the next frame boundary); it goes before
// LSFG, whose settings come back when it is switched off
void request_builtin_frame_generation(int multiplier) {
    std::lock_guard<std::mutex> lk(g_fg_req_mutex);
    const bool on = multiplier > 0;
    if (on == (g_fg_req.builtin && g_fg_req.on) && (!on || g_fg_req.builtinMultiplier == std::max(multiplier, 2))) return;
    if (on) {
        g_fg_req = FgRequest{};
        g_fg_req.on = true;
        g_fg_req.builtin = true;
        g_fg_req.builtinMultiplier = std::max(multiplier, 2);
    } else {
        g_fg_req = g_fg_lsfg;
    }
    g_fg_req_pending = true;
}
bool builtin_frame_generation() { return rp::enabled(); }

void set_tv_aspect(int mode) {
    mode = std::clamp(mode, 0, kTaller);
    if (g_tv_aspect.exchange(mode) == mode) return;
    {
        std::lock_guard<std::mutex> wl(g_window_mutex);
        if (!g_sc.window) return;
    }
    show_soon(kMainWindow);  // the game rests behind the settings: its last picture takes the new shape at once
}
int tv_aspect() { return g_tv_aspect.load(); }
int picture_shape() { return only_picture_mode(); }
static float shown_shape() {
    if (g_tv_aspect.load(std::memory_order_relaxed) != kTaller) return 1;
    uint32_t w, h;
    tv_physical(w, h);
    const float shown = g_tv_shown_tall.load(std::memory_order_relaxed), tall = shown > 0 ? shown : w ? (float)h / (float)w : 0;
    return tall > 0 ? tall * 16 / 9 : 1;
}
float tv_taller() { return std::clamp(shown_shape(), 1.0f, 10.0f / 9); }
float tv_wider() { return std::clamp(1 / shown_shape(), 1.0f, 21.5f / 16); }
void set_dark_sides(float dark) { g_dark_sides = dark; }
void set_drc_shape(int shape) { g_drc_shape = std::clamp(shape, 0, 2); }
int drc_shape() { return g_drc_shape.load(); }

void set_backdrop_tv(bool on) { g_backdrop_tv = on; }

void set_off_tv_drawn(bool offTv) { g_off_tv_drawn = offTv; }
bool off_tv_drawn() { return g_off_tv_drawn; }
void set_page_drawn(bool page) { g_page_drawn = page; }
void set_scene_covered(bool covered) { g_scene_covered = covered; }

void set_layout(ScreenRect tv, ScreenRect drc, bool drcVisible, bool offTv) {
    {
        std::lock_guard<std::mutex> wl(g_window_mutex);
        auto same = [](const ScreenRect& a, const ScreenRect& b) { return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h; };
        if (same(tv, g_tv_rect) && same(drc, g_drc_rect) && drcVisible == g_drc_visible && offTv == g_off_tv_layout) return;
        g_tv_rect = tv;
        if (const ScreenRect& shown = offTv && drcVisible ? drc : tv; shown.w >= 0) g_tv_shown_tall = shown.w > 0 ? shown.h / shown.w : 0;
        g_drc_rect = drc;
        g_drc_visible = drcVisible;
        g_off_tv_layout = offTv;
        g_only_picture = offTv && drcVisible && tv.w < 0;
        if (!g_sc.window) return;
    }
    show_soon(kMainWindow);
}

// ---------------------------------------------------------------- init
void init() {
    shader_compiler_init();
    create_device();
    compile_journal_open_early();
    create_present_objects();
    const char* fg_env = getenv("PAINTSPLASH_FPS_GENERATED");
    const int fg_mode = fg_env ? atoi(fg_env) : 0;
    if (const char* dll = getenv("PAINTSPLASH_LSFG_DLL"); dll && *dll) {
        fg::Config c;
        c.dll = dll;
        if (const char* e = getenv("PAINTSPLASH_LSFG_QUALITY")) c.performance = !atoi(e);
        if (const char* e = getenv("PAINTSPLASH_LSFG_FLOW_SCALE")) c.flowScale = (float)atof(e);
        if (const char* e = getenv("PAINTSPLASH_LSFG_MULTIPLIER")) c.multiplier = atoi(e);
        if (const char* e = getenv("PAINTSPLASH_LSFG_UI_DETECTION")) c.uiDetection = atoi(e) != 0;
        g_fg_lsfg.on = true;
        g_fg_lsfg.cfg = c;
        if (!fg_mode) fg::load(c);
    }
    // 60 fps (generated) chosen in the app: on from the first frame (apply_frame_generation)
    if (fg_mode) request_builtin_frame_generation(fg_mode);
}

static bool lazy_clears() {
    static const bool on = getenv("PAINTSPLASH_NO_LAZY_CLEARS") == nullptr;
    return on;
}

static void record_pending_clear(Image& img) {
    Image::PendingClear c = img.pendingClear;
    img.pendingClear.on = false;
    prepare(img, Use::COPY_DST);
    VkImageSubresourceRange range{c.aspects, 0, 1, c.layer, 1};
    if (c.aspects & VK_IMAGE_ASPECT_COLOR_BIT)
        vkCmdClearColorImage(command_buffer(), img.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &c.value.color, 1, &range);
    else
        vkCmdClearDepthStencilImage(command_buffer(), img.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &c.value.depthStencil, 1, &range);
}

bool take_pending_clear(Image& img, uint32_t layer, uint32_t w, uint32_t h, VkImageAspectFlags& aspects, VkClearValue& value) {
    Image::PendingClear& c = img.pendingClear;
    if (!c.on || c.layer != layer || img.width != w || img.height != h) return false;  // prepare records it
    aspects = c.aspects;
    value = c.value;
    c.on = false;
    return true;
}

static void clear_surface(Surface* s, const float* rgba, bool clearDepth, float depth, bool clearStencil, uint32_t stencil,
                          uint32_t firstSlice = 0, uint32_t numSlices = 1) {
    if (!s || !s->img.image) return;
    draw_tv_page(s->addr);
    if (clearDepth && (s == g_depth_copy.from || s == g_depth_copy.to)) g_depth_copy.made = false;
    if (g_depth_copy.waits && clearDepth && (s == g_depth_copy.from || s == g_depth_copy.to)) {
        if (!clearStencil) {
            make_depth_copy();
        } else {
            g_depth_copy.waits = false;
            if (s == g_depth_copy.from) {
                end_pass();
                swap_images(s->img, g_depth_copy.to->img);
                s->img.contents = g_depth_copy.to->img.contents = 0;
            }
        }
    }
    before_write(s->img, s->img.layers == 1 && (!s->isDepth || (clearDepth && (clearStencil || !s->fmt.stencil))));
    uint32_t layers = std::min(numSlices, s->img.layers - std::min(firstSlice, s->img.layers - 1));
    if (lazy_clears() && layers == 1) {
        VkImageAspectFlags aspects = s->isDepth ? (clearDepth ? VK_IMAGE_ASPECT_DEPTH_BIT : 0) |
                                                      (clearStencil && s->fmt.stencil ? VK_IMAGE_ASPECT_STENCIL_BIT : 0)
                                                : VK_IMAGE_ASPECT_COLOR_BIT;
        if (!aspects) return;
        Image::PendingClear& c = s->img.pendingClear;
        if (c.on && c.layer != firstSlice) record_pending_clear(s->img);
        if (!c.on) c.aspects = 0;
        // the open render pass draws into it: what follows must start a pass that clears first
        bool attached = R.passDepth == s;
        for (auto* a : R.passColor) attached |= a == s;
        if (attached) end_pass();
        c.on = true;
        s->img.contents = 0;
        c.layer = firstSlice;
        c.aspects |= aspects;
        if (c.aspects == s->img.aspect) drop_last_store(s->img, firstSlice);
        if (s->isDepth) {
            if (aspects & VK_IMAGE_ASPECT_DEPTH_BIT) c.value.depthStencil.depth = depth;
            if (aspects & VK_IMAGE_ASPECT_STENCIL_BIT) c.value.depthStencil.stencil = stencil;
        } else if (s->fmt.kind == FormatInfo::FLOAT) {
            memcpy(c.value.color.float32, rgba, 16);
        } else {
            for (int i = 0; i < 4; i++) c.value.color.uint32[i] = (uint32_t)rgba[i];
        }
        mark_gpu_written(s);
        if (c.aspects == s->img.aspect && s->img.layers == 1) {
            s->clearSeq = s->writeSeq;
            first_use(s->img, true);
        }
        return;
    }
    prepare(s->img, Use::COPY_DST);
    VkCommandBuffer cmd = command_buffer();
    uint32_t n = std::min(numSlices, s->img.layers - std::min(firstSlice, s->img.layers - 1));
    if (s->isDepth) {
        VkImageAspectFlags aspect = (clearDepth ? VK_IMAGE_ASPECT_DEPTH_BIT : 0) |
                                    (clearStencil && s->fmt.stencil ? VK_IMAGE_ASPECT_STENCIL_BIT : 0);
        if (aspect) {
            VkClearDepthStencilValue v{depth, stencil};
            VkImageSubresourceRange range{aspect, 0, 1, firstSlice, n};
            vkCmdClearDepthStencilImage(cmd, s->img.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &v, 1, &range);
        }
    } else {
        VkClearColorValue v{};
        if (s->fmt.kind == FormatInfo::FLOAT) memcpy(v.float32, rgba, 16);
        else for (int i = 0; i < 4; i++) v.uint32[i] = (uint32_t)rgba[i];
        VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, firstSlice, n};
        vkCmdClearColorImage(cmd, s->img.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &v, 1, &range);
    }
    mark_gpu_written(s);
}

void clear_color(const uint32_t* regs, uint32_t cb, const float rgba[4]) {
    uint32_t first = 0, num = 1;
    // (at the current resolution scale: the draws that follow use that image)
    Surface* s = surface_from_color_buffer(cb, &first, &num);
    if (log_this_frame() && s)
        LOG("[clear] color %08X %ux%u fmt %X -> %.3f %.3f %.3f %.3f", s->addr, s->width, s->height, s->format, rgba[0], rgba[1], rgba[2], rgba[3]);
    clear_surface(s, rgba, false, 0, false, 0, first, num);
}

void clear_depth_stencil(const uint32_t* regs, uint32_t db, float depth, uint32_t stencil, uint32_t flags) {
    // flags: 1 = depth, 2 = stencil
    uint32_t first = 0, num = 1;
    Surface* s = surface_from_depth_buffer(db, &first, &num);
    if (log_this_frame() && s)
        LOG("[clear] depth %08X %ux%ux%u fmt %X vk %d -> depth %.4f stencil %u flags %u slices %u+%u", s->addr, s->width, s->height,
            s->slices, s->format, (int)s->fmt.format, depth, stencil, flags, first, num);
    if ((flags & 1) && s && s->addr == R.mainDepthAddr && rp::enabled()) {
        static uint64_t lastFrame = ~0ull;
        static uint32_t lastAddr = 0;
        if (lastFrame == R.frame && lastAddr == s->addr && !s->img.pendingClear.on) rp::scene_done(color_target(regs, 0), s);
        lastFrame = R.frame;
        lastAddr = s->addr;
    }
    clear_surface(s, nullptr, flags & 1, depth, (flags & 2) != 0, stencil, first, num);
}

// ---------------------------------------------------------------- copies
void copy_surface(uint32_t src, uint32_t srcMip, uint32_t srcSlice, uint32_t dst, uint32_t dstMip, uint32_t dstSlice) {
    void copy_surface_impl(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
    copy_surface_impl(src, srcMip, srcSlice, dst, dstMip, dstSlice);
}

static std::atomic<float> g_drc_picture_aspect{16.0f / 9.0f};
float drc_picture_aspect() {
    uint32_t w = 0, h = 0;
    drc_physical(w, h);
    float spread = spread_aspect(w, h);
    return spread > 0 ? spread : g_drc_picture_aspect.load(std::memory_order_relaxed);
}
void set_drc_spread(float aspect, bool whole) {
    g_drc_spread_aspect.store(aspect, std::memory_order_relaxed);
    g_drc_spread_whole.store(whole, std::memory_order_relaxed);
}
void set_cut(uint32_t parts, float missingLeft, float missingRight, float white) {
    g_cut.store(parts, std::memory_order_relaxed);
    g_cut_missing = {missingLeft, missingRight};
    g_cut_white = white;
}
bool cut_full() { return g_cut.load(std::memory_order_relaxed) & cut_top::kFull; }
void set_drc_entry(bool on, float paper) {
    g_drc_entry_paper = paper;
    g_drc_entry.store(on, std::memory_order_relaxed);
}
void set_drc_hidden(bool hidden) { g_drc_hidden.store(hidden, std::memory_order_relaxed); }
void set_drc_asleep(bool asleep) { g_drc_asleep.store(asleep, std::memory_order_relaxed); }
bool drc_asleep() { return g_drc_asleep.load(std::memory_order_relaxed); }
void set_drc_unseen(bool unseen) { g_drc_unseen.store(unseen, std::memory_order_relaxed); }
void set_drc_back(uint32_t rgb) { g_drc_back.store(rgb, std::memory_order_relaxed); }
int drc_ready() {
    std::unique_lock<std::mutex> wl(g_window_mutex, std::try_to_lock);
    if (!wl) return drc_arrival::kBusy;
    return g_sc_drc.stale ? drc_arrival::kWaiting : look_for_drc_picture();
}
static bool g_game_drawn = false;
void set_game_drawn(bool drawn) { g_game_drawn = drawn; }
void set_game_step(int parts) { g_game_step = std::max(parts, 1) * 16'683'333ll / 12; }
bool game_shown() { return g_first_picture.shown(frames_finished()); }
bool drc_spread() { return g_drc_spread_aspect.load(std::memory_order_relaxed) > 0; }

static Surface* g_pending_tv_s = nullptr;
static uint32_t g_pending_tv_addr = 0;
static uint64_t g_pending_tv_seq = 0;
static uint64_t g_pending_tv_frame = 0;
static std::atomic<bool> g_tv_shown_last{true};

// with one display the GamePad's picture is the picture, and nothing shows the TV's
static bool tv_never_shown() {
    return (game_state::now() & game_state::kOffTv) && g_tv_rect.w < 0 && !g_backdrop_tv.load(std::memory_order_relaxed) && !g_sc_drc.window;
}

static bool tv_shown_now() {
    if (tv_never_shown()) return false;
    return !R.tv.img.image || g_tv_rect.w >= 0 || backdrop_tv(g_tv_rect, g_drc_visible) ||
           (g_sc_drc.window && (g_drc_window_tv.load(std::memory_order_relaxed) || g_drc_entry.load(std::memory_order_relaxed)));
}

bool scene_unseen() { return g_scene_covered && !g_tv_shown_last.load(std::memory_order_relaxed); }

static bool hidden_tv_on() {
    static const char* e = getenv("PAINTSPLASH_VK_SKIP_HIDDEN_TV");
    return !(e && *e && std::atoi(e) == 0);
}

void drc_fill_next(float light) {
    R.drc.fillNext = true;
    R.drc.darkNext = 1 - light;
}

static uint64_t guest_place(const Surface* s) { return (uint64_t)s->addr << 32 | s->width << 16 | s->height; }
bool pad_left_out(const Surface* target) { return g_pad_left_out && target && guest_place(target) == g_pad_from; }
bool pad_old() { return g_pad_old; }

static struct ShownCopy {
    const Surface* from = nullptr;
    uint64_t frame = 0;
} g_shown_copy;

bool shown_copy_waits(const Surface* s) {
    return g_shown_copy.from == s && g_shown_copy.frame == R.frame && hidden_tv_on() && !g_tv_shown_last.load(std::memory_order_relaxed);
}

static void record_scan_copy(Surface* s, uint32_t target) {
    Screen& scr = (target & 1) ? R.tv : R.drc;
    DrcMarks* const marks = target & 1 ? nullptr : g_drc_marks.load(std::memory_order_acquire);
    scr.fill = std::exchange(scr.fillNext, false);
    scr.dark = std::exchange(scr.darkNext, 0.0f);
    // the GamePad keeps 16:9: of a taller TV picture it gets the middle, except in Off-TV Play
    const uint32_t middle = !(target & 1) && tv_shape_lasts() ? (uint32_t)std::lround((float)s->img.height / s->ay) : s->img.height;
    const uint32_t across = !(target & 1) && tv_shape_lasts() ? (uint32_t)std::lround((float)s->img.width / s->ax) : s->img.width;
    const uint32_t rows = g_off_tv_drawn ? s->img.height : middle, columns = g_off_tv_drawn ? s->img.width : across;
    // a page of the GamePad laid out for the whole picture has its marks and touches there too
    const VkExtent2D page = g_off_tv_drawn && g_drc_spread_whole.load(std::memory_order_relaxed) ? VkExtent2D{columns, rows} : VkExtent2D{across, middle};
    if (!(target & 1)) {
        g_drc_picture_aspect.store((float)page.width / (float)page.height, std::memory_order_relaxed);
        g_pad_old = pad_left_out(s);
        if (g_pad_old) return;
    }
    const ProfName name(target & 1 ? "TV" : "GamePad");
    const VkImageUsageFlags usage = s->img.usage | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    if (!scr.img.image || scr.img.width != columns || scr.img.height != rows || scr.img.format != s->img.format || scr.img.usage != usage) {
        if (scr.img.image) retire_image(scr.img);
        scr.img = Image{};
        scr.viewed = VK_NULL_HANDLE;
        if (!create_image(scr.img, VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D, s->img.format, columns, rows, 1, 1, 1, usage, false, false, false)) return;
    }
    scr.tall = (float)rows / (float)middle;
    scr.wide = (float)columns / (float)across;
    if (!marks && rows == s->img.height && columns == s->img.width && copy_whole(s->img, scr.img)) {
        if (!(target & 1)) g_shown_copy = {s, R.frame};
        return;
    }
    prepare(s->img, Use::COPY_SRC);
    prepare(scr.img, Use::COPY_DST);
    VkImageCopy c{};
    c.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    c.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    c.srcOffset.x = (int32_t)(s->img.width - columns) / 2;
    c.srcOffset.y = (int32_t)(s->img.height - rows) / 2;
    c.extent = {columns, rows, 1};
    vkCmdCopyImage(command_buffer(), s->img.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, scr.img.image,
                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
    if (marks) marks->draw(scr.img, scr.srgb, (float)page.width / (float)columns, (float)page.height / (float)rows);
}

void copy_to_scan(uint32_t cb, uint32_t target) {
    Surface* s = surface_from_color_buffer(cb);
    if (log_this_frame()) LOG("[scan] copy %08X (%ux%u) to %s", cb, s ? s->img.width : 0, s ? s->img.height : 0, (target & 1) ? "TV" : "DRC");
    if (!s || !s->img.image) return;
    rp::scene_over();
    rp::picture_from(s->addr, target & 1);
    if (target & 1) g_tv_from = guest_place(s);
    hud_coverage_end(s);
    if ((target & 1) && hidden_tv_on() && !g_tv_shown_last.load(std::memory_order_relaxed)) {
        g_pending_tv_s = s;
        g_pending_tv_addr = s->addr;
        g_pending_tv_seq = s->writeSeq;
        g_pending_tv_frame = R.frame;
        static uint64_t deferred = 0;
        if (++deferred == 1 || deferred % 3600 == 0)
            LOG("[hidden tv] TV copy waits while no output shows the TV picture (%llu)", (unsigned long long)deferred);
        return;
    }
    if (target & 1) draw_tv_page(s->addr);
    record_scan_copy(s, target);
    if (!(target & 1)) g_pad_from = guest_place(s);
}

void reset_deferred_device_state() {
    g_color_copy = {};
    g_depth_copy = {};
    g_pending_tv_s = nullptr;
    g_shown_copy = {};
}

bool tv_copy_waits(const Surface* s) { return s == g_pending_tv_s; }

bool tv_page_unseen(const Surface* s) {
    return tv_copy_waits(s) && g_pending_tv_frame + 1 >= R.frame && hidden_tv_on() && !g_tv_shown_last.load(std::memory_order_relaxed);
}

static void take_pending_tv(bool force) {
    if (!g_pending_tv_s || g_pending_tv_frame + 1 < R.frame) return;
    if (!force && !g_tv_shown_last.load(std::memory_order_relaxed)) return;
    Surface* s = g_pending_tv_s;
    uint32_t addr = g_pending_tv_addr;
    uint64_t seq = g_pending_tv_seq;
    g_pending_tv_s = nullptr;
    g_pending_tv_addr = 0;
    g_pending_tv_seq = 0;
    auto range = R.surfaces.equal_range(addr);
    for (auto it = range.first; it != range.second; ++it) {
        if (it->second.get() != s) continue;
        if (s->img.image) {
            if (s->writeSeq != seq) {
                static uint64_t changed = 0;
                if (++changed == 1 || changed % 3600 == 0)
                    LOG("[hidden tv] late TV copy recorded from a surface written since the game's copy (%llu)", (unsigned long long)changed);
            }
            draw_tv_page(s->addr);
            record_scan_copy(s, 1);
        }
        break;
    }
}

static void take_shown_tv() {
    static uint64_t needed = 0;
    {
        const std::unique_lock<std::mutex> wl = window_for_drawing();
        g_tv_shown_last.store(tv_shown_now(), std::memory_order_relaxed);
        if (!tv_never_shown()) needed = R.frame;
    }
    if (R.tv.img.image && R.frame > needed + 300) {
        if (R.tv.view) on_complete([old = std::exchange(R.tv.view, VK_NULL_HANDLE)] { vkDestroyImageView(R.device, old, nullptr); });
        retire_image(R.tv.img);
        R.tv.img = Image{};
        R.tv.viewed = VK_NULL_HANDLE;
    }
    take_pending_tv(false);
}

void set_tv_format(uint32_t gx2Format, bool tv) {
    (tv ? R.tv : R.drc).srgb = (gx2Format & 0x400) != 0;
}

// ---------------------------------------------------------------- debug image dumps (PNG)
static void png_chunk(std::vector<uint8_t>& png, const char* type, const uint8_t* data, uint32_t len) {
    const uint8_t be[4] = {(uint8_t)(len >> 24), (uint8_t)(len >> 16), (uint8_t)(len >> 8), (uint8_t)len};
    png.insert(png.end(), be, be + 4);
    png.insert(png.end(), type, type + 4);
    if (len) png.insert(png.end(), data, data + len);
    uLong crc = crc32(0, (const Bytef*)type, 4);
    if (len) crc = crc32(crc, data, len);
    const uint8_t c[4] = {(uint8_t)(crc >> 24), (uint8_t)(crc >> 16), (uint8_t)(crc >> 8), (uint8_t)crc};
    png.insert(png.end(), c, c + 4);
}

static std::atomic<int> g_pictures_writing{0};
static std::atomic<unsigned> g_png_parts{0};
int pictures_pending() { return g_pictures_writing.load(); }

static std::vector<uint8_t> encode_png(const uint8_t* rgba, uint32_t w, uint32_t h) {
    std::vector<uint8_t> raw((size_t)(w * 4 + 1) * h);
    for (uint32_t y = 0; y < h; y++) {
        raw[(size_t)y * (w * 4 + 1)] = 0;
        memcpy(&raw[(size_t)y * (w * 4 + 1) + 1], rgba + (size_t)y * w * 4, (size_t)w * 4);
    }
    uLongf clen = compressBound(raw.size());
    std::vector<uint8_t> comp(clen);
    if (compress2(comp.data(), &clen, raw.data(), raw.size(), 6) != Z_OK) return {};
    std::vector<uint8_t> png{0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    png.reserve(clen + 64);
    uint8_t ihdr[13] = {(uint8_t)(w >> 24), (uint8_t)(w >> 16), (uint8_t)(w >> 8), (uint8_t)w,
                        (uint8_t)(h >> 24), (uint8_t)(h >> 16), (uint8_t)(h >> 8), (uint8_t)h, 8, 6, 0, 0, 0};
    png_chunk(png, "IHDR", ihdr, 13);
    png_chunk(png, "IDAT", comp.data(), (uint32_t)clen);
    png_chunk(png, "IEND", nullptr, 0);
    return png;
}

static bool write_png(const char* path, const std::vector<uint8_t>& png) {
    if (png.empty()) return false;
    std::string part = std::string(path) + ".part" + std::to_string(++g_png_parts);
    FILE* f = fopen(part.c_str(), "wb");
    if (!f) return false;
    bool ok = fwrite(png.data(), 1, png.size(), f) == png.size();
    ok = fclose(f) == 0 && ok;
    if (ok) ok = rename(part.c_str(), path) == 0;
    if (!ok) remove(part.c_str());
    return ok;
}

static float half_to_float(uint16_t h) {
    uint32_t s = (h >> 15) & 1, e = (h >> 10) & 0x1F, m = h & 0x3FF;
    float v = e ? ldexpf(1.0f + m / 1024.0f, (int)e - 15) : ldexpf(m / 1024.0f, -14);
    return s ? -v : v;
}


bool dump_texture(Image& src, const char* name, bool async, bool srgbEncode, TakePng take) {
    if (!src.image) return false;
    uint32_t w = src.width, h = src.height;
    VkFormat f = src.format;
    bool depth = (src.aspect & VK_IMAGE_ASPECT_DEPTH_BIT) != 0;
    uint32_t layers = depth ? std::max(src.layers, 1u) : 1;  // depth: all array slices side by side
    uint32_t bpp;
    switch (f) {
    case VK_FORMAT_R8_UNORM: bpp = 1; break;
    case VK_FORMAT_D16_UNORM: bpp = 2; break;
    case VK_FORMAT_R16G16B16A16_SFLOAT: bpp = 8; break;
    case VK_FORMAT_R8G8B8A8_UNORM: case VK_FORMAT_R8G8B8A8_SRGB: case VK_FORMAT_A2B10G10R10_UNORM_PACK32:
    case VK_FORMAT_B10G11R11_UFLOAT_PACK32: case VK_FORMAT_D32_SFLOAT: case VK_FORMAT_D32_SFLOAT_S8_UINT:
    case VK_FORMAT_D24_UNORM_S8_UINT: case VK_FORMAT_X8_D24_UNORM_PACK32: bpp = 4; break;
    default: LOG("[gfx] dump: unsupported format %d", (int)f); return false;
    }
    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bi.size = (VkDeviceSize)w * h * bpp * layers;
    bi.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    VmaAllocationCreateInfo ai{};
    ai.usage = VMA_MEMORY_USAGE_AUTO;
    ai.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    VkBuffer buf;
    VmaAllocation alloc;
    VmaAllocationInfo info{};
    if (vmaCreateBuffer(R.vma, &bi, &ai, &buf, &alloc, &info) != VK_SUCCESS) return false;
    prepare(src, Use::COPY_SRC);
    std::vector<VkBufferImageCopy> regions;
    for (uint32_t z = 0; z < layers; z++) {
        VkBufferImageCopy c{};
        c.bufferOffset = (VkDeviceSize)z * w * h * bpp;
        c.imageSubresource = {depth ? (VkImageAspectFlags)VK_IMAGE_ASPECT_DEPTH_BIT : (VkImageAspectFlags)VK_IMAGE_ASPECT_COLOR_BIT,
                              0, z, 1};
        c.imageExtent = {w, h, 1};
        regions.push_back(c);
    }
    vkCmdCopyImageToBuffer(command_buffer(), src.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buf, (uint32_t)regions.size(),
                           regions.data());
    std::string file = name;
    // the pixels are copied out on the render thread; converting and encoding the PNG (tens of ms for
    // a full-size picture, e.g. a save state's) runs on a thread of its own when async
    auto write = [=]() {
        vmaInvalidateAllocation(R.vma, alloc, 0, VK_WHOLE_SIZE);
        auto copy = std::make_shared<std::vector<uint8_t>>((const uint8_t*)info.pMappedData,
                                                           (const uint8_t*)info.pMappedData + bi.size);
        vmaDestroyBuffer(R.vma, buf, alloc);
        auto encode = [=]() {
            const uint8_t* raw = copy->data();
            uint32_t W = w * layers;
            std::vector<uint8_t> px((size_t)W * h * 4);
            if (depth) {
                // grey image, contrast-stretched to the range of values present
                for (uint32_t z = 0; z < layers; z++) {
                    std::vector<float> v((size_t)w * h);
                    for (size_t i = 0; i < v.size(); i++) {
                        size_t k = (size_t)z * w * h + i;
                        if (f == VK_FORMAT_D16_UNORM) v[i] = ((const uint16_t*)raw)[k] / 65535.0f;
                        else if (f == VK_FORMAT_D24_UNORM_S8_UINT || f == VK_FORMAT_X8_D24_UNORM_PACK32)
                            v[i] = (((const uint32_t*)raw)[k] & 0xFFFFFF) / 16777215.0f;
                        else v[i] = ((const float*)raw)[k];
                    }
                    float lo = 1, hi = 0;
                    for (float x : v) if (x < 1.0f) { lo = std::min(lo, x); hi = std::max(hi, x); }
                    for (uint32_t y = 0; y < h; y++)
                        for (uint32_t x = 0; x < w; x++) {
                            float d = v[(size_t)y * w + x];
                            uint8_t g = d >= 1.0f ? 255 : (uint8_t)std::clamp((d - lo) / std::max(hi - lo, 1e-6f) * 230.0f, 0.0f, 230.0f);
                            uint8_t* o = &px[((size_t)y * W + z * w + x) * 4];
                            o[0] = o[1] = o[2] = g;
                            o[3] = 255;
                        }
                }
            } else {
                for (size_t i = 0; i < (size_t)w * h; i++) {
                    uint8_t* o = &px[i * 4];
                    uint32_t v = 0;
                    if (bpp == 4) memcpy(&v, raw + i * 4, 4);
                    if (f == VK_FORMAT_A2B10G10R10_UNORM_PACK32) {
                        o[0] = (v & 0x3FF) >> 2; o[1] = ((v >> 10) & 0x3FF) >> 2; o[2] = ((v >> 20) & 0x3FF) >> 2;
                    } else if (f == VK_FORMAT_R8G8B8A8_UNORM || f == VK_FORMAT_R8G8B8A8_SRGB) {
                        memcpy(o, raw + i * 4, 3);
                    } else if (f == VK_FORMAT_R8_UNORM) {
                        o[0] = o[1] = o[2] = raw[i];
                    } else if (f == VK_FORMAT_B10G11R11_UFLOAT_PACK32) {
                        auto f11 = [](uint32_t m, uint32_t e) { return e ? ldexpf(1.0f + m / 64.0f, (int)e - 15) : ldexpf(m / 64.0f, -14); };
                        float r = f11(v & 0x3F, (v >> 6) & 0x1F), g = f11((v >> 11) & 0x3F, (v >> 17) & 0x1F),
                              b = ldexpf(1.0f + ((v >> 22) & 0x1F) / 32.0f, (int)((v >> 27) & 0x1F) - 15);
                        o[0] = (uint8_t)std::min(255.0f, r * 255); o[1] = (uint8_t)std::min(255.0f, g * 255); o[2] = (uint8_t)std::min(255.0f, b * 255);
                    } else {  // RGBA16F
                        for (int c = 0; c < 3; c++) {
                            uint16_t hv;
                            memcpy(&hv, raw + i * 8 + c * 2, 2);
                            o[c] = (uint8_t)std::clamp(half_to_float(hv) * 255.0f, 0.0f, 255.0f);
                        }
                    }
                    o[3] = 255;
                    if (srgbEncode)
                        for (int c = 0; c < 3; c++) {
                            float x = o[c] / 255.0f;
                            x = x <= 0.0031308f ? x * 12.92f : 1.055f * powf(x, 1 / 2.4f) - 0.055f;
                            o[c] = (uint8_t)std::clamp(x * 255.0f + 0.5f, 0.0f, 255.0f);
                        }
                }
            }
            std::vector<uint8_t> png = encode_png(px.data(), W, h);
            if (take) take(std::move(png));
            else if (write_png(file.c_str(), png)) LOG("[gfx] wrote %s (%ux%u)", file.c_str(), W, h);
            if (async) g_pictures_writing--;
        };
        if (async) std::thread(encode).detach();
        else encode();
    };
    if (async) {
        g_pictures_writing++;
        on_complete(write);
    } else {
        wait_idle();
        write();
    }
    return true;
}

static std::set<uint64_t> g_dump_frames = [] {
    std::set<uint64_t> f;
    if (const char* e = getenv("PAINTSPLASH_DUMP_FRAMES"))
        for (const char* p = e; *p;) {
            f.insert(strtoull(p, (char**)&p, 10));
            while (*p == ',') p++;
        }
    return f;
}();

static void dump_tv(uint64_t frame) {
    char name[64];
    snprintf(name, sizeof name, "frame_%llu.png", (unsigned long long)frame);
    dump_texture(R.tv.img, name, true, R.tv.srgb);
    if (R.drc.img.image) {
        snprintf(name, sizeof name, "frame_%llu_drc.png", (unsigned long long)frame);
        dump_texture(R.drc.img, name, true, R.drc.srgb);
    }
}

// ---------------------------------------------------------------- swap
uint64_t frames_submitted() { return g_frames_submitted.load(); }

uint64_t frames_finished() { return g_frames_completed.load(); }

uint64_t frames_completed() {
    static const bool strict = getenv("PAINTSPLASH_STRICT_FLIPS") != nullptr;
    uint64_t done = g_frames_completed.load();
    return strict ? done : std::min<uint64_t>(g_frames_submitted.load(), done + 1);
}

static std::mutex g_completed_mutex;
static std::condition_variable g_completed_cv;
void wait_frames_completed(uint64_t frames, std::chrono::microseconds longest) {
    std::unique_lock<std::mutex> lk(g_completed_mutex);
    g_completed_cv.wait_for(lk, longest, [=] { return frames_completed() >= frames; });
}
bool wait_frames_completed_parked(uint64_t frames, std::chrono::steady_clock::time_point deadline) {
    auto pred = [](void* ctx) -> bool { return frames_completed() >= *(const uint64_t*)ctx; };
    return threads::park_wait_until(g_completed_mutex, g_completed_cv, deadline, pred, &frames);
}
static void count_frame(std::atomic<uint64_t>& frames) {
    {
        std::lock_guard<std::mutex> lk(g_completed_mutex);
        frames++;
    }
    g_completed_cv.notify_all();
}

// The game paces itself on frames finishing on the GPU (flips wait for them). Submissions are only
// polled when the render thread submits again, which can be most of a frame later while the game
// waits, serializing CPU and GPU. Instead each frame ends with an empty submission signalling a
// fence of its own, and a thread waits on those and reports completion right away.
namespace {
std::mutex g_fw_mutex;
std::condition_variable g_fw_cv;
struct GpuWait { VkFence fence; uint64_t record; int64_t sent; };
std::deque<GpuWait> g_fw_pending;
std::vector<VkFence> g_fw_free;

void frame_waiter_thread() {
    platform::set_thread_name("GX2 frame wait");
    platform::set_record_priority();
    for (;;) {
        VkFence f;
        uint64_t record;
        int64_t sent;
        {
            std::unique_lock<std::mutex> lk(g_fw_mutex);
            g_fw_cv.wait(lk, [] { return !g_fw_pending.empty(); });
            f = g_fw_pending.front().fence;
            record = g_fw_pending.front().record;
            sent = g_fw_pending.front().sent;
            g_fw_pending.pop_front();
        }
        wait_fence(f);
        if (record) {
            {
                std::lock_guard<std::mutex> lk(g_record_mutex);
                g_record_done_ns[record % 128] = ns_of(Clock::now());
                g_record_finished_id = record;
            }
            g_record_cv.notify_all();
            continue;
        }
        vkResetFences(R.device, 1, &f);
        g_frame_done_ns[g_frames_completed.load() % 16] = ns_of(Clock::now());
        frame_log::g_finished += ns_of(Clock::now()) - sent;
        count_frame(g_frames_completed);
        std::lock_guard<std::mutex> lk(g_fw_mutex);
        g_fw_free.push_back(f);
    }
}

void start_frame_waiter() {
    static std::once_flag once;
    std::call_once(once, [] { std::thread(frame_waiter_thread).detach(); });
}

void wait_for_gpu(VkFence f, uint64_t record, int64_t sent) {
    std::lock_guard<std::mutex> lk(g_fw_mutex);
    g_fw_pending.push_back({f, record, sent});
    g_fw_cv.notify_one();
}

void submit_frame_end(VkFence f) {
    {
        std::lock_guard<std::mutex> lk(R.queueMutex);
        VK_CHECK(vkQueueSubmit(R.queue, 0, nullptr, f));
    }
    wait_for_gpu(f, 0, ns_of(wait_record_submitted(g_record_submitted_id)));
}

// after the frame's work has been submitted: queue order makes this fence signal once it is done
void signal_frame_end() {
    start_frame_waiter();
    VkFence f = VK_NULL_HANDLE;
    {
        std::lock_guard<std::mutex> lk(g_fw_mutex);
        if (!g_fw_free.empty()) {
            f = g_fw_free.back();
            g_fw_free.pop_back();
        }
    }
    if (!f) {
        VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        VK_CHECK(vkCreateFence(R.device, &fi, nullptr, &f));
    }
    if (rec::enabled()) enqueue_record_frame_end(f);
    else submit_frame_end(f);
}
}  // namespace

void cache_warm_step();
const char* capture_begin_frame();
void report_stats(double frames);
size_t pipelines_created();
uint64_t compile_ms();
extern uint64_t g_draws_left_out;

void descriptor_cache_trim();
void drop_still_window();

// TV image dumps requested ahead of time (save state thumbnails and checks)
static std::mutex g_tv_dump_mu;
struct TvDump {
    uint64_t frame;
    std::string path;
    TakePng take;
};
static std::vector<TvDump> g_tv_dumps;
uint64_t frame_count() { return __atomic_load_n(&R.frame, __ATOMIC_RELAXED); }
void request_tv_dump(const std::string& path, int frames_ahead) {
    std::lock_guard<std::mutex> lk(g_tv_dump_mu);
    g_tv_dumps.push_back({frame_count() + frames_ahead, path, {}});
}
void request_tv_picture(TakePng take) {
    std::lock_guard<std::mutex> lk(g_tv_dump_mu);
    g_tv_dumps.push_back({frame_count(), {}, std::move(take)});
}
static void service_tv_dumps() {
    std::lock_guard<std::mutex> lk(g_tv_dump_mu);
    for (auto it = g_tv_dumps.begin(); it != g_tv_dumps.end();)
        if (Screen& shown = (game_state::now() & game_state::kOffTv) && R.drc.img.image ? R.drc : R.tv; it->frame <= R.frame && shown.img.image) {
            if (!dump_texture(shown.img, it->path.c_str(), true, shown.srgb, it->take) && it->take) it->take({});
            it = g_tv_dumps.erase(it);
        } else {
            ++it;
        }
}
static bool tv_dump_pending() {
    std::lock_guard<std::mutex> lk(g_tv_dump_mu);
    for (auto it = g_tv_dumps.begin(); it != g_tv_dumps.end(); ++it)
        if (it->frame <= R.frame) return true;
    return false;
}
void take_tv_dumps() {
    if (!tv_dump_pending()) return;
    end_pass();
    take_pending_tv(true);
    service_tv_dumps();
}

// performance overlay: game frame times over one-second windows, and running totals for the average
static std::mutex g_perf_mu;
static float g_perf[kPerfStats];
// The frame rate and every setting that decides how long a picture takes
struct PlayedWith {
    bool between = false;
    std::array<float, 22> all{};
    bool operator==(const PlayedWith&) const = default;
};
static PlayedWith played_with() {
    float kind = 0, flow = 0, fine = 0;  // of the pictures in between; kind 0: none, 100 and more: the network's
    {
        std::lock_guard<std::mutex> lk(g_fg_req_mutex);
        const FgRequest& r = g_fg_req;
        if (g_fg_req_pending ? r.on : gen_on()) {
            kind = (float)(r.builtin ? r.builtinMultiplier : 100 + r.cfg.multiplier);
            if (!r.builtin) flow = r.cfg.flowScale, fine = !r.cfg.performance;
        }
    }
    float scales[2];
    resolution_wanted(scales);
    const looks::Colours c = looks::colours();
    const auto list = [](auto... x) { return std::array{(float)x...}; };
    return {kind != 0, list(native_rate::parts(), kind, flow, fine, scales[0], scales[1], shadows(), sharp_shadows(), depth_of_field(), edge_smoothing(), smaa(), fsr(), aniso_enabled(), fast_shaders(),
                            tv_aspect(), hdr::live(hdr::kGame), hdr::live(hdr::kSecond), c.sharp, c.saturation, c.brightness, c.contrast, c.gamma)};
}
static LastPictures g_played;  // all with g_played_with and at one place
static PlayedWith g_played_with;
static std::atomic<uint64_t> g_game_us{0}, g_place{0};
static std::atomic<bool> g_pausing{false}, g_stood{false};
void note_game_time(uint64_t us) { g_game_us.store(us, std::memory_order_relaxed); }
void note_place(uint64_t place) { g_place.store(place, std::memory_order_relaxed); }
void note_pause(bool on) {
    g_stood = true;
    g_pausing = on;
}
static void note_played(double ms) {
    static uint64_t before = 0, shaders = 0;
    static double game_before = 0;
    const double game = (double)g_game_us.load(std::memory_order_relaxed) / 1000, worked = game - std::exchange(game_before, game);
    const bool waited = waited_for_shaders(shaders);  // happens once, says nothing about the settings
    const PlayedWith with = played_with();
    const uint64_t place = g_place.load(std::memory_order_relaxed);
    const bool stood = g_pausing || g_stood.exchange(false), moved = std::exchange(before, place) != place;
    std::lock_guard<std::mutex> lk(g_perf_mu);
    if (g_played_with != with || moved || !place) {
        g_played.clear();
        rp::forget_cost();
        g_played_with = with;
    } else if (!stood && !waited && ms <= 1000) {
        g_played.add(ms, worked, resolution_scale());
    }
}
static void perf_frame() {
    using clk = std::chrono::steady_clock;
    static clk::time_point last{}, windowStart{};
    static double sumMs = 0, maxMs = 0;
    static int frames = 0, late = 0;
    static uint64_t presents0 = 0;
    static double totalFrames = 0, totalSec = 0;
    clk::time_point now = clk::now();
    if (last != clk::time_point{}) {
        double ms = std::chrono::duration<double, std::milli>(now - last).count();
        sumMs += ms;
        maxMs = std::max(maxMs, ms);
        if (ms > 40) late++;
        frames++;
        note_played(ms);
        // gaps over a second are the app paused or in the background, not game frames
        if (ms <= 1000) {
            std::lock_guard<std::mutex> lk(g_perf_mu);
            totalFrames++;
            totalSec += ms / 1000;
            g_perf[5] = (float)totalFrames;
            g_perf[6] = (float)totalSec;
        }
    } else {
        windowStart = now;
    }
    last = now;
    double el = std::chrono::duration<double>(now - windowStart).count();
    if (el >= 1.0 && frames) {
        uint64_t p = g_presents.load(std::memory_order_relaxed);
        std::lock_guard<std::mutex> lk(g_perf_mu);
        g_perf[0] = (float)(frames / el);
        g_perf[1] = (float)(sumMs / frames);
        g_perf[2] = (float)maxMs;
        g_perf[3] = (float)((p - presents0) / el);
        g_perf[4] = fg::loaded() ? fg::gpu_ms() : 0.0f;
        if (platform::detailed_log()) LOG("[perf] game %.1f fps, frame %.1f ms, max %.1f, late %d", g_perf[0], g_perf[1], g_perf[2], late);
        late = 0;
        presents0 = p;
        windowStart = now;
        sumMs = maxMs = 0;
        frames = 0;
    }
}
Play last_play() {
    const PlayedWith now = played_with();
    Play p{.between = now.between};
    {
        std::lock_guard<std::mutex> lk(g_perf_mu);
        if (g_played_with != now || !g_played.enough()) return p;
        p = {true, p.between, g_played.steady(), g_played.game(), g_played.scale()};
        p.place = g_place.load(std::memory_order_relaxed);
        p.with.assign(now.all.begin(), now.all.end());
    }
    if (rp::enabled()) p.between_fixed_ms = rp::cost().fixed, p.between_sized_ms = rp::cost().sized;
    else if (fg::loaded()) p.between_fixed_ms = fg::gpu_ms();  // works on the window's picture
    return p;
}
const char* driver_info() { return R.driverInfo.c_str(); }
const char* gpu_name() { return R.device ? R.props.deviceName : ""; }

// `gpu_lost` in the working directory (the app's files folder, jni_main.cpp): the GPU and the driver
// that lost the device; MainActivity offers another GPU driver at the next start. Old Qualcomm
// drivers (v502 on the Adreno 640/650) hang on this game (issue #25); Turnip doesn't.
void vk_note_device_lost() {
    static std::atomic<bool> noted{false};
    if (noted.exchange(true)) return;
    if (FILE* f = fopen("gpu_lost", "w")) {
        const char* custom = getenv("PAINTSPLASH_GPU_DRIVER_DIR");
        fprintf(f, "%s\n%s\n%s\n", R.device ? R.props.deviceName : "", R.driverInfo.c_str(), custom ? custom : "");
        fclose(f);
    }
    LOG("[vk] device lost (%s, %s): the next start offers another GPU driver", R.device ? R.props.deviceName : "?", R.driverInfo.c_str());
    rec::crumbs_report();
}
bool driver_fallback() { return g_driver_fallback; }

void wait_fence(VkFence f) {
    // (10 s: far beyond any frame's work; Mali's own job timeout, when it fires, reports a lost device)
    VkResult r = vkWaitForFences(R.device, 1, &f, VK_TRUE, 10'000'000'000ull);
    if (r == VK_SUCCESS) return;
    if (r == VK_TIMEOUT) LOG("[vk] GPU hang: a submission didn't finish in 10 s%s", fg::loaded() ? " (frame generation on)" : "");
    vk_note_device_lost();
    fatal("vkWaitForFences failed: VkResult %d (%s)", (int)r, r == VK_TIMEOUT ? "GPU hang" : "device lost");
}

void perf_stats(float out[kPerfStats]) {
    {
        std::lock_guard<std::mutex> lk(g_perf_mu);
        memcpy(out, g_perf, sizeof g_perf);
    }
    resolution_shown(out + 7);  // live, not per second
    out[10] = dynamic_resolution_on() ? dynamic_resolution_min() : 0.0f;
    out[11] = dynamic_resolution_busy();
}

bool picture_wanted() { return g_unshown.load() && g_show_tries.load() > 0; }

void show_page() {
    DrcPage* const page = page_over_game();
    if (!page) return;
    if (gen_on()) fg_wait_present(true);
    if (!present_frame(page)) submit();
}

void show_again() {
    g_show_tries--;
    take_shown_tv();
    if (page_over_game()) g_unshown &= ~kMainWindow;
    if (g_unshown & kMainWindow) {
        const unsigned window = g_first_picture.window();
        g_showing_again = true;
        if (keep_last_picture() || !present()) submit();
        else {
            std::lock_guard<std::mutex> wl(g_window_mutex);
            g_first_picture.presented(frames_submitted(), g_game_drawn, true, window);
        }
        g_showing_again = false;
    }
    if (g_unshown & kDrcWindow) present_drc_window();
}

namespace {
struct StillWindow {
    Image img;
    VkImageView view = VK_NULL_HANDLE;
    VkFramebuffer fb = VK_NULL_HANDLE;
    uint64_t life = 0;
} g_still;

// the work the display's picture is, without a display
void draw_still_window() {
    const std::unique_lock<std::mutex> wl = window_for_drawing();
    if (!g_sc.sc || !g_sc.pass || !g_sc.pipeline) return;
    if (!g_still.fb || g_still.life != g_sc.life) {
        drop_still_window();
        if (!create_image(g_still.img, VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D, g_sc.format, g_sc.extent.width, g_sc.extent.height, 1, 1, 1, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, false, false, false)) return;
        g_still.view = make_view(g_still.img, VK_IMAGE_VIEW_TYPE_2D, 0, 1, {}, VK_IMAGE_ASPECT_COLOR_BIT);
        VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        fi.renderPass = g_sc.pass;
        fi.attachmentCount = 1;
        fi.pAttachments = &g_still.view;
        fi.width = g_sc.extent.width;
        fi.height = g_sc.extent.height;
        fi.layers = 1;
        VK_CHECK(vkCreateFramebuffer(R.device, &fi, nullptr, &g_still.fb));
        g_still.life = g_sc.life;
    }
    if (R.tv.img.image) prepare(R.tv.img, Use::SAMPLED);
    if (R.drc.img.image) prepare(R.drc.img, Use::SAMPLED);
    Screen& tv = g_tv_rect.w >= 0 ? enlarged(R.tv, g_tv_rect, g_sc.extent, tv_fit_mode(), hdr::live(), kTvPlace) : R.tv;
    Screen& pad = g_drc_visible ? enlarged(R.drc, g_drc_rect, g_sc.extent, only_picture_mode(), hdr::live(), kPadPlace) : R.drc;
    end_pass();
    VkCommandBuffer cmd = command_buffer();
    VkClearValue clear{};
    VkRenderPassBeginInfo bi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    bi.renderPass = g_sc.pass;
    bi.framebuffer = g_still.fb;
    bi.renderArea = {{0, 0}, g_sc.extent};
    bi.clearValueCount = 1;
    bi.pClearValues = &clear;
    vkCmdBeginRenderPass(cmd, &bi, VK_SUBPASS_CONTENTS_INLINE);
    const VkViewport vp{0, 0, (float)g_sc.extent.width, (float)g_sc.extent.height, 0, 1};
    vkCmdSetViewport(cmd, 0, 1, &vp);
    vkCmdSetScissor(cmd, 0, 1, &bi.renderArea);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, g_sc.pipeline);
    if (g_tv_rect.w >= 0) draw_screen(cmd, tv, g_tv_rect, g_sc.extent, tv_fit_mode(), 0, false, {}, 0, false, g_sc.pipeline, g_sc.pipelineFast);
    if (g_drc_visible) draw_screen(cmd, pad, g_drc_rect, g_sc.extent, only_picture_mode(), 0, false, {}, 0, false, g_sc.pipeline, g_sc.pipelineFast);
    vkCmdEndRenderPass(cmd);
}
}  // namespace

void drop_still_window() {
    if (g_still.fb || g_still.view)
        on_complete([fb = g_still.fb, view = g_still.view] {
            vkDestroyFramebuffer(R.device, fb, nullptr);
            vkDestroyImageView(R.device, view, nullptr);
        });
    if (g_still.img.image) retire_image(g_still.img);
    g_still = {};
}

// swap() for a picture of still_picture.h: nothing is shown or counted, the game's flips do not see it
void close_still_picture() {
    static uint64_t before = 0;
    end_pass();
    R.frame++;
    take_shown_tv();
    draw_still_window();
    const uint64_t id = submit();
    if (rec::enabled()) {
        // as in play, the next picture is recorded while the graphics chip draws this one
        const uint64_t done = std::exchange(before, id);
        std::unique_lock<std::mutex> lk(g_record_mutex);
        g_record_cv.wait(lk, [done] { return g_record_finished_id >= done; });
    } else {
        wait_idle();
    }
    latch_resolution_scale();
    evict_unused_textures(false);
    trim_upload_chunks();
    descriptor_cache_trim();
    R.picture++;
}

void leave() {
    const bool low = low_memory();
#ifndef __ANDROID__
    if (!low) return;
#endif
    auto held = [] {
        VmaTotalStatistics st;
        vmaCalculateStatistics(R.vma, &st);
        return st.total.statistics.blockBytes >> 20;
    };
    const auto before = held();
    const auto t0 = std::chrono::steady_clock::now();
    if (low) {
        if (rp::enabled()) {
            drop_composed();
            rp::destroy();
        }
        command_buffer();
        give_back_made_again();
        give_back_redrawn();
    }
    wait_idle();
    give_back_kept_buffers();
    if (low || !g_chunk_free.empty()) drop_descriptor_sets_now();
    for (Chunk* c : g_chunk_free) {
        vmaDestroyBuffer(R.vma, c->buf, c->alloc);
        delete c;
    }
    g_chunk_free.clear();
    platform::trim_heap();
    LOG("[gfx] left the front: %llu of %llu MB of graphics memory given back in %.0f ms", (unsigned long long)(before - held()),
        (unsigned long long)before, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
}

void come_back() { make_redrawn(); }

void swap() {
    cache_warm_step();
    perf_frame();
    platform::perf_hint_frame();
    latch_resolution_scale();
    apply_frame_generation();
    static bool sync_gpu = getenv("PAINTSPLASH_SYNC_GPU") != nullptr;
    if (sync_gpu) wait_idle();
    end_pass();
    if (log_this_frame()) LOG("[frame] end %llu", (unsigned long long)R.frame);
    R.frame++;
    // an installed GPU driver ran the game for a few seconds: its start marker goes (MainActivity
    // switches back to the system driver if it finds one); not if the system driver runs instead
    if (R.frame == 120 && !g_driver_fallback)
        if (const char* probe = getenv("PAINTSPLASH_GPU_DRIVER_PROBE"); probe && *probe) remove(probe);
    static std::string pendingCapture;
    if (!pendingCapture.empty() || g_dump_frames.count(R.frame) || tv_dump_pending()) take_pending_tv(true);
    if (g_dump_frames.count(R.frame)) dump_tv(R.frame);
    service_tv_dumps();
    if (!pendingCapture.empty()) {
        dump_texture(R.tv.img, (pendingCapture + "/tv.png").c_str(), true, R.tv.srgb);
        if (R.drc.img.image) dump_texture(R.drc.img, (pendingCapture + "/gamepad.png").c_str(), true, R.drc.srgb);
        LOG("[gfx] capture written to %s", pendingCapture.c_str());
        pendingCapture.clear();
    }
    if (const char* dir = capture_begin_frame()) pendingCapture = dir;
    take_shown_tv();
    present_drc_window();
    static uint64_t leftOut = 0;
    const bool whole = g_draws_left_out == leftOut;
    leftOut = g_draws_left_out;
    const unsigned window = g_first_picture.window();
    if (page_over_game() || keep_last_picture() || !present()) submit();
    else {
        const std::unique_lock<std::mutex> wl = window_for_drawing();
        g_first_picture.presented(frames_submitted() + 1, g_game_drawn, whole, window);
    }
    signal_frame_end();
    {
        const std::unique_lock<std::mutex> wl = window_for_drawing();
        const DrcPage* const page = g_drc_page.load(std::memory_order_acquire);
        g_pad_left_out = (g_drc_hidden.load(std::memory_order_relaxed) || (page && page->stays())) && !g_drc_visible && !g_off_tv_drawn && g_pad_from != g_tv_from &&
                         !g_cut.load(std::memory_order_relaxed) && !g_drc_entry.load(std::memory_order_relaxed) && pendingCapture.empty();
    }
    count_frame(g_frames_submitted);
    prof_frame();
    static bool detailed = false;
    static uint64_t reported = 0;
    if (!platform::detailed_log()) detailed = false;
    else if (!detailed || R.frame % 300 == 1) {
        const double frames = (double)std::max<uint64_t>(R.frame - reported, 1);
        detailed = true;
        reported = R.frame;
        LOG("[gfx] frame %llu, %llu draws so far", (unsigned long long)R.frame, (unsigned long long)R.drawCount);
        if (uint64_t shown = g_extra_shown.exchange(0), skipped = g_extra_skipped.exchange(0); shown || skipped)
            LOG("[gfx] extra windows, last %.0f frames: %llu pictures, %llu skipped (no free image); waiting %.2f ms/frame, handing over %.2f ms/frame",
                frames, (unsigned long long)shown, (unsigned long long)skipped, g_extra_acquire_ns.exchange(0) / frames / 1e6,
                g_extra_present_ns.exchange(0) / frames / 1e6);
        else g_extra_acquire_ns = g_extra_present_ns = 0;
        uint64_t ns = g_record_cpu_ns.exchange(0), bytes = g_record_stream_bytes.exchange(0), streams = g_record_streams.exchange(0);
        if (streams)
            LOG("[gfx] last %.0f frames: GX2 record %.1f ms/frame, stream %.1f KiB/frame, %.1f submits/frame", frames,
                ns / frames / 1e6, bytes / frames / 1024.0, streams / frames);
        report_stats(frames);
        frame_log::report(frames);
    }
    // keep the driver's compiled pipelines across launches (the app can be killed at any time)
    static size_t savedPipelines = 0;
    if (R.frame % 1800 == 0) {  // once a minute at 30 fps: the trend shows in the log a crash log carries
        char pn[200];
        platform::process_numbers(pn, sizeof pn);
        LOG("[proc] %s", pn);
        // the renderer's images (textures, render targets): they're kept for the whole session
        size_t n = 0, bytes = 0, targets = 0;
        for (auto& [addr, surf] : R.surfaces) {
            n++;
            if (surf->gpuWritten) targets++;
            if (surf->img.alloc) {
                VmaAllocationInfo ai{};
                vmaGetAllocationInfo(R.vma, surf->img.alloc, &ai);
                bytes += ai.size;
            }
        }
        VmaTotalStatistics vs{};
        vmaCalculateStatistics(R.vma, &vs);
        LOG("[gfx] memory: %zu surfaces (%zu rendered to), %.0f MB in their images; all Vulkan memory %.0f MB in %u blocks",
            n, targets, bytes / 1048576.0, vs.total.statistics.blockBytes / 1048576.0, vs.total.statistics.blockCount);
    }
    static uint64_t savedMs = 0;
    if (R.frame % 1800 == 0 || (R.frame % 300 == 0 && compile_ms() > savedMs + 2000)) {
        savedMs = compile_ms();
        if (spirv_cache_pending()) spirv_cache_request_save();
        if (pipelines_created() != savedPipelines) pipeline_saver().request();
        savedPipelines = pipelines_created();
    }
    evict_unused_textures(false);
    follow_controller();
    looks::next_frame();
    trim_upload_chunks();
    descriptor_cache_trim();
    R.picture++;
}

extern uint64_t g_stat_invalidates, g_stat_invalidated_surfaces;

// CPU-side surfaces sorted by address, for invalidate (the game sends ~200 a frame; going through
// every surface each time cost the render thread several percent). Rebuilt when surfaces are added
// or their data size changes (surfaces_changed).
static std::vector<std::pair<uint32_t, Surface*>> g_inval_index;
static uint32_t g_inval_maxlen = 0;
static bool g_inval_dirty = true;
void surfaces_changed() { g_inval_dirty = true; }
static uint32_t surface_extent(const Surface* s) { return std::max<uint32_t>(s->dataSize, s->pitch * s->height * 4); }

uint64_t g_inval_gen = 1;

void invalidate(uint32_t flags, uint32_t addr, uint32_t size) {
    g_stat_invalidates++;
    static int logged = 0;
    static const bool logInval = getenv("PAINTSPLASH_LOG_INVALIDATE") != nullptr;
    if (logInval && (flags & 0x2) && logged++ < 400)
        LOG("[inval] frame %llu flags %X addr %08X size %X", (unsigned long long)R.frame, flags, addr, size);
    // GX2_INVALIDATE_MODE_TEXTURE (0x2): the CPU wrote texture data; force a full check of surfaces in
    // range on next use. Uniform/attribute/shader invalidations need nothing here (data is copied per draw).
    if (!(flags & 0x2)) return;
    // "invalidate everything" (sent several times per frame) carries no information about CPU writes;
    // changed textures are still caught by the per-frame sparse check and the periodic full check
    if (size >= 0x10000000) return;
    if (g_inval_dirty) {
        g_inval_dirty = false;
        g_inval_index.clear();
        g_inval_maxlen = 0;
        for (auto& [a, s] : R.surfaces)
            if (!(a >= 0xF4000000 && a < 0xF6000000)) {  // MEM1: render targets, not CPU uploads
                g_inval_index.push_back({a, s.get()});
                g_inval_maxlen = std::max(g_inval_maxlen, surface_extent(s.get()));
            }
        std::sort(g_inval_index.begin(), g_inval_index.end(),
                  [](const std::pair<uint32_t, Surface*>& x, const std::pair<uint32_t, Surface*>& y) { return x.first < y.first; });
    }
    // surfaces starting in [addr - longest, addr + size) can overlap
    uint32_t from = addr > g_inval_maxlen ? addr - g_inval_maxlen : 0;
    auto it = std::lower_bound(g_inval_index.begin(), g_inval_index.end(), from,
                               [](const std::pair<uint32_t, Surface*>& e, uint32_t v) { return e.first < v; });
    for (; it != g_inval_index.end() && it->first < addr + size; ++it) {
        Surface* s = it->second;
        if (!s->gpuWritten && addr < it->first + surface_extent(s)) {
            s->lastCheckedFrame = ~0ull;
            s->dirty = true;
            g_stat_invalidated_surfaces++;
            g_inval_gen++;
            next_write_seq();  // draws must check their textures again (draw's fast path)
        }
    }
}

}  // namespace gfx
