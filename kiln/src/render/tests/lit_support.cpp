#include "lit_support.hpp"

#include "kiln/procgen/box.hpp"
#include "kiln/render/ambient_occlusion.hpp"
#include "kiln/render/camera.hpp"
#include "kiln/render/environment.hpp"
#include "kiln/render/gpu_context.hpp"
#include "kiln/render/gpu_memory.hpp"
#include "kiln/render/mesh.hpp"
#include "kiln/render/mesh_draw.hpp"
#include "kiln/render/motion_vectors.hpp"
#include "kiln/render/pipeline.hpp"
#include "kiln/render/reflection_probe.hpp"
#include "kiln/render/scene_color.hpp"
#include "kiln/render/shadow.hpp"
#include "kiln/render/sky_draw.hpp"
#include "kiln/render/temporal_resolve.hpp"
#include "kiln/render/test_support.hpp"
#include "kiln/render/upload.hpp"


#include <array>
#include <cstddef>
#include <cstring>
#include <expected>
#include <filesystem>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace kiln::render_tests {

using testing::read_back;
using testing::record_offscreen_test;

std::optional<LitTestResources> create_lit_test_resources(const GpuContext& gpu, Checker& c, VkExtent2D extent)
{
    constexpr VkFormat kFormat = VK_FORMAT_R32G32B32A32_SFLOAT;
    auto pool = MeshPool::create(gpu, {.max_vertices = 24, .max_indices = 36});
    auto frame_data = Buffer::create(gpu, {.size = sizeof(FrameData),
                                           .usage = VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                           .memory = MemoryUsage::Dynamic,
                                           .debug_name = "self-test frame data"});
    auto output = Image::create(gpu, {.format = kFormat,
                                      .extent = extent,
                                      .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                                               kSceneColorTargetUsage,
                                      .debug_name = "self-test lit output"});
    auto depth = Image::create(gpu, {.format = VK_FORMAT_D32_SFLOAT,
                                     .extent = extent,
                                     .usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | kSceneDepthTargetUsage,
                                     .aspect = VK_IMAGE_ASPECT_DEPTH_BIT,
                                     .debug_name = "self-test lit depth"});
    auto cache = PipelineCache::create(gpu, {});
    if (!c.expect(pool, "mesh pool created") || !c.expect(frame_data, "frame data buffer created") ||
        !c.expect(output, "lit output image created") || !c.expect(depth, "depth image created") ||
        !c.expect(cache, "pipeline cache created")) {
        return std::nullopt;
    }
    auto environment = Environment::create(gpu, *cache,
                                           {.size = 16,
                                            .irradiance_size = 8,
                                            .specular_size = 16,
                                            .specular_mips = 5,
                                            .brdf_lut_size = kLitLutSize,
                                            .uniform_radiance = kLitAmbient});
    if (!c.expect(environment, "uniform environment generated")) {
        return std::nullopt;
    }
    auto shadow_map =
        ShadowMap::create(gpu, *cache, {.size = kLitShadowMapSize, .transmittance_size = kLitTransmittanceSize});
    if (!c.expect(shadow_map, "shadow map created")) {
        return std::nullopt;
    }
    // The renderer's pipelines (mesh_draw.hpp), with this test's color format.
    auto pipelines = create_lit_pipelines(gpu, *cache, kFormat, VK_FORMAT_D32_SFLOAT, "self-test lit");
    UploadBatch upload{gpu};
    auto box = pool->add(upload, procgen::box(glm::vec3{1.0f}));
    if (!c.expect(pipelines, "lit pipelines created") || !c.expect(box, "box added")) {
        return std::nullopt;
    }
    // Never drawn in the camera's passes (the tests record only the opaque one): its main shader doesn't matter.
    auto pattern_material = add_lit_material(gpu, *cache, *pipelines,
                                             {.fragment_shader = "lit.frag",
                                              .debug_name = "self-test sun transmittance",
                                              .pass = MaterialPass::Transparent,
                                              .sun_transmittance_shader = "sun_transmittance_test.frag"});
    if (!c.expect(pattern_material, "material with a sun transmittance shader added")) {
        return std::nullopt;
    }
    auto uploaded = upload.submit();
    if (!c.expect(uploaded, "box uploaded")) {
        return std::nullopt;
    }
    return LitTestResources{.pool = std::move(*pool),
                            .frame_data = std::move(*frame_data),
                            .output = std::move(*output),
                            .depth = std::move(*depth),
                            .cache = std::move(*cache),
                            .environment = std::move(*environment),
                            .shadow_map = std::move(*shadow_map),
                            .pipelines = std::move(*pipelines),
                            .box = *box,
                            .pattern_material = *pattern_material};
}

std::vector<glm::vec4> render_lit_box_pixels(const GpuContext& gpu, Checker& c, LitTestResources& r, VkExtent2D extent,
                                             const glm::mat4& near_model, const MaterialParams& near_material,
                                             bool shadows, std::span<const MeshDraw> extra)
{
    const std::size_t pixel_count = std::size_t{extent.width} * extent.height;
    const std::array base_draws{
        MeshDraw{.model = near_model,
                 .mesh = r.box,
                 .color = glm::vec4{near_material.albedo, 1.0f},
                 .roughness = near_material.roughness,
                 .metallic = near_material.metallic,
                 .material = near_material.material,
                 .params = near_material.params.value_or(
                     glm::vec4{near_material.coat, near_material.coat_roughness, 0.0f, 0.0f})},
        MeshDraw{.model = glm::scale(glm::translate(glm::mat4{1.0f}, glm::vec3{0.0f, 0.0f, -3.0f}), glm::vec3{1.5f}),
                 .mesh = r.box,
                 .color = glm::vec4{0.1f, 0.8f, 0.1f, 1.0f}},
        // Collapsed (zero X scale): must be skipped, its normal matrix is undefined.
        MeshDraw{.model = glm::scale(glm::mat4{1.0f}, glm::vec3{0.0f, 2.0f, 2.0f}),
                 .mesh = r.box,
                 .color = glm::vec4{0.0f, 0.0f, 1.0f, 1.0f}},
    };
    std::vector<MeshDraw> draws(base_draws.begin(), base_draws.end());
    draws.insert(draws.end(), extra.begin(), extra.end());
    const auto draw = [&](VkCommandBuffer cmd) {
        record_mesh_draws(cmd, r.pipelines, r.pool, r.environment, r.shadow_map, r.frame_data.device_address(), draws);
    };
    const auto record = [&](VkCommandBuffer cmd, VkBuffer dst) {
        if (shadows) {
            record_shadow_pass(cmd, r.shadow_map, r.pipelines, r.pool, r.frame_data.device_address(), draws);
        }
        record_offscreen_test(cmd, dst, r.output, &r.depth, draw);
    };
    const std::vector<std::byte> result = read_back(gpu, c, pixel_count * sizeof(glm::vec4), record);
    std::vector<glm::vec4> pixels;
    if (result.size() == pixel_count * sizeof(glm::vec4)) {
        pixels.resize(pixel_count);
        std::memcpy(pixels.data(), result.data(), result.size());
    }
    return pixels;
}

std::optional<std::array<glm::vec3, 2>> render_lit_boxes(const GpuContext& gpu, Checker& c, LitTestResources& r,
                                                         VkExtent2D extent, const glm::mat4& near_model,
                                                         const MaterialParams& near_material)
{
    const std::vector<glm::vec4> pixels = render_lit_box_pixels(gpu, c, r, extent, near_model, near_material, false);
    if (pixels.empty()) {
        return std::nullopt;
    }
    return std::array{glm::vec3{pixels[pixels.size() / 2]}, glm::vec3{pixels[0]}};
}

} // namespace kiln::render_tests
