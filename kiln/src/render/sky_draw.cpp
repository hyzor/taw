#include "kiln/render/sky_draw.hpp"

#include "kiln/render/environment.hpp"

#include <span>
#include <utility>

namespace kiln {

std::expected<SkyPipeline, std::string> create_sky_pipeline(const GpuContext& gpu, PipelineCache& cache,
                                                            VkFormat color_format, VkFormat depth_format,
                                                            std::string_view debug_name)
{
    auto vertex = ShaderModule::load(gpu, "fullscreen.vert");
    if (!vertex) {
        return std::unexpected(std::move(vertex.error()));
    }
    auto fragment = ShaderModule::load(gpu, "sky.frag");
    if (!fragment) {
        return std::unexpected(std::move(fragment.error()));
    }
    const VkDescriptorSetLayoutBinding cube_binding{
        .binding = 0,
        .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        .descriptorCount = 1,
        .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
    };
    auto inputs = DescriptorSetLayout::create_push(gpu, std::span{&cube_binding, 1}, debug_name);
    if (!inputs) {
        return std::unexpected(std::move(inputs.error()));
    }
    const VkDescriptorSetLayout set_layout = inputs->handle();
    // Background: drawn first, covers every pixel and leaves depth at the cleared far value.
    auto pipeline = GraphicsPipeline::create(gpu, cache,
                                             {.vertex = vertex->handle(),
                                              .fragment = fragment->handle(),
                                              .cull_mode = VK_CULL_MODE_NONE,
                                              .depth_format = depth_format,
                                              .depth_test = false,
                                              .depth_write = false,
                                              .color_formats = std::span{&color_format, 1},
                                              .push_constant_size = sizeof(VkDeviceAddress), // frame data
                                              .set_layouts = std::span{&set_layout, 1},
                                              .debug_name = debug_name});
    if (!pipeline) {
        return std::unexpected(std::move(pipeline.error()));
    }
    return SkyPipeline{.inputs = std::move(*inputs), .pipeline = std::move(*pipeline)};
}

void record_sky(VkCommandBuffer cmd, const SkyPipeline& sky, const Environment& environment,
                VkDeviceAddress frame_data) noexcept
{
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, sky.pipeline.handle());
    const VkDescriptorImageInfo cube_info{.sampler = environment.sampler(),
                                          .imageView = environment.cube().view(),
                                          .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    const VkWriteDescriptorSet write{
        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
        .dstBinding = 0,
        .descriptorCount = 1,
        .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        .pImageInfo = &cube_info,
    };
    vkCmdPushDescriptorSetKHR(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, sky.pipeline.layout(), 0, 1, &write);
    vkCmdPushConstants(cmd, sky.pipeline.layout(), VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                       sizeof(frame_data), &frame_data);
    vkCmdDraw(cmd, 3, 1, 0, 0);
}

} // namespace kiln
