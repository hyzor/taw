#pragma once

// Skybox drawing (sky.frag), shared by Renderer::draw_sky() and the self tests so tests exercise the production
// recording path: the analytic visible sky (sky.glsl's gradient, the sun disk and sky_clouds.glsl's cloud sea) along
// each pixel's view direction, as a fullscreen triangle without depth test or write. No textures: the sky needs only
// the frame data.

#include "kiln/render/pipeline.hpp"
#include "kiln/render/vulkan.hpp"

#include <expected>
#include <string>
#include <string_view>

namespace kiln {

class GpuContext;

struct SkyPipeline {
    GraphicsPipeline pipeline; // no descriptor sets: push constants only (the frame data address)
};

// `depth_format` may be VK_FORMAT_UNDEFINED for passes without a depth attachment.
[[nodiscard]] std::expected<SkyPipeline, std::string> create_sky_pipeline(const GpuContext& gpu, PipelineCache& cache,
                                                                          VkFormat color_format,
                                                                          VkFormat depth_format,
                                                                          std::string_view debug_name);

// Records the sky inside an active rendering pass: binds the pipeline, pushes `frame_data` (the FrameData address:
// camera, sun and the time that drives the clouds), and draws the fullscreen triangle.
void record_sky(VkCommandBuffer cmd, const SkyPipeline& sky, VkDeviceAddress frame_data) noexcept;

} // namespace kiln
