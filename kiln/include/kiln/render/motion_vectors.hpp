#pragma once

// Object motion vectors for temporal anti-aliasing (PLAN 10.2k slice 3): after the scene pass, the *dynamic* draws
// (MeshDraw::dynamic: the ones the game moves) are drawn again into a screen-size motion image, so the resolve
// reprojects their pixels by their own motion instead of by camera motion alone (which fetches what was behind a
// moving object). Everything else keeps the camera reprojection. Shared by the renderer
// (Renderer::draw_motion_vectors()) and the self tests, so tests exercise the production recording (motion.vert,
// motion.frag).
//
// Each texel of the motion image (kMotionVectorFormat):
//   rg: this pixel's position minus where the surface point was in the previous frame, in pixels (the previous
//       position projected with FrameData::previous_view_projection, which carries this frame's jitter);
//   b:  the object's *own* motion in pixels (rg minus the motion the camera alone gives that point: 0 for a still
//       object under any camera motion), or kMotionInvalid (its previous position wasn't drawn: behind or nearer
//       than the previous camera; the resolve rejects its history);
//   a:  the object's identity, motion_identity(renderer_index), >= 1; 0 where cleared: no dynamic object here
//       (the whole texel is cleared to 0, the value GPUs fast-clear without losing compression).
// The scene depth is attached with test GREATER_OR_EQUAL and write: only the visible part of each dynamic object is
// written, and where two overlap the nearer one wins (the glass marble writes no depth in the scene pass, so this
// pass writes it; only the resolve reads the depth afterwards, and for these pixels it uses the motion instead).

#include "kiln/render/gpu_memory.hpp"
#include "kiln/render/mesh.hpp"
#include "kiln/render/mesh_draw.hpp"
#include "kiln/render/pipeline.hpp"
#include "kiln/render/vulkan.hpp"

#include <cstdint>
#include <expected>
#include <span>
#include <string>

namespace kiln {

class GpuContext;

inline constexpr VkFormat kMotionVectorFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
inline constexpr VkImageUsageFlags kMotionVectorUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                                                        VK_IMAGE_USAGE_SAMPLED_BIT;
// Depth usage the pass needs: none beyond the scene's attachment (it loads, tests and stores the scene depth).

// The b-channel sentinel for an invalid previous projection (motion.frag and taa_resolve.frag use the same value).
inline constexpr float kMotionInvalid = -2.0f;

// The identity written to the alpha channel for a draw of mesh renderer `renderer_index`: 1..2047, exact in FP16.
// Renderers 2047 apart share one (levels have a few hundred); a shared identity only makes the resolve's
// revealed-object test miss that pair.
[[nodiscard]] constexpr std::uint32_t motion_identity(std::uint32_t renderer_index) noexcept
{
    return (renderer_index % 2047u) + 1u;
}

struct MotionVectorPipelines {
    GraphicsPipeline normal;   // counter-clockwise front faces, back faces culled (as the lit pipelines)
    GraphicsPipeline mirrored; // clockwise front faces, for negative-determinant models

    [[nodiscard]] static std::expected<MotionVectorPipelines, std::string> create(const GpuContext& gpu,
                                                                                  PipelineCache& cache,
                                                                                  VkFormat depth_format);
};

// True when `draws` holds a dynamic draw the pass would record (non-singular model).
[[nodiscard]] bool has_dynamic_draws(std::span<const MeshDraw> draws) noexcept;

// Records the pass outside a rendering pass, right after the scene pass ended, when has_dynamic_draws(): `motion`
// (contents discarded; earlier fragment reads of it are waited for) is cleared to 0 (no object) and every
// dynamic draw is drawn into it, depth-tested against and writing `depth` (DEPTH_ATTACHMENT_OPTIMAL, the scene's
// writes; it stays in that layout). Afterwards `motion` is SHADER_READ_ONLY_OPTIMAL, visible to fragment reads.
// Both have the same extent. `frame_data` is the frame's FrameData address. Records nothing and returns false
// without dynamic draws.
bool record_motion_vectors(VkCommandBuffer cmd, const MotionVectorPipelines& pipelines, const MeshPool& pool,
                           const Image& motion, const Image& depth, VkDeviceAddress frame_data,
                           std::span<const MeshDraw> draws) noexcept;

} // namespace kiln
