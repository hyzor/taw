#pragma once

// Helpers for GPU self tests: a check counter that logs each result, offscreen rendering through the production
// recording paths, and readback to the host. Used by Kiln's self tests (self_test.cpp) and by games testing their own
// shaders with the same pipelines. Test code only: it includes Vulkan and records synchronously (submit and wait).

#include "kiln/core/log.hpp"
#include "kiln/render/gpu_memory.hpp"
#include "kiln/render/scene_color.hpp"
#include "kiln/render/upload.hpp"
#include "kiln/render/vulkan.hpp"

#include <cstddef>
#include <expected>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace kiln::testing {

// Counts failed checks; logs every check as "[pass]" or "[FAIL]".
class Checker {
public:
    void check(bool ok, std::string_view what)
    {
        if (ok) {
            log::info("  [pass] {}", what);
        } else {
            log::error("  [FAIL] {}", what);
            ++failures_;
        }
    }

    template <class T>
    T* expect(std::expected<T, std::string>& result, std::string_view what)
    {
        check(result.has_value(), what);
        if (!result) {
            log::error("         {}", result.error());
            return nullptr;
        }
        return &*result;
    }

    bool expect(const std::expected<void, std::string>& result, std::string_view what)
    {
        check(result.has_value(), what);
        if (!result) {
            log::error("         {}", result.error());
        }
        return result.has_value();
    }

    [[nodiscard]] int failures() const noexcept { return failures_; }

private:
    int failures_ = 0;
};

// One image layout transition (a single-barrier vkCmdPipelineBarrier2).
inline void test_barrier(VkCommandBuffer cmd, VkImage image, VkImageAspectFlags aspect, VkImageLayout from,
                         VkImageLayout to, VkPipelineStageFlags2 src_stage, VkAccessFlags2 src_access,
                         VkPipelineStageFlags2 dst_stage, VkAccessFlags2 dst_access)
{
    const VkImageMemoryBarrier2 image_barrier{
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
        .srcStageMask = src_stage,
        .srcAccessMask = src_access,
        .dstStageMask = dst_stage,
        .dstAccessMask = dst_access,
        .oldLayout = from,
        .newLayout = to,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = image,
        .subresourceRange = {.aspectMask = aspect, .levelCount = 1, .layerCount = 1},
    };
    const VkDependencyInfo dependency{.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                                      .imageMemoryBarrierCount = 1,
                                      .pImageMemoryBarriers = &image_barrier};
    vkCmdPipelineBarrier2(cmd, &dependency);
}

// Records `record(cmd, readback)`, then makes the copy visible to the host, submits, waits and returns the
// readback buffer's contents (empty on failure).
template <class Record>
std::vector<std::byte> read_back(const GpuContext& gpu, Checker& c, VkDeviceSize size, Record&& record)
{
    auto readback = Buffer::create(gpu, {.size = size,
                                         .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                         .memory = MemoryUsage::Readback,
                                         .debug_name = "self-test readback"});
    auto one_shot = OneShotCommands::begin(gpu);
    if (!c.expect(readback, "readback buffer created") || !c.expect(one_shot, "one-shot command buffer begun")) {
        return {};
    }
    std::forward<Record>(record)(one_shot->cmd(), readback->handle());
    const VkMemoryBarrier2 to_host{.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
                                   .srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
                                   .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                   .dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT,
                                   .dstAccessMask = VK_ACCESS_2_HOST_READ_BIT};
    const VkDependencyInfo dependency{.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                                      .memoryBarrierCount = 1,
                                      .pMemoryBarriers = &to_host};
    vkCmdPipelineBarrier2(one_shot->cmd(), &dependency);
    if (!c.expect(one_shot->submit_and_wait(), "readback submitted and finished")) {
        return {};
    }
    if (readback->invalidate() != VK_SUCCESS) {
        c.check(false, "readback buffer invalidate succeeds");
        return {};
    }
    return {readback->mapped().begin(), readback->mapped().end()};
}

namespace detail {

inline void begin_offscreen_rendering(VkCommandBuffer cmd, const Image& output, const Image* depth)
{
    const VkExtent2D extent = output.extent();
    test_barrier(cmd, output.handle(), VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                 VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE,
                 VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    if (depth != nullptr) {
        test_barrier(cmd, depth->handle(), VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                     VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE,
                     VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                     VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
    }
    const VkRenderingAttachmentInfo color_attachment{.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
                                                     .imageView = output.view(),
                                                     .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                                     .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
                                                     .storeOp = VK_ATTACHMENT_STORE_OP_STORE};
    // Stored, as in the renderer: a scene color capture resumes with depth loaded.
    const VkRenderingAttachmentInfo depth_attachment{.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
                                                     .imageView = depth != nullptr ? depth->view() : VK_NULL_HANDLE,
                                                     .imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                                                     .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
                                                     .storeOp = VK_ATTACHMENT_STORE_OP_STORE};
    const VkRenderingInfo rendering{.sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
                                    .renderArea = {.extent = extent},
                                    .layerCount = 1,
                                    .colorAttachmentCount = 1,
                                    .pColorAttachments = &color_attachment,
                                    .pDepthAttachment = depth != nullptr ? &depth_attachment : nullptr};
    vkCmdBeginRendering(cmd, &rendering);
    const VkViewport viewport{.width = static_cast<float>(extent.width),
                              .height = static_cast<float>(extent.height),
                              .maxDepth = 1.0f};
    const VkRect2D scissor{.extent = extent};
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);
}

// Ends rendering and copies `output` (rendered texels) into `dst` for readback (read_back() adds the host barrier).
inline void end_offscreen_rendering(VkCommandBuffer cmd, VkBuffer dst, const Image& output)
{
    vkCmdEndRendering(cmd);
    test_barrier(cmd, output.handle(), VK_IMAGE_ASPECT_COLOR_BIT, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                 VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                 VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
    const VkExtent2D extent = output.extent();
    const VkBufferImageCopy region{
        .imageSubresource = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .layerCount = 1},
        .imageExtent = {.width = extent.width, .height = extent.height, .depth = 1},
    };
    vkCmdCopyImageToBuffer(cmd, output.handle(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst, 1, &region);
}

} // namespace detail

// Renders into `output` (cleared to 0; needs TRANSFER_SRC usage) and, if given, `depth` (cleared to 0, the reverse-Z
// far plane), then copies `output` into `dst` for readback. `draw(cmd)` binds a pipeline and records its draws.
// Mirrors the renderer's scene pass with offscreen targets.
template <class Draw>
void record_offscreen_test(VkCommandBuffer cmd, VkBuffer dst, const Image& output, const Image* depth, Draw&& draw)
{
    detail::begin_offscreen_rendering(cmd, output, depth);
    std::forward<Draw>(draw)(cmd);
    detail::end_offscreen_rendering(cmd, dst, output);
}

// record_offscreen_test() with a scene capture between two groups of draws, as the renderer does for reflective
// and transparent materials: `draw_opaque(cmd)`, then record_scene_color_capture() into `color_copy` and
// `depth_copy` (which need kSceneColorCopyUsage / kSceneDepthCopyUsage, `output` kSceneColorTargetUsage and `depth`
// kSceneDepthTargetUsage), then `draw_after_capture(cmd)`.
template <class DrawOpaque, class DrawAfterCapture>
void record_offscreen_scene_test(VkCommandBuffer cmd, VkBuffer dst, const Image& output, const Image& depth,
                                 const Image& color_copy, const Image& depth_copy, DrawOpaque&& draw_opaque,
                                 DrawAfterCapture&& draw_after_capture)
{
    detail::begin_offscreen_rendering(cmd, output, &depth);
    std::forward<DrawOpaque>(draw_opaque)(cmd);
    record_scene_color_capture(cmd, output, depth, color_copy, depth_copy);
    std::forward<DrawAfterCapture>(draw_after_capture)(cmd);
    detail::end_offscreen_rendering(cmd, dst, output);
}

// The renderer's full sequence with a reflective pass (HANDBOOK A-059): `draw_opaque(cmd)`, a capture,
// `draw_reflective(cmd)` sampling it, a second capture (so transparent materials see the reflective draws), then
// `draw_transparent(cmd)` sampling that.
template <class DrawOpaque, class DrawReflective, class DrawTransparent>
void record_offscreen_reflective_scene_test(VkCommandBuffer cmd, VkBuffer dst, const Image& output,
                                            const Image& depth, const Image& color_copy, const Image& depth_copy,
                                            DrawOpaque&& draw_opaque, DrawReflective&& draw_reflective,
                                            DrawTransparent&& draw_transparent)
{
    detail::begin_offscreen_rendering(cmd, output, &depth);
    std::forward<DrawOpaque>(draw_opaque)(cmd);
    record_scene_color_capture(cmd, output, depth, color_copy, depth_copy);
    std::forward<DrawReflective>(draw_reflective)(cmd);
    record_scene_color_capture(cmd, output, depth, color_copy, depth_copy);
    std::forward<DrawTransparent>(draw_transparent)(cmd);
    detail::end_offscreen_rendering(cmd, dst, output);
}

} // namespace kiln::testing
