#pragma once

// Temporal anti-aliasing resolve (HANDBOOK A-084): blends this frame's HDR image with the previous
// resolved image (the history), reprojected by camera motion — or, on dynamic objects, by their own motion from the
// motion-vector pass (motion_vectors.hpp, HANDBOOK A-086), which also rejects history an object uncovered —
// and clipped to the current frame's 3×3 neighbourhood so what remains doesn't ghost. With a sub-pixel jittered
// projection (apply_temporal_jitter() in
// camera.hpp) the blend accumulates several sample positions per pixel: edges and sub-pixel detail resolve instead of
// crawling. Shared by the renderer (Renderer::end_frame()) and the self tests, so tests exercise the production
// recording path (taa_resolve.frag).

#include "kiln/render/gpu_memory.hpp"
#include "kiln/render/pipeline.hpp"
#include "kiln/render/scene_color.hpp"
#include "kiln/render/vulkan.hpp"

#include <cstdint>
#include <expected>
#include <string>

namespace kiln {

class GpuContext;

// Image usage the resolve needs: on each history image, and on the depth target in addition to rendering into it.
inline constexpr VkImageUsageFlags kTemporalHistoryUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                                                           VK_IMAGE_USAGE_SAMPLED_BIT |
                                                           VK_IMAGE_USAGE_TRANSFER_SRC_BIT; // particles go on a copy
inline constexpr VkImageUsageFlags kTemporalDepthUsage = VK_IMAGE_USAGE_SAMPLED_BIT;

inline constexpr std::uint32_t kMaxTemporalSamples = 16;

// The history's share of each resolved pixel for an accumulation of `samples` frames: 1 - 1/samples (0 at 1: off).
[[nodiscard]] constexpr float temporal_history_weight(std::uint32_t samples) noexcept
{
    return samples <= 1 ? 0.0f : 1.0f - (1.0f / static_cast<float>(samples));
}

struct TemporalResolve {
    // Bindings 0-4: current color, current depth, history, this frame's and the previous frame's motion vectors
    // (combined image samplers).
    DescriptorSetLayout inputs;
    GraphicsPipeline pipeline;  // created for one color format (the history images')
    SceneSamplers samplers;     // color: bilinear, clamped (the history); depth: unfiltered (texelFetch inputs)

    [[nodiscard]] static std::expected<TemporalResolve, std::string> create(const GpuContext& gpu, PipelineCache& cache,
                                                                            VkFormat format);
};

// Records the resolve outside a rendering pass, right after the scene pass ended:
//   `color` (COLOR_ATTACHMENT_OPTIMAL, the scene's writes) → SHADER_READ_ONLY_OPTIMAL;
//   `depth` (DEPTH_ATTACHMENT_OPTIMAL, the scene's writes) → DEPTH_STENCIL_READ_ONLY_OPTIMAL;
//   `history` stays SHADER_READ_ONLY_OPTIMAL (written by an earlier resolve, made visible to fragment reads);
//   `output` (contents discarded; earlier fragment reads of it are waited for) → COLOR_ATTACHMENT_OPTIMAL, written.
// The caller makes `output` readable afterwards (the tonemap's barrier). All four have the same extent. `frame_data`
// is the frame's FrameData address (its inverse_view_projection and previous_view_projection reproject the
// history). `history_weight` is temporal_history_weight(); 0 means the history is invalid (first frame, a reset):
// `output` is then exactly `color` and `history` is not read (pass `color` itself, already readable).
// `motion` and `previous_motion` (SHADER_READ_ONLY_OPTIMAL, motion_vectors.hpp) are this frame's and the previous
// frame's motion vectors, or null when that frame drew none (record_motion_vectors() returned false or wasn't
// called): with both null the resolve reprojects by camera motion only. An image is never read through a stale
// flag: a null one isn't read at all.
void record_temporal_resolve(VkCommandBuffer cmd, const TemporalResolve& resolve, const Image& color,
                             const Image& depth, const Image& history, const Image& output,
                             VkDeviceAddress frame_data, float history_weight, const Image* motion = nullptr,
                             const Image* previous_motion = nullptr) noexcept;

} // namespace kiln
