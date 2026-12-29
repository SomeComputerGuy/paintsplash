#pragma once

#include <volk.h>

#include <cstddef>
#include <cstdint>
#include <cstdlib>

namespace gfx::rec {

struct ByteBuf {
    uint8_t* ptr = nullptr;
    size_t len = 0;
    size_t cap = 0;

    ByteBuf() = default;
    ~ByteBuf() { std::free(ptr); }
    ByteBuf(const ByteBuf&) = delete;
    ByteBuf& operator=(const ByteBuf&) = delete;
    ByteBuf(ByteBuf&& o) noexcept : ptr(o.ptr), len(o.len), cap(o.cap) { o.ptr = nullptr; o.len = o.cap = 0; }
    ByteBuf& operator=(ByteBuf&& o) noexcept {
        if (this != &o) {
            std::free(ptr);
            ptr = o.ptr; len = o.len; cap = o.cap;
            o.ptr = nullptr; o.len = o.cap = 0;
        }
        return *this;
    }
    uint8_t* data() { return ptr; }
    const uint8_t* data() const { return ptr; }
    size_t size() const { return len; }
    size_t capacity() const { return cap; }
    void clear() { len = 0; }
    void reserve(size_t want) {
        if (want <= cap) return;
        size_t nc = cap ? cap : 256 * 1024;
        while (nc < want) nc *= 2;
        uint8_t* np = (uint8_t*)std::realloc(ptr, nc);
        if (!np) std::abort();
        ptr = np;
        cap = nc;
    }
    void resize_uninit(size_t n) {
        if (n > cap) reserve(n);
        len = n;
    }
};

struct Stream {
    ByteBuf data;
};

bool enabled();
VkCommandBuffer virtual_command_buffer();
size_t next_command();
size_t last_copy();
void drop_copy(size_t begin);
void replace_render_pass(size_t begin, VkRenderPass pass);
void begin();
Stream finish();
void recycle(Stream&& stream);
void replay(const Stream& stream, VkCommandBuffer cmd);

void CmdBeginRenderPass(VkCommandBuffer, const VkRenderPassBeginInfo*, VkSubpassContents);
void CmdEndRenderPass(VkCommandBuffer);
void CmdBindPipeline(VkCommandBuffer, VkPipelineBindPoint, VkPipeline);
void bind_unfinished_pipeline(VkPipeline (*finish)(void*), void* what);
void CmdBindDescriptorSets(VkCommandBuffer, VkPipelineBindPoint, VkPipelineLayout, uint32_t, uint32_t,
                           const VkDescriptorSet*, uint32_t, const uint32_t*);
void CmdBindVertexBuffers(VkCommandBuffer, uint32_t, uint32_t, const VkBuffer*, const VkDeviceSize*);
void CmdBindIndexBuffer(VkCommandBuffer, VkBuffer, VkDeviceSize, VkIndexType);
void CmdSetViewport(VkCommandBuffer, uint32_t, uint32_t, const VkViewport*);
void CmdSetScissor(VkCommandBuffer, uint32_t, uint32_t, const VkRect2D*);
void CmdSetBlendConstants(VkCommandBuffer, const float[4]);
void CmdSetDepthBias(VkCommandBuffer, float, float, float);
void CmdSetLineWidth(VkCommandBuffer, float);
void CmdSetStencilCompareMask(VkCommandBuffer, VkStencilFaceFlags, uint32_t);
void CmdSetStencilReference(VkCommandBuffer, VkStencilFaceFlags, uint32_t);
void CmdSetStencilWriteMask(VkCommandBuffer, VkStencilFaceFlags, uint32_t);
void CmdPushConstants(VkCommandBuffer, VkPipelineLayout, VkShaderStageFlags, uint32_t, uint32_t, const void*);
void CmdDraw(VkCommandBuffer, uint32_t, uint32_t, uint32_t, uint32_t);
void CmdDrawIndexed(VkCommandBuffer, uint32_t, uint32_t, uint32_t, int32_t, uint32_t);
void CmdDrawIndexedCoalesce(VkCommandBuffer, uint32_t, uint32_t, uint32_t, int32_t, uint32_t, bool canMerge);
void CmdDispatch(VkCommandBuffer, uint32_t, uint32_t, uint32_t);
void CmdDispatchIndirect(VkCommandBuffer, VkBuffer, VkDeviceSize);
void CmdPipelineBarrier(VkCommandBuffer, VkPipelineStageFlags, VkPipelineStageFlags, VkDependencyFlags,
                        uint32_t, const VkMemoryBarrier*, uint32_t, const VkBufferMemoryBarrier*,
                        uint32_t, const VkImageMemoryBarrier*);
void CmdCopyImage(VkCommandBuffer, VkImage, VkImageLayout, VkImage, VkImageLayout, uint32_t, const VkImageCopy*);
void CmdCopyImage2(VkCommandBuffer, const VkCopyImageInfo2*);
void CmdBlitImage(VkCommandBuffer, VkImage, VkImageLayout, VkImage, VkImageLayout, uint32_t, const VkImageBlit*, VkFilter);
void CmdCopyBufferToImage(VkCommandBuffer, VkBuffer, VkImage, VkImageLayout, uint32_t, const VkBufferImageCopy*);
void CmdCopyImageToBuffer(VkCommandBuffer, VkImage, VkImageLayout, VkBuffer, uint32_t, const VkBufferImageCopy*);
void CmdClearColorImage(VkCommandBuffer, VkImage, VkImageLayout, const VkClearColorValue*, uint32_t,
                        const VkImageSubresourceRange*);
void CmdClearDepthStencilImage(VkCommandBuffer, VkImage, VkImageLayout, const VkClearDepthStencilValue*, uint32_t,
                               const VkImageSubresourceRange*);
void CmdClearAttachments(VkCommandBuffer, uint32_t, const VkClearAttachment*, uint32_t, const VkClearRect*);
void CmdResetQueryPool(VkCommandBuffer, VkQueryPool, uint32_t, uint32_t);
void CmdWriteTimestamp(VkCommandBuffer, VkPipelineStageFlagBits, VkQueryPool, uint32_t);
void CmdBeginQuery(VkCommandBuffer, VkQueryPool, uint32_t, VkQueryControlFlags);
void CmdEndQuery(VkCommandBuffer, VkQueryPool, uint32_t);

bool crumbs_enabled();
void crumb_pipeline(VkPipeline pipeline, uint64_t vsKey, uint64_t psKey);
void crumbs_submitted();  // record thread, after the stream's vkQueueSubmit
void crumbs_report();

}  // namespace gfx::rec

#ifndef PAINTSPLASH_VK_RECORD_IMPLEMENTATION
#define vkCmdBeginRenderPass gfx::rec::CmdBeginRenderPass
#define vkCmdEndRenderPass gfx::rec::CmdEndRenderPass
#define vkCmdBindPipeline gfx::rec::CmdBindPipeline
#define vkCmdBindDescriptorSets gfx::rec::CmdBindDescriptorSets
#define vkCmdBindVertexBuffers gfx::rec::CmdBindVertexBuffers
#define vkCmdBindIndexBuffer gfx::rec::CmdBindIndexBuffer
#define vkCmdSetViewport gfx::rec::CmdSetViewport
#define vkCmdSetScissor gfx::rec::CmdSetScissor
#define vkCmdSetBlendConstants gfx::rec::CmdSetBlendConstants
#define vkCmdSetDepthBias gfx::rec::CmdSetDepthBias
#define vkCmdSetLineWidth gfx::rec::CmdSetLineWidth
#define vkCmdSetStencilCompareMask gfx::rec::CmdSetStencilCompareMask
#define vkCmdSetStencilReference gfx::rec::CmdSetStencilReference
#define vkCmdSetStencilWriteMask gfx::rec::CmdSetStencilWriteMask
#define vkCmdPushConstants gfx::rec::CmdPushConstants
#define vkCmdDraw gfx::rec::CmdDraw
#define vkCmdDrawIndexed gfx::rec::CmdDrawIndexed
#define vkCmdDispatch gfx::rec::CmdDispatch
#define vkCmdDispatchIndirect gfx::rec::CmdDispatchIndirect
#define vkCmdPipelineBarrier gfx::rec::CmdPipelineBarrier
#define vkCmdCopyImage gfx::rec::CmdCopyImage
#define vkCmdCopyImage2 gfx::rec::CmdCopyImage2
#define vkCmdBlitImage gfx::rec::CmdBlitImage
#define vkCmdCopyBufferToImage gfx::rec::CmdCopyBufferToImage
#define vkCmdCopyImageToBuffer gfx::rec::CmdCopyImageToBuffer
#define vkCmdClearColorImage gfx::rec::CmdClearColorImage
#define vkCmdClearDepthStencilImage gfx::rec::CmdClearDepthStencilImage
#define vkCmdClearAttachments gfx::rec::CmdClearAttachments
#define vkCmdResetQueryPool gfx::rec::CmdResetQueryPool
#define vkCmdWriteTimestamp gfx::rec::CmdWriteTimestamp
#define vkCmdBeginQuery gfx::rec::CmdBeginQuery
#define vkCmdEndQuery gfx::rec::CmdEndQuery
#endif
