#include <atomic>
#include <cstdio>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

#include "../gx2/gx2.h"
#include "release.h"
#include "runtime.h"
#include "title_picture.h"
#include "vk.h"

namespace gfx {
namespace {
using namespace title_picture;
std::mutex g_mutex;
std::shared_ptr<Picture> g_picture;
std::atomic<bool> g_busy{false};
std::atomic<bool> g_tried{false};
bool g_missed = false, g_whole = false, g_still = false;
Image g_held;
Shape g_shape;
Reveal g_reveal;

std::string path() { return config::cache_dir + "/title.bin"; }

uint32_t texel(VkFormat f) {
    switch (f) {
    case VK_FORMAT_R8G8B8A8_UNORM: case VK_FORMAT_R8G8B8A8_SRGB: case VK_FORMAT_A2B10G10R10_UNORM_PACK32:
    case VK_FORMAT_B10G11R11_UFLOAT_PACK32: return 4;
    case VK_FORMAT_R16G16B16A16_SFLOAT: return 8;
    default: return 0;
    }
}

VkBufferImageCopy whole(const Image& img, VkDeviceSize offset) {
    VkBufferImageCopy c{};
    c.bufferOffset = offset;
    c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    c.imageExtent = {img.width, img.height, 1};
    return c;
}

void drop() {
    if (g_held.image) retire_image(std::exchange(g_held, Image{}));
    std::lock_guard<std::mutex> lk(g_mutex);
    g_picture.reset();
    g_tried = false;
}

void hold(const Picture& p) {
    const VkFormat f = (VkFormat)p.shape.format;
    if (!texel(f) || p.pixels.size() != (size_t)p.shape.width * p.shape.height * texel(f)) return;
    if (!create_image(g_held, VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D, f, p.shape.width, p.shape.height, 1, 1, 1,
                      VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, false, false, false))
        return;
    g_shape = p.shape;
    const Upload u = upload(p.pixels.data(), p.pixels.size());
    prepare(g_held, Use::COPY_DST);
    const VkBufferImageCopy c = whole(g_held, u.offset);
    vkCmdCopyBufferToImage(command_buffer(), u.buf, g_held.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
}

bool put(Surface* s, const Shape& shape) {
    if (!g_held.image) {
        std::shared_ptr<Picture> p;
        {
            std::lock_guard<std::mutex> lk(g_mutex);
            p = std::exchange(g_picture, nullptr);
        }
        if (p && p->shape == shape) hold(*p);
        else if (!p) title_picture_load();
    }
    if (!g_held.image || !(g_shape == shape)) return false;
    prepare(g_held, Use::COPY_SRC);
    prepare(s->img, Use::COPY_DST);
    VkImageCopy c{};
    c.srcSubresource = c.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    c.extent = {shape.width, shape.height, 1};
    vkCmdCopyImage(command_buffer(), g_held.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, s->img.image,
                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
    mark_gpu_written(s);
    return true;
}

void keep(Surface* s, const Shape& shape) {
    const VkDeviceSize size = (VkDeviceSize)shape.width * shape.height * texel(s->img.format);
    if (!size || g_busy.exchange(true)) return;
    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bi.size = size;
    bi.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    VmaAllocationCreateInfo ai{};
    ai.usage = VMA_MEMORY_USAGE_AUTO;
    ai.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
    VkBuffer buf;
    VmaAllocation alloc;
    VmaAllocationInfo info{};
    if (vmaCreateBuffer(R.vma, &bi, &ai, &buf, &alloc, &info) != VK_SUCCESS) {
        g_busy = false;
        return;
    }
    prepare(s->img, Use::COPY_SRC);
    const VkBufferImageCopy c = whole(s->img, 0);
    vkCmdCopyImageToBuffer(command_buffer(), s->img.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buf, 1, &c);
    on_complete([=] {
        vmaInvalidateAllocation(R.vma, alloc, 0, VK_WHOLE_SIZE);
        auto p = std::make_shared<Picture>();
        p->shape = shape;
        p->pixels.assign((const uint8_t*)info.pMappedData, (const uint8_t*)info.pMappedData + size);
        vmaDestroyBuffer(R.vma, buf, alloc);
        std::thread([p] {
            const std::vector<uint8_t> out = pack(*p);
            const std::string part = path() + ".part";
            if (FILE* f = out.empty() ? nullptr : fopen(part.c_str(), "wb")) {
                const bool ok = fwrite(out.data(), 1, out.size(), f) == out.size();
                if ((fclose(f) == 0 && ok ? rename(part.c_str(), path().c_str()) : -1) != 0) remove(part.c_str());
            }
            g_busy = false;
        }).detach();
    });
}
}

void title_picture_load() {
    if (g_tried || g_busy.exchange(true)) return;
    g_tried = true;
    std::thread([] {
        std::vector<uint8_t> file;
        if (FILE* f = fopen(path().c_str(), "rb")) {
            uint8_t part[65536];
            for (size_t n; (n = fread(part, 1, sizeof part, f)) > 0;) file.insert(file.end(), part, part + n);
            fclose(f);
        }
        auto p = std::make_shared<Picture>();
        if (unpack(file, *p)) {
            std::lock_guard<std::mutex> lk(g_mutex);
            g_picture = p;
        }
        g_busy = false;
    }).detach();
}

void title_picture(uint32_t colorBuffer, uint32_t kind, const float view[3]) {
    Surface* s = surface_from_color_buffer(colorBuffer);
    g_whole = g_still = false;
    if (!s || !s->img.image) return;
    Shape shape;
    shape.game = (uint32_t)release::id();
    shape.format = (uint32_t)s->img.format;
    shape.width = s->img.width;
    shape.height = s->img.height;
    memcpy(shape.view, view, sizeof shape.view);
    if (kind == kOpening) {
        g_whole = g_still = put(s, shape);
        g_missed = !g_still;
        return;
    }
    g_whole = true;
    if (kind == kFirst && g_missed) keep(s, shape);
    g_missed = false;
    drop();
}

void title_show() { drc_fill_next(g_reveal.step(g_whole, g_still, R.frame)); }
}
