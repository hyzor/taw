#pragma once

// Scene color and depth copies for reflections and refraction (HANDBOOK A-043, A-062): after the opaque draws, the
// HDR color and depth targets are copied into second images, so reflective materials (metal) can sample what
// surrounds them and transparent materials (glass) what lies behind them, while drawing into the targets. The depth
// is copied rather than sampled in place: reflective draws write the depth attachment, and sampling it in the same
// pass would be a feedback loop. Shared by the renderer (Renderer::capture_scene_color()) and the self tests.

#include "kiln/render/gpu_memory.hpp"
#include "kiln/render/mesh_draw.hpp"
#include "kiln/render/pipeline.hpp"
#include "kiln/render/vulkan.hpp"

#include <expected>
#include <string>

namespace kiln {

class GpuContext;

// Image usage the capture needs on each target, in addition to rendering into it.
inline constexpr VkImageUsageFlags kSceneColorTargetUsage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT; // the HDR color target
inline constexpr VkImageUsageFlags kSceneDepthTargetUsage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT; // the depth target
inline constexpr VkImageUsageFlags kSceneColorCopyUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
inline constexpr VkImageUsageFlags kSceneDepthCopyUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;

// Samplers for SceneInputs: bilinear, clamped color (refracted rays land between texels) and an unfiltered one for
// depth (read with texelFetch; depth formats needn't support linear filtering).
struct SceneSamplers {
    Sampler color;
    Sampler depth;

    [[nodiscard]] static std::expected<SceneSamplers, std::string> create(const GpuContext& gpu);

    // SceneInputs for captures into `color_copy` and `depth_copy`.
    [[nodiscard]] SceneInputs inputs(const Image& color_copy, const Image& depth_copy) const noexcept
    {
        return {.color = color_copy.view(), .color_sampler = color.handle(), .depth = depth_copy.view(),
                .depth_sampler = depth.handle()};
    }
};

// Inside a rendering pass begun on `color` (COLOR_ATTACHMENT_OPTIMAL, stored) and `depth` (DEPTH_ATTACHMENT_OPTIMAL,
// stored): ends the pass, copies `color` into `color_copy` and `depth` into `depth_copy` (same extents and formats;
// their previous contents may still be sampled by an earlier reflective or transparent pass, which the copies wait
// for), and resumes rendering with color and depth loaded, depth writable again for the reflective pass, viewport
// and scissor covering the target. Afterwards both copies are in SHADER_READ_ONLY_OPTIMAL.
void record_scene_color_capture(VkCommandBuffer cmd, const Image& color, const Image& depth, const Image& color_copy,
                                const Image& depth_copy) noexcept;

} // namespace kiln
