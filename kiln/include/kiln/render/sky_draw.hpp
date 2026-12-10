#pragma once

// Skybox drawing (sky.frag), shared by Renderer::draw_sky() and the self tests so tests exercise the production
// recording path: the environment cube along each pixel's view direction plus the analytic sun disk, as a
// fullscreen triangle without depth test or write.

#include "kiln/render/pipeline.hpp"
#include "kiln/render/vulkan.hpp"

#include <expected>
#include <string>
#include <string_view>

namespace kiln {

class Environment;
class GpuContext;

struct SkyPipeline {
    DescriptorSetLayout inputs; // binding 0: the environment cube (combined image sampler), pushed per draw
    GraphicsPipeline pipeline;
};

// `depth_format` may be VK_FORMAT_UNDEFINED for passes without a depth attachment.
[[nodiscard]] std::expected<SkyPipeline, std::string> create_sky_pipeline(const GpuContext& gpu, PipelineCache& cache,
                                                                          VkFormat color_format,
                                                                          VkFormat depth_format,
                                                                          std::string_view debug_name);

// Records the sky inside an active rendering pass: binds the pipeline, pushes the environment cube and
// `frame_data` (the FrameData address), and draws the fullscreen triangle. The cube must be in
// SHADER_READ_ONLY_OPTIMAL layout.
void record_sky(VkCommandBuffer cmd, const SkyPipeline& sky, const Environment& environment,
                VkDeviceAddress frame_data) noexcept;

} // namespace kiln
