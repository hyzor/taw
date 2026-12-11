#pragma once

// Scene color copy for refraction (HANDBOOK A-043): after the opaque draws, the HDR color target is copied into a
// second image, so transparent materials (glass) can sample what lies behind them while drawing into the target.
// The depth target stays bound, read-only, so transparent draws are depth-tested against the opaque scene and can
// sample its depth too. Shared by the renderer (Renderer::capture_scene_color()) and the self tests.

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
inline constexpr VkImageUsageFlags kSceneDepthTargetUsage = VK_IMAGE_USAGE_SAMPLED_BIT;      // the depth target
inline constexpr VkImageUsageFlags kSceneColorCopyUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;

// Samplers for SceneInputs: bilinear, clamped color (refracted rays land between texels) and an unfiltered one for
// depth (read with texelFetch; depth formats needn't support linear filtering).
struct SceneSamplers {
    Sampler color;
    Sampler depth;

    [[nodiscard]] static std::expected<SceneSamplers, std::string> create(const GpuContext& gpu);

    // SceneInputs for a capture into `copy`, reading depth from `depth_target`.
    [[nodiscard]] SceneInputs inputs(const Image& copy, const Image& depth_target) const noexcept
    {
        return {.color = copy.view(), .color_sampler = color.handle(), .depth = depth_target.view(),
                .depth_sampler = depth.handle()};
    }
};

// Inside a rendering pass begun on `color` (COLOR_ATTACHMENT_OPTIMAL, stored) and `depth` (DEPTH_ATTACHMENT_OPTIMAL,
// stored): ends the pass, copies `color` into `copy` (same extent and format; its previous contents may still be
// sampled by an earlier transparent pass, which the copy waits for), and resumes rendering with color loaded and
// depth loaded in DEPTH_READ_ONLY_OPTIMAL (tested, not written), viewport and scissor covering the target.
// Afterwards `copy` is in SHADER_READ_ONLY_OPTIMAL; `depth` stays read-only until its next transition.
void record_scene_color_capture(VkCommandBuffer cmd, const Image& color, const Image& depth,
                                const Image& copy) noexcept;

} // namespace kiln
