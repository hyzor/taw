#include "kiln/render/self_test.hpp"

#include "kiln/core/alloc_tracker.hpp"
#include "kiln/core/file.hpp"
#include "kiln/core/frame_arena.hpp"
#include "kiln/core/log.hpp"
#include "kiln/procgen/box.hpp"
#include "kiln/procgen/cylinder.hpp"
#include "kiln/procgen/icosphere.hpp"
#include "kiln/procgen/mesh_merge.hpp"
#include "kiln/procgen/rounded_prism.hpp"
#include "kiln/render/ambient_occlusion.hpp"
#include "kiln/render/camera.hpp"
#include "kiln/platform/image.hpp"
#include "kiln/render/environment.hpp"
#include "kiln/render/fly_camera.hpp"
#include "kiln/render/follow_camera.hpp"
#include "kiln/render/gpu_context.hpp"
#include "kiln/render/gpu_memory.hpp"
#include "kiln/render/mesh.hpp"
#include "kiln/render/mesh_draw.hpp"
#include "kiln/render/motion_vectors.hpp"
#include "kiln/render/pipeline.hpp"
#include "kiln/render/reflection_probe.hpp"
#include "kiln/render/scene_color.hpp"
#include "kiln/render/scene_draws.hpp"
#include "kiln/render/shadow.hpp"
#include "kiln/render/sky_draw.hpp"
#include "kiln/render/temporal_resolve.hpp"
#include "kiln/render/test_support.hpp"
#include "kiln/render/upload.hpp"
#include "kiln/scene/scene.hpp"

#include <glm/common.hpp>
#include <glm/exponential.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/vector_relational.hpp>
#include <glm/gtc/packing.hpp>
#include <glm/mat3x3.hpp>
#include <glm/packing.hpp>
#include <glm/vec3.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <filesystem>
#include <format>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <memory>
#include <memory_resource>
#include <numbers>
#include <optional>
#include <random>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace kiln {
namespace {

using testing::Checker;
using testing::read_back;
using testing::record_offscreen_reflective_scene_test;
using testing::record_offscreen_scene_test;
using testing::record_offscreen_test;

// Screenshots are written by save_png(): a BGRA image must come back from the file as the same colors, opaque.
void test_png(Checker& c)
{
    constexpr std::uint32_t kWidth = 3;
    constexpr std::uint32_t kHeight = 2;
    std::vector<std::byte> bgra;
    for (std::uint32_t i = 0; i < kWidth * kHeight; ++i) {
        const auto value = [&](std::uint32_t k) { return static_cast<std::byte>((i * 40U + k * 7U) & 0xffU); };
        bgra.insert(bgra.end(), {value(2), value(1), value(0), std::byte{0}}); // B, G, R, alpha 0 (dropped)
    }
    // A private fixture directory, claimed exclusively: a name collision fails the test instead of working in
    // (and cleaning up) somebody else's directory.
    const std::filesystem::path fixture =
        std::filesystem::temp_directory_path() /
        std::format("kiln-self-test-{}", std::chrono::steady_clock::now().time_since_epoch().count());
    std::error_code fixture_error;
    if (!std::filesystem::create_directory(fixture, fixture_error) || fixture_error) {
        c.check(false, "save_png test fixture directory claimed");
        return;
    }
    const std::filesystem::path path = fixture / "image.png";
    const auto saved = save_png(path, {.width = kWidth, .height = kHeight, .bgra = true, .pixels = bgra});
    c.check(saved.has_value(), "save_png writes a 3x2 BGRA image");
    const auto loaded = load_png(path);
    bool same = loaded && loaded->width == kWidth && loaded->height == kHeight &&
                loaded->rgba.size() == bgra.size();
    for (std::size_t i = 0; same && i < bgra.size(); i += 4) {
        same = loaded->rgba[i] == bgra[i + 2] && loaded->rgba[i + 1] == bgra[i + 1] &&
               loaded->rgba[i + 2] == bgra[i] && loaded->rgba[i + 3] == std::byte{255};
    }
    c.check(same, "the PNG reads back with the same colors, opaque, rows top to bottom");
    std::error_code ignored;
    std::filesystem::remove(path, ignored);
    const auto short_pixels =
        save_png(path, {.width = kWidth, .height = kHeight, .pixels = std::span{bgra}.first(4)});
    c.check(!short_pixels && !std::filesystem::exists(path), "save_png rejects too few pixels and writes nothing");
    const PixelsView pixels{.width = kWidth, .height = kHeight, .bgra = true, .pixels = bgra};
    c.check(save_png(path, pixels) && save_png(path, pixels), "save_png creates a file and overwrites a regular file");
    const std::filesystem::path dir_path = path.parent_path() / (path.filename().string() + "-dir");
    std::filesystem::create_directories(dir_path, ignored);
    c.check(!save_png(dir_path, pixels) && std::filesystem::is_directory(dir_path),
            "save_png refuses a directory as its output");
    std::filesystem::remove_all(dir_path, ignored);
    // A link as the output: opening it would truncate its target. Checked where links can be created.
    const std::filesystem::path link_path = path.parent_path() / (path.filename().string() + "-link.png");
    std::error_code link_error;
    std::filesystem::create_symlink(path, link_path, link_error);
    if (!link_error) {
        const auto size_before = std::filesystem::file_size(path, ignored);
        c.check(!save_png(link_path, pixels) && std::filesystem::file_size(path, ignored) == size_before &&
                    std::filesystem::is_symlink(link_path),
                "save_png refuses a link as its output, its target untouched");
        std::filesystem::remove(link_path, ignored);
    }
    // A hard link to the output: replacing the entry leaves the other name's contents alone.
    const std::filesystem::path hard_path = path.parent_path() / (path.filename().string() + "-hard.png");
    std::error_code hard_error;
    std::filesystem::create_hard_link(path, hard_path, hard_error);
    if (!hard_error) {
        const PixelsView smaller{.width = 2, .height = 1, .bgra = true, .pixels = std::span{bgra}.first(8)};
        const auto replaced = save_png(path, smaller);
        const auto through_hard = load_png(hard_path);
        const auto at_path = load_png(path);
        c.check(replaced && through_hard && through_hard->width == kWidth && at_path && at_path->width == 2,
                "save_png replaces the output entry; a hard-linked name keeps the old image");
        std::filesystem::remove(hard_path, ignored);
    }
    std::filesystem::remove_all(fixture, ignored);
}

void test_gpu_memory(const GpuContext& gpu, Checker& c)
{
    log::info("Self test: GPU memory");

    auto device_local = Buffer::create(gpu, {.size = 1 << 20,
                                             .usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT |
                                                      VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                                                      VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                             .memory = MemoryUsage::GpuOnly,
                                             .debug_name = "self-test device-local"});
    if (Buffer* b = c.expect(device_local, "device-local buffer (1 MiB) created")) {
        c.check(b->device_address() != 0, "device-local buffer has a device address");
    }

    auto upload = Buffer::create(gpu, {.size = VkDeviceSize{64} * 1024,
                                       .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                       .memory = MemoryUsage::Upload,
                                       .debug_name = "self-test upload"});
    if (Buffer* b = c.expect(upload, "upload buffer (64 KiB) created")) {
        c.check(b->mapped().size() == b->size(), "upload buffer is persistently mapped");
        std::array<std::byte, 256> pattern{};
        for (std::size_t i = 0; i < pattern.size(); ++i) {
            pattern[i] = static_cast<std::byte>(i);
        }
        c.check(b->write(pattern, 128) == VK_SUCCESS, "upload buffer write (with flush) succeeds");
        c.check(std::ranges::equal(b->mapped().subspan(128, pattern.size()), pattern), "upload buffer write lands");
        c.check(b->write({}, 0) == VK_SUCCESS, "empty write is a no-op");
        const std::span<const std::byte> own = b->mapped().subspan(128, pattern.size());
        c.check(b->write(own, 192) == VK_SUCCESS &&
                    std::ranges::equal(b->mapped().subspan(192, pattern.size()), pattern),
                "overlapping write from the buffer's own memory");
    }

    auto dynamic = Buffer::create(gpu, {.size = 4096,
                                        .usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT |
                                                 VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                        .memory = MemoryUsage::Dynamic,
                                        .debug_name = "self-test dynamic"});
    if (Buffer* b = c.expect(dynamic, "dynamic buffer (4 KiB) created")) {
        c.check(!b->mapped().empty() && b->device_address() != 0, "dynamic buffer is mapped and addressable");
    }

    auto readback = Buffer::create(gpu, {.size = 4096,
                                         .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                         .memory = MemoryUsage::Readback,
                                         .debug_name = "self-test readback"});
    if (Buffer* b = c.expect(readback, "readback buffer (4 KiB) created")) {
        c.check(!b->mapped().empty(), "readback buffer is mapped");
        c.check(b->invalidate() == VK_SUCCESS, "readback buffer invalidate succeeds");
    }

    auto color = Image::create(gpu, {.format = VK_FORMAT_R16G16B16A16_SFLOAT,
                                     .extent = {.width = 256, .height = 256},
                                     .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                                     .debug_name = "self-test HDR color"});
    if (Image* img = c.expect(color, "HDR color image (256x256 RGBA16F) created")) {
        c.check(img->view() != VK_NULL_HANDLE, "HDR color image has a view");
    }

    auto depth = Image::create(gpu, {.format = VK_FORMAT_D32_SFLOAT,
                                     .extent = {.width = 256, .height = 256},
                                     .usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
                                     .aspect = VK_IMAGE_ASPECT_DEPTH_BIT,
                                     .debug_name = "self-test depth"});
    c.expect(depth, "depth image (256x256 D32) created");

    if (device_local) {
        Buffer moved = std::move(*device_local);
        c.check(moved && !*device_local, "moving a buffer transfers ownership");
    }

    gpu.log_memory_usage();
}

std::vector<std::byte> make_pattern(std::size_t size, std::uint32_t seed)
{
    std::vector<std::byte> data(size);
    std::uint32_t x = seed;
    for (std::byte& b : data) {
        x = x * 1664525u + 1013904223u; // LCG: cheap, non-repeating within the sizes used here
        b = static_cast<std::byte>(x >> 24);
    }
    return data;
}

void test_upload(const GpuContext& gpu, Checker& c)
{
    log::info("Self test: uploads");

    UploadBatch empty_batch{gpu};
    auto nothing = empty_batch.submit();
    c.check(nothing.has_value() && nothing->bytes == 0, "empty upload batch is a no-op");

    constexpr VkDeviceSize kBufferSize = VkDeviceSize{256} * 1024;
    auto buffer = Buffer::create(gpu, {.size = kBufferSize,
                                       .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                       .memory = MemoryUsage::GpuOnly,
                                       .debug_name = "self-test upload target"});
    constexpr VkExtent2D kExtent{.width = 64, .height = 32};
    auto image = Image::create(gpu, {.format = VK_FORMAT_R8G8B8A8_UNORM,
                                     .extent = kExtent,
                                     .usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                                              VK_IMAGE_USAGE_SAMPLED_BIT,
                                     .debug_name = "self-test upload image"});
    if (!c.expect(buffer, "device-local upload target buffer created") ||
        !c.expect(image, "upload target image (64x32 RGBA8) created")) {
        return;
    }

    // Two disjoint regions covering the whole buffer, split at an odd offset.
    constexpr VkDeviceSize kSplit = 4099;
    const std::vector<std::byte> expected_buffer = make_pattern(kBufferSize, 1);
    const std::span<const std::byte> head = std::span{expected_buffer}.first(kSplit);
    const std::span<const std::byte> tail = std::span{expected_buffer}.subspan(kSplit);
    const std::vector<std::byte> texels = make_pattern(std::size_t{kExtent.width} * kExtent.height * 4, 3);

    UploadBatch batch{gpu};
    batch.add_buffer(*buffer, tail, kSplit);
    batch.add_buffer(*buffer, head);
    batch.add_image(*image, texels, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    auto stats = batch.submit();
    if (!c.expect(stats, "upload batch (2 buffer copies, 1 image) submitted")) {
        return;
    }
    c.check(stats->buffer_copies == 2 && stats->image_copies == 1, "upload stats count the copies");
    c.check(batch.empty(), "upload batch is cleared after submit");

    const std::vector<std::byte> buffer_contents =
        read_back(gpu, c, kBufferSize, [&](VkCommandBuffer cmd, VkBuffer dst) {
            const VkBufferCopy region{.size = kBufferSize};
            vkCmdCopyBuffer(cmd, buffer->handle(), dst, 1, &region);
        });
    c.check(std::ranges::equal(buffer_contents, expected_buffer), "uploaded buffer reads back identical (256 KiB)");

    const std::vector<std::byte> image_contents =
        read_back(gpu, c, texels.size(), [&](VkCommandBuffer cmd, VkBuffer dst) {
            const VkBufferImageCopy region{
                .imageSubresource = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .layerCount = 1},
                .imageExtent = {.width = kExtent.width, .height = kExtent.height, .depth = 1},
            };
            vkCmdCopyImageToBuffer(cmd, image->handle(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst, 1, &region);
        });
    c.check(std::ranges::equal(image_contents, texels), "uploaded image reads back identical");
}

void test_pipelines(const GpuContext& gpu, Checker& c)
{
    log::info("Self test: shaders and pipelines");

    auto vertex = ShaderModule::load(gpu, "fullscreen.vert");
    auto fragment = ShaderModule::load(gpu, "tonemap.frag");
    c.check(!ShaderModule::load(gpu, "no-such-shader.frag").has_value(), "loading a missing shader fails cleanly");
    if (!c.expect(vertex, "shader fullscreen.vert loaded") || !c.expect(fragment, "shader tonemap.frag loaded")) {
        return;
    }

    // A garbage cache file must be ignored, not handed to the driver.
    std::error_code ec;
    const std::filesystem::path temp_dir = std::filesystem::temp_directory_path(ec);
    c.check(!ec, "temporary directory found");
    if (ec) {
        log::error("         {}", ec.message());
        return;
    }
    // A unique name, so concurrent self tests (e.g. Debug and Release) never share the file.
    std::random_device random;
    const std::filesystem::path path = temp_dir / std::format("kiln-self-test-pipeline-cache-{:08x}.bin", random());
    const std::vector<std::byte> garbage = make_pattern(100, 4);
    if (!c.expect(write_file_atomic(path, garbage), "garbage pipeline cache file written")) {
        return;
    }

    const VkDescriptorSetLayoutBinding binding{.binding = 0,
                                               .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
                                               .descriptorCount = 1,
                                               .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT};
    auto set_layout = DescriptorSetLayout::create_push(gpu, std::span{&binding, 1}, "self-test inputs");
    if (!c.expect(set_layout, "push-descriptor set layout created")) {
        return;
    }
    const VkDescriptorSetLayout set_layout_handle = set_layout->handle();

    constexpr VkFormat kFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
    const auto make_pipeline = [&](const PipelineCache& cache) {
        return GraphicsPipeline::create(gpu, cache,
                                        {.vertex = vertex->handle(),
                                         .fragment = fragment->handle(),
                                         .cull_mode = VK_CULL_MODE_NONE,
                                         .depth_format = VK_FORMAT_D32_SFLOAT,
                                         .color_formats = std::span{&kFormat, 1},
                                         .blend = BlendMode::PremultipliedAlpha,
                                         .push_constant_size = 16,
                                         .set_layouts = std::span{&set_layout_handle, 1},
                                         .debug_name = "self-test"});
    };
    {
        auto cache = PipelineCache::create(gpu, path);
        if (!c.expect(cache, "pipeline cache created despite a garbage file")) {
            return;
        }
        auto pipeline = make_pipeline(*cache);
        if (GraphicsPipeline* p = c.expect(pipeline, "graphics pipeline (HDR color, depth, blending) created")) {
            c.check(p->handle() != VK_NULL_HANDLE && p->layout() != VK_NULL_HANDLE, "pipeline has a layout");
        }
        c.expect(cache->save(), "pipeline cache saved");
    }
    auto reloaded = PipelineCache::create(gpu, path);
    if (c.expect(reloaded, "saved pipeline cache reloaded")) {
        auto pipeline = make_pipeline(*reloaded);
        c.expect(pipeline, "graphics pipeline created from the reloaded cache");
    }
    std::filesystem::remove(path, ec);
}

// CPU reference of tonemap.frag (same AgX matrices and curve; glm::mat3 is column-major like GLSL).
glm::vec3 agx_reference(glm::vec3 color)
{
    const glm::mat3 inset{0.842479062253094, 0.0423282422610123, 0.0423756549057051,
                          0.0784335999999992, 0.878468636469772, 0.0784336,
                          0.0792237451477643, 0.0791661274605434, 0.879142973793104};
    const glm::mat3 outset{1.19687900512017, -0.0528968517574562, -0.0529716355144438,
                           -0.0980208811401368, 1.15190312990417, -0.0980434501171241,
                           -0.0990297440797205, -0.0989611768448433, 1.15107367264116};
    constexpr float kMinEv = -12.47393f;
    constexpr float kMaxEv = 4.026069f;
    color = inset * color;
    color = glm::clamp(glm::log2(glm::max(color, glm::vec3{1e-10f})), kMinEv, kMaxEv);
    color = (color - kMinEv) / (kMaxEv - kMinEv);
    const glm::vec3 x2 = color * color;
    const glm::vec3 x4 = x2 * x2;
    color = 15.5f * x4 * x2 - 40.14f * x4 * color + 31.96f * x4 - 6.868f * x2 * color + 0.4298f * x2 +
            0.1191f * color - 0.00232f;
    constexpr float kLookPower = 1.15f;
    constexpr float kLookSaturation = 1.3f;
    color = glm::pow(glm::max(color, glm::vec3{0.0f}), glm::vec3{kLookPower});
    const float luma = glm::dot(color, glm::vec3{0.2126f, 0.7152f, 0.0722f});
    color = luma + (kLookSaturation * (color - luma));
    color = outset * color;
    return glm::pow(glm::max(color, glm::vec3{0.0f}), glm::vec3{2.2f}); // linear, for the sRGB attachment
}

// Linear → 8-bit sRGB, as the GPU encodes writes to an _SRGB attachment.
int to_srgb8(float linear)
{
    linear = std::clamp(linear, 0.0f, 1.0f);
    const float encoded = linear <= 0.0031308f ? linear * 12.92f : 1.055f * std::pow(linear, 1.0f / 2.4f) - 0.055f;
    return static_cast<int>(std::lround(encoded * 255.0f));
}

// Tonemaps known HDR values with the real tonemap pipeline into an offscreen sRGB image and compares the result
// with the CPU reference: checks the shader, the push descriptor, the exposure push constant and sRGB output.
void test_tonemap(const GpuContext& gpu, Checker& c)
{
    log::info("Self test: tonemapping");

    constexpr std::array kInputs{0.0f, 0.18f, 1.0f, 16.0f}; // black, middle grey, 1.0, far above 1
    constexpr VkExtent2D kExtent{.width = kInputs.size(), .height = 1};
    constexpr VkFormat kOutputFormat = VK_FORMAT_R8G8B8A8_SRGB;

    auto vertex = ShaderModule::load(gpu, "fullscreen.vert");
    auto fragment = ShaderModule::load(gpu, "tonemap.frag");
    const VkDescriptorSetLayoutBinding binding{.binding = 0,
                                               .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
                                               .descriptorCount = 1,
                                               .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT};
    auto set_layout = DescriptorSetLayout::create_push(gpu, std::span{&binding, 1}, "self-test tonemap inputs");
    auto input = Image::create(gpu, {.format = VK_FORMAT_R16G16B16A16_SFLOAT,
                                     .extent = kExtent,
                                     .usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                                     .debug_name = "self-test tonemap input"});
    auto output = Image::create(gpu, {.format = kOutputFormat,
                                      .extent = kExtent,
                                      .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                                      .debug_name = "self-test tonemap output"});
    auto cache = PipelineCache::create(gpu, {});
    if (!c.expect(vertex, "fullscreen.vert loaded") || !c.expect(fragment, "tonemap.frag loaded") ||
        !c.expect(set_layout, "tonemap set layout created") || !c.expect(input, "HDR input image created") ||
        !c.expect(output, "sRGB output image created") || !c.expect(cache, "pipeline cache created")) {
        return;
    }
    const VkDescriptorSetLayout set_layout_handle = set_layout->handle();
    auto pipeline = GraphicsPipeline::create(gpu, *cache,
                                             {.vertex = vertex->handle(),
                                              .fragment = fragment->handle(),
                                              .cull_mode = VK_CULL_MODE_NONE,
                                              .color_formats = std::span{&kOutputFormat, 1},
                                              .push_constant_size = sizeof(float),
                                              .set_layouts = std::span{&set_layout_handle, 1},
                                              .debug_name = "self-test tonemap"});
    if (!c.expect(pipeline, "tonemap pipeline created")) {
        return;
    }

    // Grey RGBA16F texels, uploaded and left in SHADER_READ_ONLY_OPTIMAL.
    std::array<std::uint16_t, kInputs.size() * 4> texels{};
    for (std::size_t i = 0; i < kInputs.size(); ++i) {
        for (std::size_t channel = 0; channel < 4; ++channel) {
            texels[i * 4 + channel] = glm::packHalf1x16(channel == 3 ? 1.0f : kInputs[i]);
        }
    }
    UploadBatch upload{gpu};
    upload.add_image(*input, std::as_bytes(std::span{texels}));
    auto uploaded = upload.submit();
    if (!c.expect(uploaded, "HDR input uploaded")) {
        return;
    }

    // Exposure 1 is the baseline; 0.5 must give different, still matching results, proving exposure is applied.
    std::array<int, kInputs.size()> baseline{};
    for (const float exposure : {1.0f, 0.5f}) {
        // Same bindings as Renderer::record_tonemap; the input was left in SHADER_READ_ONLY by its upload.
        const auto bind = [&](VkCommandBuffer cmd) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline->handle());
            const VkDescriptorImageInfo input_info{.imageView = input->view(),
                                                   .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            const VkWriteDescriptorSet write{.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                                             .dstBinding = 0,
                                             .descriptorCount = 1,
                                             .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
                                             .pImageInfo = &input_info};
            vkCmdPushDescriptorSetKHR(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline->layout(), 0, 1, &write);
            vkCmdPushConstants(cmd, pipeline->layout(), VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                               sizeof(exposure), &exposure);
            vkCmdDraw(cmd, 3, 1, 0, 0);
        };
        const auto record = [&](VkCommandBuffer cmd, VkBuffer dst) {
            record_offscreen_test(cmd, dst, *output, nullptr, bind);
        };
        const std::vector<std::byte> result = read_back(gpu, c, kInputs.size() * 4, record);
        if (result.size() != kInputs.size() * 4) {
            return;
        }

        // Red channel only: inputs are grey, so all channels agree. A few levels of slack for GPU float precision.
        bool matches = true;
        bool differs_from_baseline = false;
        int previous = -1;
        bool increasing = true;
        for (std::size_t i = 0; i < kInputs.size(); ++i) {
            const int expected = to_srgb8(agx_reference(glm::vec3{kInputs[i] * exposure}).r);
            const int actual = std::to_integer<int>(result[i * 4]);
            log::info("         HDR {:6.2f} x {:.1f} -> sRGB {:3} (reference {:3})", kInputs[i], exposure, actual,
                      expected);
            matches = matches && std::abs(actual - expected) <= 2;
            increasing = increasing && actual > previous;
            previous = actual;
            if (exposure == 1.0f) {
                baseline[i] = actual;
            } else {
                differs_from_baseline = differs_from_baseline || actual != baseline[i];
            }
        }
        c.check(matches, exposure == 1.0f ? "tonemap matches the CPU AgX reference at exposure 1 (within 2/255)"
                                          : "tonemap matches the CPU AgX reference at exposure 0.5 (within 2/255)");
        if (exposure == 1.0f) {
            c.check(increasing && previous < 255, "tonemap is monotonic and compresses 16.0 below white");
        } else {
            c.check(differs_from_baseline, "exposure 0.5 changes the output (the push constant is applied)");
        }
    }
}

// procgen::box() geometry: counts, outward unit normals, counter-clockwise winding seen from outside, extents.
void test_box(Checker& c)
{
    log::info("Self test: procedural box");
    const glm::vec3 half{1.0f, 2.0f, 3.0f};
    const MeshData box = procgen::box(half);
    c.check(box.vertices.size() == 24 && box.indices.size() == 36, "box has 24 vertices and 36 indices");
    bool normals_ok = true;
    bool corners_ok = true;
    for (const Vertex& v : box.vertices) {
        normals_ok = normals_ok && std::abs(glm::length(v.normal) - 1.0f) < 1e-6f &&
                     glm::dot(v.position, v.normal) > 0.0f;
        corners_ok = corners_ok && glm::all(glm::lessThan(glm::abs(glm::abs(v.position) - half), glm::vec3{1e-6f}));
    }
    bool winding_ok = box.indices.size() % 3 == 0;
    for (std::size_t i = 0; winding_ok && i + 2 < box.indices.size(); i += 3) {
        const Vertex& a = box.vertices[box.indices[i]];
        const Vertex& b = box.vertices[box.indices[i + 1]];
        const Vertex& v2 = box.vertices[box.indices[i + 2]];
        // Counter-clockwise seen from outside: the triangle's geometric normal points along the vertex normal.
        winding_ok = glm::dot(glm::cross(b.position - a.position, v2.position - a.position), a.normal) > 0.0f;
    }
    c.check(normals_ok, "box normals are unit length and point outwards");
    c.check(corners_ok, "box corners lie at the half extents");
    c.check(winding_ok, "box triangles wind counter-clockwise seen from outside");
    c.check(pack_rgba8(glm::vec4{1.0f, 0.5f, 0.0f, 1.0f}) == 0xff0080ffu, "pack_rgba8 packs R in the lowest byte");
}

// procgen::icosphere() geometry: triangle counts, unit-radius vertices with normal = position, counter-clockwise
// winding seen from outside, a closed surface (normals sum to zero, volume close to the sphere's), and no triangle
// interpolating u across the seam.
void test_icosphere(Checker& c)
{
    log::info("Self test: procedural icosphere");
    const MeshData base = procgen::icosphere(0);
    c.check(base.indices.size() == 60, "subdivision 0 is the icosahedron (20 triangles)");
    const MeshData capped = procgen::icosphere(procgen::kMaxIcosphereSubdivisions + 5);
    c.check(capped.indices.size() == std::size_t{60} << (2U * procgen::kMaxIcosphereSubdivisions),
            "subdivisions are capped at kMaxIcosphereSubdivisions");

    const MeshData sphere = procgen::icosphere(3);
    c.check(sphere.indices.size() == std::size_t{60} * 64, "subdivision 3 has 20 * 4^3 triangles");
    bool vertices_ok = true;
    for (const Vertex& v : sphere.vertices) {
        vertices_ok = vertices_ok && std::abs(glm::length(v.position) - 1.0f) < 1e-5f &&
                      glm::length(v.normal - v.position) < 1e-6f && v.color == 0xffffffffu;
    }
    c.check(vertices_ok, "vertices lie on the unit sphere with normal = position, white");

    bool winding_ok = sphere.indices.size() % 3 == 0;
    bool seam_ok = true;
    for (std::size_t i = 0; i + 2 < sphere.indices.size(); i += 3) {
        const Vertex& a = sphere.vertices[sphere.indices[i]];
        const Vertex& b = sphere.vertices[sphere.indices[i + 1]];
        const Vertex& v2 = sphere.vertices[sphere.indices[i + 2]];
        winding_ok = winding_ok && glm::dot(glm::cross(b.position - a.position, v2.position - a.position),
                                            a.position + b.position + v2.position) > 0.0f;
        const float min_u = std::min({a.uv.x, b.uv.x, v2.uv.x});
        const float max_u = std::max({a.uv.x, b.uv.x, v2.uv.x});
        seam_ok = seam_ok && max_u - min_u < 0.5f && min_u >= 0.0f && max_u < 1.5f; // seam copies: u + 1
    }
    c.check(winding_ok, "icosphere triangles wind counter-clockwise seen from outside");
    c.check(seam_ok, "no triangle spans more than half the u range (seam and poles handled)");

    // Closed surface: an area-weighted sum of outward normals over a closed mesh is zero, and the enclosed volume
    // approaches 4/3 pi (a subdivided icosahedron is slightly smaller than the sphere).
    glm::vec3 normal_sum{0.0f};
    float volume = 0.0f;
    for (std::size_t i = 0; i + 2 < sphere.indices.size(); i += 3) {
        const glm::vec3 a = sphere.vertices[sphere.indices[i]].position;
        const glm::vec3 b = sphere.vertices[sphere.indices[i + 1]].position;
        const glm::vec3 v2 = sphere.vertices[sphere.indices[i + 2]].position;
        normal_sum += glm::cross(b - a, v2 - a);
        volume += glm::dot(a, glm::cross(b, v2)) / 6.0f;
    }
    const float sphere_volume = 4.0f / 3.0f * std::numbers::pi_v<float>;
    log::info("         {} vertices, volume {:.4f} (sphere {:.4f})", sphere.vertices.size(), volume, sphere_volume);
    c.check(glm::length(normal_sum) < 1e-4f && volume > 0.97f * sphere_volume && volume < sphere_volume,
            "the icosphere is a closed surface enclosing nearly the unit sphere's volume");
}

// A face plane of a sharp (unrounded) convex shape: dot(normal, p) <= offset inside.
struct Plane {
    glm::vec3 normal;
    float offset;
};

// Checks a rounded convex mesh against the sharp shape it rounds (given by its face planes): a closed, consistently
// wound surface (every edge, after welding equal positions, is shared by exactly two triangles in opposite
// directions), unit outward normals, white vertices, every vertex inside the sharp shape and on the sphere of `radius`
// around the shrunken shape (p - radius * normal lies inside it), each face touched, and smooth normals: vertices at
// the same position share their normal, and no triangle's vertex normals differ by more than two bevel steps (a hard
// edge would differ by a quarter turn or more), and no ring triangle interpolating u across the seam.
void check_rounded_mesh(Checker& c, std::string_view name, const MeshData& mesh, std::span<const Plane> planes,
                        float radius, std::uint32_t segments)
{
    constexpr float kTolerance = 1e-5f;
    bool vertices_ok = !mesh.vertices.empty();
    std::vector<float> reach(planes.size(), -std::numeric_limits<float>::infinity());
    for (const Vertex& v : mesh.vertices) {
        vertices_ok = vertices_ok && std::abs(glm::length(v.normal) - 1.0f) < 1e-5f && v.color == 0xffffffffu;
        const glm::vec3 core = v.position - (radius * v.normal);
        for (std::size_t i = 0; i < planes.size(); ++i) {
            const float d = glm::dot(planes[i].normal, v.position);
            reach[i] = std::max(reach[i], d);
            vertices_ok = vertices_ok && d <= planes[i].offset + kTolerance &&
                          glm::dot(planes[i].normal, core) <= planes[i].offset - radius + kTolerance;
        }
    }
    bool touches = true;
    for (std::size_t i = 0; i < planes.size(); ++i) {
        touches = touches && std::abs(reach[i] - planes[i].offset) < kTolerance;
    }
    c.check(vertices_ok, std::format("{}: unit normals, white, inside the sharp shape at `radius` from its core", name));
    c.check(touches, std::format("{}: touches every face of the sharp shape", name));

    // Weld vertices with equal positions (the seam column repeats the first one) before checking edges.
    // A hard edge would show up as split vertices: equal positions with different normals.
    std::vector<std::uint32_t> weld(mesh.vertices.size());
    bool smooth = true;
    for (std::size_t i = 0; i < mesh.vertices.size(); ++i) {
        weld[i] = static_cast<std::uint32_t>(i);
        for (std::size_t j = 0; j < i; ++j) {
            if (mesh.vertices[j].position == mesh.vertices[i].position) {
                weld[i] = weld[j];
                smooth = smooth && mesh.vertices[j].normal == mesh.vertices[i].normal;
                break;
            }
        }
    }
    // A quad's diagonal spans one step around the outline and one along the bevel.
    const float max_step = (std::numbers::pi_v<float> / static_cast<float>(segments)) + 1e-3f;
    // u runs around the outline up to the perimeter without wrapping inside a triangle (seam copies at u = perimeter).
    float perimeter = 0.0f;
    for (const Vertex& v : mesh.vertices) {
        perimeter = std::max(perimeter, v.uv.x);
    }
    bool seam_ok = perimeter > 0.0f;
    bool winding_ok = mesh.indices.size() % 3 == 0;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> edges;
    for (std::size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
        const std::array<const Vertex*, 3> t{&mesh.vertices[mesh.indices[i]], &mesh.vertices[mesh.indices[i + 1]],
                                             &mesh.vertices[mesh.indices[i + 2]]};
        const glm::vec3 geometric = glm::cross(t[1]->position - t[0]->position, t[2]->position - t[0]->position);
        winding_ok = winding_ok && glm::dot(geometric, t[0]->normal + t[1]->normal + t[2]->normal) > 0.0f;
        const float min_u = std::min({t[0]->uv.x, t[1]->uv.x, t[2]->uv.x});
        const float max_u = std::max({t[0]->uv.x, t[1]->uv.x, t[2]->uv.x});
        // Cap fans (all three vertices at one v) reuse their ring's u by design: only the rings must not wrap.
        const bool cap = t[0]->uv.y == t[1]->uv.y && t[1]->uv.y == t[2]->uv.y;
        seam_ok = seam_ok && min_u >= 0.0f && (cap || max_u - min_u < 0.5f * perimeter);
        for (std::size_t k = 0; k < 3; ++k) {
            const float cosine = std::clamp(glm::dot(t[k]->normal, t[(k + 1) % 3]->normal), -1.0f, 1.0f);
            smooth = smooth && std::acos(cosine) <= max_step;
            edges.emplace_back(weld[mesh.indices[i + k]], weld[mesh.indices[i + ((k + 1) % 3)]]);
        }
    }
    std::ranges::sort(edges);
    bool closed = std::ranges::adjacent_find(edges) == edges.end(); // each directed edge once
    for (const auto& [a, b] : edges) {
        closed = closed && a != b && std::ranges::binary_search(edges, std::pair{b, a});
    }
    log::info("         {}: {} vertices, {} triangles", name, mesh.vertices.size(), mesh.indices.size() / 3);
    c.check(winding_ok, std::format("{}: triangles wind counter-clockwise seen from outside", name));
    c.check(closed, std::format("{}: closed surface, each edge shared by two triangles in opposite directions", name));
    c.check(seam_ok, std::format("{}: no triangle wraps u around the outline (seam copies at the poles too)", name));
    c.check(smooth, std::format("{}: normals continuous (no hard edges: neighbours within two bevel steps)", name));
}

// procgen::rounded_prism(), bevelled_box() and ramp(): geometry against the sharp shapes they round, including a box
// with no flat sides (depth == 2 * radius), a hexagonal prism and the ramp's orientation.
void test_rounded_prism(Checker& c)
{
    log::info("Self test: procedural rounded prisms (bevelled box, ramp)");
    const auto box_planes = [](const glm::vec3& half) {
        return std::array<Plane, 6>{{{.normal = {1, 0, 0}, .offset = half.x}, {.normal = {-1, 0, 0}, .offset = half.x}, {.normal = {0, 1, 0}, .offset = half.y},
                                     {.normal = {0, -1, 0}, .offset = half.y}, {.normal = {0, 0, 1}, .offset = half.z}, {.normal = {0, 0, -1}, .offset = half.z}}};
    };
    const glm::vec3 half{0.5f, 0.1f, 1.5f};
    check_rounded_mesh(c, "bevelled box", procgen::bevelled_box(half, 0.02f, 3), box_planes(half), 0.02f, 3);
    const glm::vec3 thin{0.3f, 0.2f, 0.05f};
    check_rounded_mesh(c, "box without flat sides", procgen::bevelled_box(thin, 0.05f, 4), box_planes(thin), 0.05f, 4);

    // A regular hexagon (corner arcs of 60°: two steps each with 4 segments per quarter turn), 0.4 deep.
    std::array<glm::vec2, 6> hexagon{};
    std::vector<Plane> hexagon_planes{{.normal = {0, 0, 1}, .offset = 0.2f}, {.normal = {0, 0, -1}, .offset = 0.2f}};
    for (std::size_t i = 0; i < hexagon.size(); ++i) {
        const float a = static_cast<float>(i) * std::numbers::pi_v<float> / 3.0f;
        hexagon[i] = glm::vec2{std::cos(a), std::sin(a)};
        const float mid = a + (std::numbers::pi_v<float> / 6.0f);
        hexagon_planes.push_back(Plane{.normal = {std::cos(mid), std::sin(mid), 0.0f},
                                       .offset = std::cos(std::numbers::pi_v<float> / 6.0f)});
    }
    check_rounded_mesh(c, "hexagonal prism", procgen::rounded_prism(hexagon, 0.4f, 0.1f, 4), hexagon_planes, 0.1f, 4);

    // Cylinders: the sharp cylinder as its caps and the tangent planes at the mesh's angles (its vertices lie on the
    // true circle, so they touch those planes). A peg-like one, and a disc whose rims meet (no straight side).
    const auto cylinder_planes = [](const procgen::CylinderDesc& d) {
        std::vector<Plane> planes{{.normal = {0, 1, 0}, .offset = d.height * 0.5f},
                                  {.normal = {0, -1, 0}, .offset = d.height * 0.5f}};
        for (std::uint32_t i = 0; i < d.segments; ++i) {
            const float a = 2.0f * std::numbers::pi_v<float> * static_cast<float>(i) / static_cast<float>(d.segments);
            planes.push_back({.normal = {std::cos(a), 0.0f, std::sin(a)}, .offset = d.radius});
        }
        return planes;
    };
    for (const procgen::CylinderDesc& d :
         {procgen::CylinderDesc{.radius = 0.15f, .height = 0.8f, .rim_radius = 0.02f, .segments = 48, .rim_segments = 4},
          procgen::CylinderDesc{.radius = 0.5f, .height = 0.1f, .rim_radius = 0.05f, .segments = 12, .rim_segments = 3}}) {
        const MeshData mesh = procgen::cylinder(d);
        const std::string name = std::format("cylinder r {} h {}", d.radius, d.height);
        check_rounded_mesh(c, name, mesh, cylinder_planes(d), d.rim_radius, d.rim_segments);
        // The straight side's two rings (at the rims' inner heights): on the circle, normals straight out.
        bool radial = true;
        std::size_t side_vertices = 0;
        for (const Vertex& v : mesh.vertices) {
            if (std::abs(std::abs(v.position.y) - ((d.height * 0.5f) - d.rim_radius)) < 1e-5f) {
                ++side_vertices;
                radial = radial && std::abs(v.normal.y) < 1e-6f &&
                         glm::length(glm::vec2{v.position.x, v.position.z} -
                                     (d.radius * glm::vec2{v.normal.x, v.normal.z})) < 1e-5f;
            }
        }
        // Two rings, or one where the rims meet (no straight side).
        const std::size_t rings = d.height > 2.0f * d.rim_radius ? 2 : 1;
        radial = radial && side_vertices >= rings * std::size_t{d.segments};
        c.check(radial, std::format("{}: side vertices on the circle with radial normals", name));
    }

    // Ramp: 1 wide, 4 long, 0.1 lip rising 1 towards -Z. Its sharp faces: bottom, back (-Z), front lip (+Z), sides,
    // and the slope from (y = -0.45, z = 2) to (y = 0.55, z = -2).
    const procgen::RampDesc ramp_desc{.width = 1.0f, .length = 4.0f, .rise = 1.0f, .low_height = 0.1f, .radius = 0.02f};
    const glm::vec3 slope = glm::normalize(glm::vec3{0.0f, 4.0f, 1.0f});
    const std::array<Plane, 6> ramp_planes{{{.normal = {0, -1, 0}, .offset = 0.55f},
                                            {.normal = {0, 0, -1}, .offset = 2.0f},
                                            {.normal = {0, 0, 1}, .offset = 2.0f},
                                            {.normal = {1, 0, 0}, .offset = 0.5f},
                                            {.normal = {-1, 0, 0}, .offset = 0.5f},
                                            {.normal = slope, .offset = glm::dot(slope, glm::vec3{0.0f, -0.45f, 2.0f})}}};
    check_rounded_mesh(c, "ramp", procgen::ramp(ramp_desc), ramp_planes, ramp_desc.radius, ramp_desc.segments);
}

// procgen::append(): vertices transformed, normals by the inverse transpose (still outward and unit length under a
// non-uniform scale), indices offset past the existing vertices, and counter-clockwise winding kept under a mirroring
// transform.
void test_mesh_merge(Checker& c)
{
    log::info("Self test: merging meshes");
    const glm::vec3 half{1.0f, 2.0f, 3.0f};
    const MeshData box = procgen::box(half);
    const auto check_merge = [&](std::string_view name, const glm::mat4& transform) {
        MeshData merged = procgen::box(half); // already holds one untransformed box
        procgen::append(merged, box, transform);
        const auto n = static_cast<std::uint32_t>(box.vertices.size());
        c.check(merged.vertices.size() == 2 * box.vertices.size() && merged.indices.size() == 2 * box.indices.size(),
                std::format("{}: vertex and index counts add up", name));
        const bool offset_ok = std::ranges::all_of(std::span{merged.indices}.subspan(box.indices.size()),
                                                   [&](std::uint32_t i) { return i >= n && i < 2 * n; });
        c.check(offset_ok, std::format("{}: appended indices point at the appended vertices", name));
        const glm::vec3 centre{transform * glm::vec4{0.0f, 0.0f, 0.0f, 1.0f}};
        bool positions_ok = true;
        bool normals_ok = true;
        for (std::uint32_t i = 0; i < n; ++i) {
            const Vertex& v = merged.vertices[n + i];
            const glm::vec3 expected{transform * glm::vec4{box.vertices[i].position, 1.0f}};
            positions_ok = positions_ok && glm::length(v.position - expected) < 1e-5f && v.uv == box.vertices[i].uv &&
                           v.color == box.vertices[i].color;
            // Outward: a box's faces all point away from its (transformed) centre.
            normals_ok = normals_ok && std::abs(glm::length(v.normal) - 1.0f) < 1e-5f &&
                         glm::dot(v.position - centre, v.normal) > 0.0f;
        }
        // The transformed normal is perpendicular to the transformed face: check against two of the face's edges.
        for (std::size_t t = box.indices.size(); normals_ok && t + 2 < merged.indices.size(); t += 3) {
            const Vertex& a = merged.vertices[merged.indices[t]];
            const Vertex& b = merged.vertices[merged.indices[t + 1]];
            const Vertex& d = merged.vertices[merged.indices[t + 2]];
            normals_ok = std::abs(glm::dot(glm::normalize(b.position - a.position), a.normal)) < 1e-4f &&
                         std::abs(glm::dot(glm::normalize(d.position - a.position), a.normal)) < 1e-4f;
        }
        bool winding_ok = true;
        for (std::size_t t = box.indices.size(); winding_ok && t + 2 < merged.indices.size(); t += 3) {
            const Vertex& a = merged.vertices[merged.indices[t]];
            const Vertex& b = merged.vertices[merged.indices[t + 1]];
            const Vertex& d = merged.vertices[merged.indices[t + 2]];
            winding_ok = glm::dot(glm::cross(b.position - a.position, d.position - a.position), a.normal) > 0.0f;
        }
        c.check(positions_ok, std::format("{}: positions are transformed, UVs and colors kept", name));
        c.check(normals_ok, std::format("{}: normals are unit length, outward and perpendicular to the faces", name));
        c.check(winding_ok, std::format("{}: triangles wind counter-clockwise seen from outside", name));
    };
    const glm::mat4 moved = glm::translate(glm::mat4{1.0f}, glm::vec3{5.0f, -1.0f, 2.0f});
    const glm::mat4 turned = glm::rotate(moved, 0.7f, glm::normalize(glm::vec3{1.0f, 2.0f, 0.5f}));
    check_merge("rotated, translated, non-uniformly scaled", glm::scale(turned, glm::vec3{2.0f, 0.5f, 1.5f}));
    check_merge("mirrored", glm::scale(turned, glm::vec3{-1.0f, 1.0f, 1.0f}));
}

// MeshPool: ranges are appended, invalid or oversized meshes are rejected without being queued, and the pool's
// buffers hold exactly the uploaded data.
void test_mesh_pool(const GpuContext& gpu, Checker& c)
{
    log::info("Self test: mesh pool");
    auto pool = MeshPool::create(gpu, {.max_vertices = 30, .max_indices = 60});
    if (!c.expect(pool, "mesh pool created")) {
        return;
    }
    const MeshData box = procgen::box(glm::vec3{0.5f});
    const MeshData triangle{.vertices = {Vertex{}, Vertex{}, Vertex{}}, .indices = {0, 1, 2}};
    const MeshData broken{.vertices = {Vertex{}, Vertex{}, Vertex{}}, .indices = {0, 1, 3}};

    UploadBatch upload{gpu};
    auto box_range = pool->add(upload, box);
    auto triangle_range = pool->add(upload, triangle);
    if (!c.expect(box_range, "box added") || !c.expect(triangle_range, "triangle added")) {
        return;
    }
    c.check(box_range->first_index == 0 && box_range->vertex_offset == 0 && box_range->index_count == 36,
            "first mesh starts at 0");
    c.check(triangle_range->first_index == 36 && triangle_range->vertex_offset == 24 &&
                triangle_range->index_count == 3,
            "second mesh follows the first");
    c.check(!pool->add(upload, box), "a mesh that doesn't fit is rejected");
    c.check(!pool->add(upload, broken), "a mesh with an out-of-range index is rejected");
    c.check(pool->vertex_count() == 27 && pool->index_count() == 39, "rejected meshes reserve nothing");
    auto uploaded = upload.submit();
    if (!c.expect(uploaded, "meshes uploaded")) {
        return;
    }

    // Read back both buffers' used parts and compare with the source data, concatenated.
    std::vector<std::byte> expected_vertices(std::from_range, std::as_bytes(std::span{box.vertices}));
    std::ranges::copy(std::as_bytes(std::span{triangle.vertices}), std::back_inserter(expected_vertices));
    std::vector<std::byte> expected_indices(std::from_range, std::as_bytes(std::span{box.indices}));
    std::ranges::copy(std::as_bytes(std::span{triangle.indices}), std::back_inserter(expected_indices));
    const auto copy_from = [](const Buffer& src, VkDeviceSize size) {
        return [&src, size](VkCommandBuffer cmd, VkBuffer dst) {
            const VkBufferCopy region{.size = size};
            vkCmdCopyBuffer(cmd, src.handle(), dst, 1, &region);
        };
    };
    const auto vertices = read_back(gpu, c, expected_vertices.size(),
                                    copy_from(pool->vertex_buffer(), expected_vertices.size()));
    const auto indices =
        read_back(gpu, c, expected_indices.size(), copy_from(pool->index_buffer(), expected_indices.size()));
    c.check(vertices == expected_vertices, "vertex buffer holds both meshes' vertices");
    c.check(indices == expected_indices, "index buffer holds both meshes' indices");
}

// Projection and view conventions (camera.hpp), on the CPU: reverse-Z depth, Vulkan's +Y-down clip space.
// FlyCamera: moves along the view at its speed (faster with `fast`, diagonals not faster), turns left for positive
// turn, clamps pitch, keeps the horizon level, and interpolates between the previous and the current tick.
void test_fly_camera(Checker& c)
{
    log::info("Self test: fly camera");
    const FlySettings settings{.speed = 2.0f, .fast_factor = 3.0f, .turn_rate = 1.0f, .max_pitch = 1.2f};
    constexpr float kDt = 0.25f;
    const auto near = [](const glm::vec3& a, const glm::vec3& b) { return glm::length(a - b) < 1e-5f; };

    FlyCamera fly{settings};
    fly.place({1.0f, 2.0f, 3.0f}, 0.0f, 0.0f);
    fly.update({.move = {0.0f, 0.0f, 1.0f}}, kDt);
    c.check(near(fly.position(), {1.0f, 2.0f, 2.5f}), "forward at yaw 0 moves along -Z at the set speed");
    fly.update({.move = {1.0f, 1.0f, 0.0f}, .fast = true}, kDt);
    const float diagonal = 2.0f * 3.0f * kDt / std::numbers::sqrt2_v<float>;
    c.check(near(fly.position(), {1.0f + diagonal, 2.0f + diagonal, 2.5f}),
            "right + up moves diagonally, fast, no faster than a straight move");

    fly.place({0.0f, 0.0f, 0.0f}, 0.0f, 0.0f);
    fly.update({.turn = 1.0f}, kDt);
    fly.update({.move = {0.0f, 0.0f, 1.0f}}, kDt);
    c.check(std::abs(fly.yaw() - kDt) < 1e-6f && fly.position().x < 0.0f && fly.position().z < 0.0f,
            "positive turn yaws left (forward then leans towards -X)");

    for (int i = 0; i < 20; ++i) {
        fly.update({.look = 5.0f}, kDt); // clamped to 1
    }
    const Camera looking_up = fly.interpolated(1.0f);
    const glm::vec3 right = looking_up.orientation * glm::vec3{1.0f, 0.0f, 0.0f};
    c.check(std::abs(fly.pitch() - settings.max_pitch) < 1e-6f && std::abs(right.y) < 1e-5f,
            "pitch stops at max_pitch and the horizon stays level");

    fly.place({0.0f, 0.0f, 0.0f}, 0.0f, 0.0f);
    fly.update({.move = {0.0f, 0.0f, 1.0f}, .turn = 1.0f}, kDt);
    const Camera base{.position = {9.0f, 9.0f, 9.0f}, .vertical_fov = 1.0f};
    const Camera start = fly.interpolated(0.0f, base);
    const Camera half = fly.interpolated(0.5f, base);
    const Camera end = fly.interpolated(1.0f, base);
    c.check(near(start.position, {0.0f, 0.0f, 0.0f}) && near(end.position, fly.position()) &&
                near(half.position, fly.position() * 0.5f) && half.vertical_fov == 1.0f,
            "interpolated() blends the previous and current tick and keeps the lens");
    c.check(std::abs(glm::dot(half.orientation, yaw_pitch_orientation(kDt * 0.5f, 0.0f))) > 1.0f - 1e-6f,
            "interpolated() blends the orientation");
}

// FollowCamera: settles on a still target without overshooting, at the same pace whatever the tick rate; horizontal
// motion settles faster than vertical; a moving target is trailed by 2 v / stiffness; the floor holds; the camera sits
// at the offset from the focus, looking along the set heading.
void test_follow_camera(Checker& c)
{
    log::info("Self test: follow camera");
    const FollowSettings settings{.yaw = 0.3f, .pitch = -0.4f, .offset = {0.0f, 1.0f, 6.0f},
                                  .horizontal_stiffness = 10.0f, .vertical_stiffness = 4.0f, .floor = -2.0f};
    const glm::vec3 target{3.0f, 1.0f, -2.0f};

    // Released at rest 3 m away, the distance only shrinks.
    FollowCamera follow{settings};
    follow.place(glm::vec3{0.0f});
    float distance = glm::length(target);
    bool shrinking = true;
    for (int i = 0; i < 240; ++i) {
        follow.update(target, 1.0f / 240.0f);
        const float now = glm::length(target - follow.focus());
        shrinking = shrinking && now <= distance + 1e-6f;
        distance = now;
    }
    c.check(shrinking && distance < 0.1f,
            std::format("settles on a still target without overshooting ({:.4f} m left after 1 s)", distance));

    // The same second at 240 Hz and at 50 Hz ends in the same place.
    FollowCamera fast{settings};
    FollowCamera slow{settings};
    fast.place(glm::vec3{0.0f});
    slow.place(glm::vec3{0.0f});
    for (int i = 0; i < 240; ++i) {
        fast.update(target, 1.0f / 240.0f);
    }
    for (int i = 0; i < 50; ++i) {
        slow.update(target, 1.0f / 50.0f);
    }
    const float apart = glm::length(fast.focus() - slow.focus());
    c.check(apart < 1e-4f, std::format("the tick rate doesn't change the motion ({:.6f} m apart)", apart));

    // After a quarter second, a 1 m step sideways is covered further than a 1 m step up.
    follow.place(glm::vec3{0.0f});
    for (int i = 0; i < 60; ++i) {
        follow.update({1.0f, 1.0f, 0.0f}, 1.0f / 240.0f);
    }
    c.check(follow.focus().x > follow.focus().y + 0.2f,
            std::format("horizontal motion settles faster than vertical ({:.3f} m vs {:.3f} m in 0.25 s)",
                        follow.focus().x, follow.focus().y));

    // A target moving steadily along X is trailed by 2 v / stiffness.
    constexpr float kSpeed = 6.0f;
    follow.place(glm::vec3{0.0f});
    glm::vec3 moving{0.0f};
    for (int i = 0; i < 3 * 240; ++i) {
        moving.x += kSpeed / 240.0f;
        follow.update(moving, 1.0f / 240.0f);
    }
    const float lag = moving.x - follow.focus().x;
    const float expected_lag = 2.0f * kSpeed / settings.horizontal_stiffness;
    c.check(std::abs(lag - expected_lag) < 0.03f * expected_lag,
            std::format("a target moving at {} m/s is trailed by {:.3f} m (expected {:.3f})", kSpeed, lag,
                        expected_lag));

    // Without framing settings, velocity changes nothing (the look-ahead and backing-up framing are off by default).
    FollowCamera plain{settings};
    plain.place(glm::vec3{0.0f});
    plain.update(target, 1.0f / 240.0f, {0.0f, 0.0f, 5.0f});
    c.check(plain.lead() == glm::vec3{0.0f} && plain.framing() == 0.0f, "framing is off by default");

    // With framing: yaw 0 looks along -Z, so +Z is towards the camera.
    FollowSettings framed = settings;
    framed.yaw = 0.0f;
    framed.lead_time = 0.15f;
    framed.max_lead = 1.0f;
    framed.back_speed = 1.5f;
    framed.back_pitch = -0.85f;
    framed.back_offset = {0.0f, 1.0f, 7.0f};
    framed.velocity_smoothing = 4.0f;
    // Moves a target at `velocity` (m/s, per segment) for `seconds`, at `rate` Hz, starting from `camera`'s state.
    struct Segment {
        glm::vec3 velocity;
        float seconds;
    };
    struct Trace {
        FollowCamera camera;
        glm::vec3 target{0.0f};
        float peak_acceleration = 0.0f; // of the focus, horizontal, during the last segment
        float most_past = 0.0f;         // furthest the focus got past the target forward (-Z), during the last segment
        float most_framing = 0.0f;      // during the last segment
    };
    const auto run = [&](std::initializer_list<Segment> segments, float rate) {
        Trace t{.camera = FollowCamera{framed}};
        t.camera.place(glm::vec3{0.0f});
        std::size_t index = 0;
        for (const Segment& segment : segments) {
            const bool last = ++index == segments.size();
            const int ticks = static_cast<int>(std::lround(segment.seconds * rate));
            for (int i = 0; i < ticks; ++i) {
                const glm::vec3 before = t.camera.velocity();
                t.target += segment.velocity / rate;
                t.camera.update(t.target, 1.0f / rate, segment.velocity);
                if (last) {
                    const glm::vec3 change = (t.camera.velocity() - before) * rate;
                    t.peak_acceleration = std::max(t.peak_acceleration, glm::length(glm::vec2{change.x, change.z}));
                    t.most_past = std::max(t.most_past, t.target.z - t.camera.focus().z);
                    t.most_framing = std::max(t.most_framing, t.camera.framing());
                }
            }
        }
        return t;
    };
    // Rolling forward at 2 m/s: no look-ahead and no backing-up framing, so the focus trails by 2 v / stiffness.
    const Trace forward = run({{.velocity = glm::vec3{0.0f, 0.0f, -2.0f}, .seconds = 4.0f}}, 240.0f);
    const float behind = forward.camera.focus().z - forward.target.z;
    c.check(forward.camera.lead() == glm::vec3{0.0f} && forward.camera.framing() < 1e-4f &&
                std::abs(behind - 0.4f) < 0.005f,
            std::format("rolling forward there is no look-ahead or backing-up framing (trailing {:.3f} m)", behind));
    // Hitting a block at 6 m/s (to a dead stop in one tick): the camera eases in like the plain follow, peaking at
    // ω v / e (22 m/s²), and never swings past the target and back.
    const Trace hit = run({{.velocity = glm::vec3{0.0f, 0.0f, -6.0f}, .seconds = 3.0f},
                           {.velocity = glm::vec3{0.0f}, .seconds = 2.0f}},
                          240.0f);
    const float plain_peak = settings.horizontal_stiffness * 6.0f / std::numbers::e_v<float>;
    c.check(hit.peak_acceleration < 1.05f * plain_peak && hit.most_past < 1e-4f,
            std::format("a dead stop from 6 m/s eases the camera in (peak {:.1f} m/s², plain follow {:.1f}) without "
                        "swinging past", hit.peak_acceleration, plain_peak));
    // Bouncing back off the block at 1.8 m/s for a quarter second barely starts the backing-up framing.
    const Trace bounce = run({{.velocity = glm::vec3{0.0f, 0.0f, -6.0f}, .seconds = 3.0f},
                              {.velocity = glm::vec3{0.0f, 0.0f, 1.8f}, .seconds = 0.25f},
                              {.velocity = glm::vec3{0.0f}, .seconds = 2.0f}},
                             240.0f);
    c.check(bounce.most_framing < 0.1f,
            std::format("a bounce back doesn't flip the view (framing up to {:.3f})", bounce.most_framing));
    // Rolling towards the camera at 8 m/s: the framing is full, the look-ahead caps at 1 m, and the camera has the
    // backing-up pitch and offset.
    const Trace back = run({{.velocity = glm::vec3{0.0f, 0.0f, 8.0f}, .seconds = 4.0f}}, 240.0f);
    const Camera back_camera = back.camera.at(back.camera.focus());
    Camera expected_back;
    expected_back.orientation = yaw_pitch_orientation(0.0f, framed.back_pitch);
    expected_back.position = back.camera.focus() + (expected_back.orientation * framed.back_offset);
    c.check(std::abs(back.camera.pitch() - framed.back_pitch) < 1e-3f, "pitch() reports the backing-up pitch");
    c.check(std::abs(back.camera.lead().z - framed.max_lead) < 0.01f && back.camera.framing() > 0.999f &&
                glm::length(back_camera.position - expected_back.position) < 1e-3f,
            std::format("rolling towards the camera, it frames from above and the look-ahead caps at {} m (framing "
                        "{:.4f})", framed.max_lead, back.camera.framing()));
    // Sideways: neither.
    const Trace sideways = run({{.velocity = glm::vec3{3.0f, 0.0f, 0.0f}, .seconds = 4.0f}}, 240.0f);
    c.check(sideways.camera.framing() < 1e-4f && glm::length(sideways.camera.lead()) < 1e-4f,
            "sideways, neither the look-ahead nor the backing-up framing");
    // Nearly independent of the tick rate: each spring is exact for a target held during a tick, and the framing's
    // target follows the smoothed velocity, which changes every tick.
    const Trace back_slow = run({{.velocity = glm::vec3{0.0f, 0.0f, 1.0f}, .seconds = 1.0f}}, 50.0f);
    const Trace back_fast = run({{.velocity = glm::vec3{0.0f, 0.0f, 1.0f}, .seconds = 1.0f}}, 240.0f);
    c.check(std::abs(back_slow.camera.framing() - back_fast.camera.framing()) < 0.01f &&
                glm::length(back_slow.camera.focus() - back_fast.camera.focus()) < 0.01f,
            std::format("the framing is nearly the same at 50 and 240 Hz (framing {:.5f} vs {:.5f})",
                        back_slow.camera.framing(), back_fast.camera.framing()));

    // Falling far below the floor, the focus stops there.
    follow.place(glm::vec3{0.0f});
    float lowest = 0.0f;
    for (int i = 0; i < 3 * 240; ++i) {
        follow.update({0.0f, -50.0f * static_cast<float>(i) / 240.0f, 0.0f}, 1.0f / 240.0f);
        lowest = std::min(lowest, follow.focus().y);
    }
    follow.place({0.0f, -10.0f, 0.0f});
    c.check(lowest >= settings.floor && std::abs(lowest - settings.floor) < 1e-3f &&
                std::abs(follow.focus().y - settings.floor) < 1e-6f,
            std::format("a falling target is followed down to the floor and no further (lowest {:.4f})", lowest));

    // The camera: at the offset from the focus in camera space, along the heading; interpolated between ticks.
    follow.place(glm::vec3{0.0f});
    follow.update(target, 1.0f / 240.0f);
    const glm::quat orientation = yaw_pitch_orientation(settings.yaw, settings.pitch);
    const Camera base{.vertical_fov = 1.0f};
    const Camera end = follow.interpolated(1.0f, base);
    const Camera half = follow.interpolated(0.5f, base);
    c.check(glm::length(end.position - (follow.focus() + (orientation * settings.offset))) < 1e-5f &&
                std::abs(glm::dot(end.orientation, orientation)) > 1.0f - 1e-6f && end.vertical_fov == 1.0f,
            "the camera sits at the offset from the focus, along the heading, and keeps the lens");
    c.check(glm::length(half.position - follow.at(follow.focus() * 0.5f).position) < 1e-5f,
            "interpolated() blends the previous and current tick");
}

void test_camera(Checker& c)
{
    log::info("Self test: camera");
    const Camera camera{.position = {1.0f, 2.0f, 3.0f}, .orientation = yaw_pitch_orientation(0.5f, 0.0f)};
    const glm::mat4 view_projection = projection_matrix(camera, 16.0f / 9.0f) * view_matrix(camera);
    const glm::vec3 forward = camera.orientation * glm::vec3{0.0f, 0.0f, -1.0f};
    const glm::vec3 up = camera.orientation * glm::vec3{0.0f, 1.0f, 0.0f};
    const auto project = [&](glm::vec3 world) {
        const glm::vec4 clip = view_projection * glm::vec4{world, 1.0f};
        return glm::vec3{clip} / clip.w;
    };
    const glm::vec3 near_point = project(camera.position + forward * camera.near_plane);
    const glm::vec3 far_point = project(camera.position + forward * 1.0e4f);
    const glm::vec3 above = project(camera.position + forward * 10.0f + up);
    c.check(std::abs(near_point.z - 1.0f) < 1e-4f && std::abs(near_point.x) < 1e-4f && std::abs(near_point.y) < 1e-4f,
            "a point on the near plane straight ahead projects to the centre at depth 1");
    c.check(far_point.z > 0.0f && far_point.z < 1e-4f, "a distant point projects to depth near 0 (reverse-Z)");
    c.check(above.y < 0.0f && std::abs(above.x) < 1e-4f, "a point above the view axis is on the top half (+Y down)");
}

// Temporal anti-aliasing jitter (PLAN 10.2k): the jittered projection moves every point by the same NDC offset
// whatever its depth, its inverse reconstructs world points exactly, and a static camera reprojects onto itself.
void test_temporal_jitter(Checker& c)
{
    log::info("Self test: temporal anti-aliasing jitter");
    const Camera camera{.position = {1.0f, 2.0f, 3.0f}, .orientation = yaw_pitch_orientation(0.5f, -0.2f)};
    FrameData data = make_frame_data(camera, 16.0f / 9.0f, SunLight{}, 0.0f);
    c.check(data.previous_view_projection == data.view_projection,
            "make_frame_data's previous view-projection is the current one (no motion)");
    const glm::mat4 unjittered = data.view_projection;
    constexpr glm::vec2 kJitter{0.01f, -0.02f};
    apply_temporal_jitter(data, kJitter, unjittered, kJitter);
    const auto project = [](const glm::mat4& m, glm::vec3 world) {
        const glm::vec4 clip = m * glm::vec4{world, 1.0f};
        return glm::vec3{clip} / clip.w;
    };
    const glm::vec3 forward = camera.orientation * glm::vec3{0.0f, 0.0f, -1.0f};
    const glm::vec3 right = camera.orientation * glm::vec3{1.0f, 0.0f, 0.0f};
    bool shifted = true;
    bool reconstructed = true;
    bool static_identity = true;
    for (const float distance : {0.2f, 5.0f, 300.0f}) {
        const glm::vec3 world = camera.position + forward * distance + right * (0.2f * distance);
        const glm::vec3 a = project(unjittered, world);
        const glm::vec3 b = project(data.view_projection, world);
        shifted = shifted && glm::all(glm::lessThan(glm::abs(glm::vec2{b} - glm::vec2{a} - kJitter), glm::vec2{1e-5f})) &&
                  std::abs(b.z - a.z) < 1e-7f;
        const glm::vec4 h = data.inverse_view_projection * glm::vec4{b, 1.0f};
        reconstructed = reconstructed && glm::length(glm::vec3{h} / h.w - world) < 1e-4f * distance;
        const glm::vec3 previous = project(data.previous_view_projection, world);
        static_identity = static_identity && glm::all(glm::lessThan(glm::abs(previous - b), glm::vec3{1e-5f}));
    }
    c.check(shifted, "the jittered projection moves points by the jitter at every depth, depth unchanged");
    c.check(reconstructed, "the jittered inverse view-projection reconstructs world points");
    c.check(static_identity, "with the camera at rest, the previous view-projection maps each point onto itself");
    FrameData aliased = make_frame_data(camera, 16.0f / 9.0f, SunLight{}, 0.0f);
    apply_temporal_jitter(aliased, kJitter, aliased.view_projection, kJitter);
    c.check(aliased.previous_view_projection == aliased.view_projection,
            "apply_temporal_jitter with the frame's own matrix as the previous one means no motion");

    constexpr std::uint32_t kWidth = 1280;
    constexpr std::uint32_t kHeight = 720;
    bool within = true;
    bool distinct = true;
    bool repeats = true;
    glm::vec2 mean{0.0f};
    for (std::uint32_t i = 0; i < 16; ++i) {
        const glm::vec2 j = temporal_jitter(i, kWidth, kHeight);
        const glm::vec2 pixels = j * glm::vec2{kWidth, kHeight} * 0.5f;
        within = within && std::abs(pixels.x) <= 0.5f && std::abs(pixels.y) <= 0.5f;
        for (std::uint32_t k = 0; k < i; ++k) {
            distinct = distinct && temporal_jitter(k, kWidth, kHeight) != j;
        }
        repeats = repeats && temporal_jitter(i + 16, kWidth, kHeight) == j;
        mean += pixels / 16.0f;
    }
    c.check(within, "temporal jitter stays within half a pixel");
    c.check(distinct && repeats, "temporal jitter cycles through 16 distinct offsets");
    c.check(std::abs(mean.x) < 0.1f && std::abs(mean.y) < 0.1f, "temporal jitter is centred on the pixel");
}

// The resolve pass (taa_resolve.frag) through the production recording, on an 8×4 vertical edge: no history gives
// the current frame exactly; a camera at rest blends the edge with the history; a history shifted by one texel and
// reprojected by that shift (for depth and for the sky) leaves the current frame unchanged; a history far outside
// the neighbourhood is clipped to it; a history behind the previous camera is ignored.
void test_temporal_resolve(const GpuContext& gpu, Checker& c)
{
    log::info("Self test: temporal anti-aliasing resolve");
    // Plain integers rather than a constexpr VkExtent2D: GCC 16 crashed using one inside the lambdas (2026-12-15).
    constexpr std::uint32_t kWidth = 8;
    constexpr std::uint32_t kHeight = 4;
    constexpr std::size_t kPixels = std::size_t{kWidth} * kHeight;
    const VkExtent2D extent{.width = kWidth, .height = kHeight};
    constexpr float kLeft = 0.2f;
    constexpr float kRight = 0.6f;
    constexpr std::uint32_t kEdge = 4;  // the current frame's first right column
    const float weight = temporal_history_weight(4);

    auto cache = PipelineCache::create(gpu, {});
    if (!c.expect(cache, "pipeline cache created")) {
        return;
    }
    auto resolve = TemporalResolve::create(gpu, *cache, VK_FORMAT_R16G16B16A16_SFLOAT);
    const auto color_image = [&](std::string_view name, VkImageUsageFlags usage) {
        return Image::create(gpu, {.format = VK_FORMAT_R16G16B16A16_SFLOAT,
                                   .extent = extent,
                                   .usage = usage,
                                   .debug_name = name});
    };
    auto color = color_image("self-test TAA color", VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                                                        VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    auto shifted_history = color_image("self-test TAA shifted history",
                                       kTemporalHistoryUsage | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    auto bright_history = color_image("self-test TAA bright history",
                                      kTemporalHistoryUsage | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    auto very_bright = color_image("self-test TAA very bright",
                                   kTemporalHistoryUsage | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    auto output = color_image("self-test TAA output", kTemporalHistoryUsage | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    auto depth = Image::create(gpu, {.format = VK_FORMAT_D32_SFLOAT,
                                     .extent = extent,
                                     .usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | kTemporalDepthUsage |
                                              VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                                     .aspect = VK_IMAGE_ASPECT_DEPTH_BIT,
                                     .debug_name = "self-test TAA depth"});
    auto frame_data = Buffer::create(gpu, {.size = sizeof(FrameData),
                                           .usage = VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                           .memory = MemoryUsage::Dynamic,
                                           .debug_name = "self-test TAA frame data"});
    if (!c.expect(resolve, "temporal resolve created") || !c.expect(color, "color image created") ||
        !c.expect(shifted_history, "history image created") || !c.expect(bright_history, "history image created") ||
        !c.expect(very_bright, "very bright image created") || !c.expect(output, "output image created") || !c.expect(depth, "depth image created") ||
        !c.expect(frame_data, "frame data buffer created")) {
        return;
    }

    // Grey RGBA16F texels: column x gets value(x).
    const auto texels = [&](auto value) {
        std::vector<std::uint16_t> out(kPixels * 4);
        for (std::size_t i = 0; i < kPixels; ++i) {
            const float v = value(static_cast<std::uint32_t>(i % kWidth));
            for (std::size_t channel = 0; channel < 4; ++channel) {
                out[i * 4 + channel] = glm::packHalf1x16(channel == 3 ? 1.0f : v);
            }
        }
        return out;
    };
    const std::vector<std::uint16_t> current_texels = texels([](std::uint32_t x) { return x < kEdge ? kLeft : kRight; });
    // The edge one column to the right: where the current frame's column x was, if the camera moved one texel.
    const std::vector<std::uint16_t> shifted_texels =
        texels([](std::uint32_t x) { return x < kEdge + 1 ? kLeft : kRight; });
    const std::vector<std::uint16_t> bright_texels = texels([](std::uint32_t) { return 4.0f; });
    constexpr float kVeryBright = 16384.0f; // near RGBA16F's top (a sun-disk value): must survive the compression
    const std::vector<std::uint16_t> very_bright_texels = texels([](std::uint32_t) { return kVeryBright; });
    UploadBatch upload{gpu};
    upload.add_image(*color, std::as_bytes(std::span{current_texels}));
    upload.add_image(*shifted_history, std::as_bytes(std::span{shifted_texels}));
    upload.add_image(*bright_history, std::as_bytes(std::span{bright_texels}));
    upload.add_image(*very_bright, std::as_bytes(std::span{very_bright_texels}));
    auto uploaded = upload.submit();
    if (!c.expect(uploaded, "TAA inputs uploaded")) {
        return;
    }

    const Camera camera{.position = {0.0f, 0.0f, 0.0f}};
    const float aspect = static_cast<float>(kWidth) / static_cast<float>(kHeight);
    // One texel to the right in NDC: the previous frame saw each point one column further right.
    glm::mat4 one_texel{1.0f};
    one_texel[3][0] = 2.0f / static_cast<float>(kWidth);
    const FrameData still = make_frame_data(camera, aspect, SunLight{}, 0.0f);
    FrameData moved = still;
    moved.previous_view_projection = one_texel * still.view_projection;
    FrameData behind = still;
    behind.previous_view_projection =
        make_frame_data(Camera{.orientation = yaw_pitch_orientation(std::numbers::pi_v<float>, 0.0f)}, aspect,
                        SunLight{}, 0.0f)
            .view_projection;

    // Records one resolve: the color image back to an attachment (as the scene leaves it), depth cleared to
    // `depth_value` and made an attachment, the resolve, then the output copied out.
    const auto run = [&](const FrameData& data, const Image& history, float history_weight, float depth_value,
                         const Image* input = nullptr) {
        const Image& source = input != nullptr ? *input : *color;
        std::array<float, kPixels> values{};
        if (frame_data->write(std::as_bytes(std::span{&data, 1})) != VK_SUCCESS) {
            c.check(false, "frame data written");
            return values;
        }
        const auto record = [&](VkCommandBuffer cmd, VkBuffer dst) {
            testing::test_barrier(cmd, source.handle(), VK_IMAGE_ASPECT_COLOR_BIT,
                                  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                  VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_NONE,
                                  VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                                  VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
            testing::test_barrier(cmd, depth->handle(), VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                                  VK_ACCESS_2_NONE, VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
            const VkClearDepthStencilValue clear{.depth = depth_value};
            const VkImageSubresourceRange range{.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT, .levelCount = 1,
                                                .layerCount = 1};
            vkCmdClearDepthStencilImage(cmd, depth->handle(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clear, 1, &range);
            testing::test_barrier(cmd, depth->handle(), VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                  VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_CLEAR_BIT,
                                  VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                  VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
                                      VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                                  VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
            record_temporal_resolve(cmd, *resolve, source, *depth, history, *output, frame_data->device_address(),
                                    history_weight);
            testing::test_barrier(cmd, output->handle(), VK_IMAGE_ASPECT_COLOR_BIT,
                                  VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                  VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                                  VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_COPY_BIT,
                                  VK_ACCESS_2_TRANSFER_READ_BIT);
            const VkBufferImageCopy region{
                .imageSubresource = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .layerCount = 1},
                .imageExtent = {.width = kWidth, .height = kHeight, .depth = 1},
            };
            vkCmdCopyImageToBuffer(cmd, output->handle(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst, 1, &region);
            // The output is a history image again for the next run: readable, as the tonemap would leave it.
            testing::test_barrier(cmd, output->handle(), VK_IMAGE_ASPECT_COLOR_BIT,
                                  VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                  VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_NONE,
                                  VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_NONE);
        };
        const std::vector<std::byte> result = read_back(gpu, c, kPixels * 4 * sizeof(std::uint16_t), record);
        if (result.size() != kPixels * 4 * sizeof(std::uint16_t)) {
            return values;
        }
        std::array<std::uint16_t, kPixels * 4> halves{};
        std::memcpy(halves.data(), result.data(), result.size());
        for (std::size_t i = 0; i < kPixels; ++i) {
            values[i] = glm::unpackHalf1x16(halves[i * 4]);
        }
        return values;
    };
    // Compares every pixel (red channel: inputs are grey) with its column's expected value; `columns` masks what's
    // checked.
    using Columns = std::array<float, kWidth>;
    const auto matches = [&](const std::array<float, kPixels>& values, const Columns& expected,
                             std::uint32_t columns = 0xFFu) {
        for (std::size_t i = 0; i < kPixels; ++i) {
            const std::size_t x = i % kWidth;
            if ((columns & (1u << x)) == 0) {
                continue;
            }
            const float e = expected[x];
            if (!(std::abs(values[i] - e) <= 2e-3f * std::max(e, 1.0f))) { // NaN fails too
                log::warn("TAA resolve: column {} is {}, expected {}", x, values[i], e);
                return false;
            }
        }
        return true;
    };
    Columns current{};
    for (std::uint32_t x = 0; x < kWidth; ++x) {
        current[x] = x < kEdge ? kLeft : kRight;
    }
    constexpr float kDepth = 0.5f;

    c.check(matches(run(still, *bright_history, 0.0f, kDepth), current),
            "TAA without valid history outputs the current frame");
    // At rest, the edge column blends this frame's right value with the history's left one, in the compressed
    // space c / (1 + c) the shader works in. Its neighbourhood is one left and two right columns: the history is
    // clipped up to mean - 1 standard deviation (the shader's variance clip, kClipSigma = 1).
    const auto compress = [](float v) { return v / (1.0f + v); };
    const float mean = (compress(kLeft) + (2.0f * compress(kRight))) / 3.0f;
    const float mean_squares =
        ((compress(kLeft) * compress(kLeft)) + (2.0f * compress(kRight) * compress(kRight))) / 3.0f;
    const float clipped = std::max(compress(kLeft), mean - std::sqrt(mean_squares - (mean * mean)));
    const float blended_c = glm::mix(compress(kRight), clipped, weight);
    const float blended = blended_c / (1.0f - blended_c);
    Columns at_rest = current;
    at_rest[kEdge] = blended;
    c.check(matches(run(still, *shifted_history, weight, kDepth), at_rest),
            "TAA at rest blends the history into the current frame");
    c.check(matches(run(moved, *shifted_history, weight, kDepth), current),
            "TAA reprojects the history by camera motion (surfaces)");
    c.check(matches(run(moved, *shifted_history, weight, 0.0f), current),
            "TAA reprojects the history by camera motion (sky, depth 0)");
    // Columns whose 3×3 neighbourhood is uniform clip the bright history to exactly their own value.
    c.check(matches(run(still, *bright_history, weight, kDepth), current, 0b11100111u),
            "TAA clips the history to the current neighbourhood");
    c.check(matches(run(behind, *bright_history, weight, kDepth), current),
            "TAA ignores history behind the previous camera");
    Columns very_bright_columns{};
    very_bright_columns.fill(kVeryBright);
    c.check(matches(run(still, *very_bright, weight, kDepth, &*very_bright), very_bright_columns),
            "TAA keeps very bright HDR values through its colour compression");
}

// The resolve with object motion vectors (PLAN 10.2k slice 3), on a 16×4 image whose rows are all alike: each case
// gives per column this frame's colour, the history, this frame's and the previous frame's motion texels, and
// where the resolve must fetch each column's history (or that it must reject it). A CPU copy of the resolve
// (neighbourhood variance clip, compressed blend, bilinear history) turns that into the expected image, and every
// case also names the failure it guards against (a wrong mapping), which must give a clearly different image on its
// key columns: so no case passes vacuously.
void test_temporal_resolve_motion(const GpuContext& gpu, Checker& c)
{
    log::info("Self test: temporal anti-aliasing resolve with object motion vectors");
    constexpr std::uint32_t kWidth = 16;
    constexpr std::uint32_t kHeight = 4;
    constexpr std::size_t kPixels = std::size_t{kWidth} * kHeight;
    const VkExtent2D extent{.width = kWidth, .height = kHeight};
    const float weight = temporal_history_weight(4);
    using Columns = std::array<float, kWidth>;
    using MotionColumns = std::array<glm::vec4, kWidth>;
    // Per column: the history texel (in texel units, centre x + 0.5) to fetch, or none: rejected.
    using Mapping = std::array<std::optional<float>, kWidth>;

    auto cache = PipelineCache::create(gpu, {});
    if (!c.expect(cache, "pipeline cache created")) {
        return;
    }
    auto resolve = TemporalResolve::create(gpu, *cache, VK_FORMAT_R16G16B16A16_SFLOAT);
    const auto image = [&](std::string_view name, VkImageUsageFlags usage) {
        return Image::create(gpu, {.format = VK_FORMAT_R16G16B16A16_SFLOAT,
                                   .extent = extent,
                                   .usage = usage,
                                   .debug_name = name});
    };
    auto color = image("self-test TAA motion color", VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                                                         VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    auto history = image("self-test TAA motion history", kTemporalHistoryUsage | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    auto motion = image("self-test TAA motion now", kMotionVectorUsage | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    auto previous_motion =
        image("self-test TAA motion previous", kMotionVectorUsage | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
    auto output = image("self-test TAA motion output", kTemporalHistoryUsage | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    auto depth = Image::create(gpu, {.format = VK_FORMAT_D32_SFLOAT,
                                     .extent = extent,
                                     .usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | kTemporalDepthUsage |
                                              VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                                     .aspect = VK_IMAGE_ASPECT_DEPTH_BIT,
                                     .debug_name = "self-test TAA motion depth"});
    auto frame_data = Buffer::create(gpu, {.size = sizeof(FrameData),
                                           .usage = VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                           .memory = MemoryUsage::Dynamic,
                                           .debug_name = "self-test TAA motion frame data"});
    if (!c.expect(resolve, "temporal resolve created") || !c.expect(color, "color image created") ||
        !c.expect(history, "history image created") || !c.expect(motion, "motion image created") ||
        !c.expect(previous_motion, "previous motion image created") || !c.expect(output, "output image created") ||
        !c.expect(depth, "depth image created") || !c.expect(frame_data, "frame data buffer created")) {
        return;
    }

    const auto half = [](float v) { return glm::unpackHalf1x16(glm::packHalf1x16(v)); };
    const auto grey_texels = [&](const Columns& columns) {
        std::vector<std::uint16_t> out(kPixels * 4);
        for (std::size_t i = 0; i < kPixels; ++i) {
            for (std::size_t channel = 0; channel < 4; ++channel) {
                out[i * 4 + channel] = glm::packHalf1x16(channel == 3 ? 1.0f : columns[i % kWidth]);
            }
        }
        return out;
    };
    const auto motion_texels = [&](const MotionColumns& columns) {
        std::vector<std::uint16_t> out(kPixels * 4);
        for (std::size_t i = 0; i < kPixels; ++i) {
            for (glm::length_t channel = 0; channel < 4; ++channel) {
                out[(i * 4) + static_cast<std::size_t>(channel)] = glm::packHalf1x16(columns[i % kWidth][channel]);
            }
        }
        return out;
    };

    // This frame: alternating columns, so every neighbourhood has a spread and the clip box is not a point. The
    // history: a ramp across it, so fetching from a different column gives a different (clipped) value.
    Columns current{};
    Columns ramp{};
    for (std::uint32_t x = 0; x < kWidth; ++x) {
        current[x] = half(x % 2 == 0 ? 0.3f : 0.5f);
        ramp[x] = half(0.2f + (0.03f * static_cast<float>(x)));
    }
    const auto compress = [](float v) { return v / (1.0f + v); };
    // The CPU resolve of one row (taa_resolve.frag's clip and blend).
    const auto reference = [&](const Mapping& mapping) {
        Columns out{};
        for (std::uint32_t x = 0; x < kWidth; ++x) {
            if (!mapping[x]) {
                out[x] = current[x];
                continue;
            }
            float lo = 1.0f;
            float hi = 0.0f;
            float sum = 0.0f;
            float sum_squares = 0.0f;
            for (int dx = -1; dx <= 1; ++dx) {
                const float v = compress(current[static_cast<std::size_t>(
                    std::clamp(static_cast<int>(x) + dx, 0, static_cast<int>(kWidth) - 1))]);
                lo = std::min(lo, v);
                hi = std::max(hi, v);
                sum += 3.0f * v; // three rows alike
                sum_squares += 3.0f * v * v;
            }
            const float mean = sum / 9.0f;
            const float sigma = std::sqrt(std::max((sum_squares / 9.0f) - (mean * mean), 0.0f));
            const float box_lo = std::clamp(mean - sigma, lo, hi);
            const float box_hi = std::clamp(mean + sigma, lo, hi);
            // Bilinear, clamped to the edge, at texel coordinate *mapping[x] (centre of texel i is i + 0.5).
            const float t = *mapping[x] - 0.5f;
            const float i0 = std::floor(t);
            const float fraction = t - i0;
            const auto texel = [&](float i) {
                return ramp[static_cast<std::size_t>(std::clamp(static_cast<int>(i), 0, static_cast<int>(kWidth) - 1))];
            };
            const float fetched = glm::mix(texel(i0), texel(i0 + 1.0f), fraction);
            const float previous = std::clamp(compress(fetched), box_lo, box_hi);
            const float blended = glm::mix(compress(current[x]), previous, weight);
            out[x] = blended / (1.0f - blended);
        }
        return out;
    };

    const Camera camera{};
    const FrameData still = make_frame_data(camera, static_cast<float>(kWidth) / kHeight, SunLight{}, 0.0f);
    // The previous camera saw every point half a texel further right: static pixels fetch at x + 0.5 + 0.5.
    FrameData half_texel = still;
    glm::mat4 shift{1.0f};
    shift[3][0] = 1.0f / static_cast<float>(kWidth);
    half_texel.previous_view_projection = shift * still.view_projection;
    // Jitter: the previous frame's half a pixel right of this frame's, so its motion image is read one texel right.
    FrameData jittered = still;
    jittered.jitter = glm::vec4{-0.5f, 0.0f, 0.5f, 0.0f} * (2.0f / static_cast<float>(kWidth));

    // The motion images always hold `now` and `before`; the resolve is given each only when that frame drew motion
    // vectors (`now_drawn`, `before_drawn`), so an image it isn't given may hold anything (stale coverage).
    const auto run = [&](const FrameData& data, const MotionColumns& now, bool now_drawn, const MotionColumns& before,
                         bool before_drawn) {
        Columns values{};
        if (frame_data->write(std::as_bytes(std::span{&data, 1})) != VK_SUCCESS) {
            c.check(false, "frame data written");
            return values;
        }
        const std::vector<std::uint16_t> color_texels = grey_texels(current);
        const std::vector<std::uint16_t> history_texels = grey_texels(ramp);
        const std::vector<std::uint16_t> now_texels = motion_texels(now);
        const std::vector<std::uint16_t> before_texels = motion_texels(before);
        UploadBatch upload{gpu};
        upload.add_image(*color, std::as_bytes(std::span{color_texels}));
        upload.add_image(*history, std::as_bytes(std::span{history_texels}));
        upload.add_image(*motion, std::as_bytes(std::span{now_texels}));
        upload.add_image(*previous_motion, std::as_bytes(std::span{before_texels}));
        if (auto uploaded = upload.submit(); !uploaded) {
            c.check(false, "TAA motion inputs uploaded");
            return values;
        }
        const auto record = [&](VkCommandBuffer cmd, VkBuffer dst) {
            testing::test_barrier(cmd, color->handle(), VK_IMAGE_ASPECT_COLOR_BIT,
                                  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                  VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_NONE,
                                  VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                                  VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
            testing::test_barrier(cmd, depth->handle(), VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                                  VK_ACCESS_2_NONE, VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
            const VkClearDepthStencilValue clear{.depth = 0.5f};
            const VkImageSubresourceRange range{.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT, .levelCount = 1,
                                                .layerCount = 1};
            vkCmdClearDepthStencilImage(cmd, depth->handle(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clear, 1, &range);
            testing::test_barrier(cmd, depth->handle(), VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                  VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_CLEAR_BIT,
                                  VK_ACCESS_2_TRANSFER_WRITE_BIT,
                                  VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
                                      VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                                  VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
            record_temporal_resolve(cmd, *resolve, *color, *depth, *history, *output, frame_data->device_address(),
                                    weight, now_drawn ? &*motion : nullptr,
                                    before_drawn ? &*previous_motion : nullptr);
            testing::test_barrier(cmd, output->handle(), VK_IMAGE_ASPECT_COLOR_BIT,
                                  VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                  VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                                  VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT, VK_PIPELINE_STAGE_2_COPY_BIT,
                                  VK_ACCESS_2_TRANSFER_READ_BIT);
            const VkBufferImageCopy region{
                .imageSubresource = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .layerCount = 1},
                .imageExtent = {.width = kWidth, .height = kHeight, .depth = 1},
            };
            vkCmdCopyImageToBuffer(cmd, output->handle(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst, 1, &region);
        };
        const std::vector<std::byte> result = read_back(gpu, c, kPixels * 4 * sizeof(std::uint16_t), record);
        if (result.size() != kPixels * 4 * sizeof(std::uint16_t)) {
            values.fill(std::numeric_limits<float>::quiet_NaN());
            return values;
        }
        std::array<std::uint16_t, kPixels * 4> halves{};
        std::memcpy(halves.data(), result.data(), result.size());
        bool rows_alike = true;
        for (std::size_t i = 0; i < kPixels; ++i) {
            if (i < kWidth) {
                values[i] = glm::unpackHalf1x16(halves[i * 4]);
            } else {
                // Bit-identical, compared as the stored halves: alike inputs, so the very same output.
                rows_alike = rows_alike && halves[i * 4] == halves[(i % kWidth) * 4];
            }
        }
        if (!rows_alike) {
            values.fill(std::numeric_limits<float>::quiet_NaN()); // the rows' inputs are alike: so are their outputs
        }
        return values;
    };

    // Motion texels: a dynamic object `id` with motion `rg` (pixels) and own motion `own` (pixels, or a sentinel).
    const auto object = [](float rg, float own, float id) { return glm::vec4{rg, 0.0f, own, id}; };
    const auto columns_of = [](std::initializer_list<std::pair<std::uint32_t, glm::vec4>> texels) {
        MotionColumns out{};
        out.fill(glm::vec4{0.0f});
        for (const auto& [x, texel] : texels) {
            out[x] = texel;
        }
        return out;
    };
    const auto span_of = [](MotionColumns& out, std::uint32_t first, std::uint32_t last, glm::vec4 texel) {
        for (std::uint32_t x = first; x <= last; ++x) {
            out[x] = texel;
        }
    };
    MotionColumns empty{};
    empty.fill(glm::vec4{0.0f});
    // Every column fetching its own texel: the camera reprojection of a still camera.
    Mapping identity{};
    for (std::uint32_t x = 0; x < kWidth; ++x) {
        identity[x] = static_cast<float>(x) + 0.5f;
    }
    const auto with = [&](Mapping base, std::initializer_list<std::pair<std::uint32_t, std::optional<float>>> changes) {
        for (const auto& [x, fetch] : changes) {
            base[x] = fetch;
        }
        return base;
    };
    const auto at = [](std::uint32_t texel) { return std::optional<float>{static_cast<float>(texel) + 0.5f}; };
    constexpr std::optional<float> kReject;

    struct Case {
        std::string_view what;
        const FrameData* data;
        MotionColumns now{};
        MotionColumns before{};
        Mapping expected;
        Mapping wrong;        // the failure the case guards against
        std::uint32_t key;    // columns (bit mask) where `wrong` must differ clearly from `expected`
        bool now_drawn = true;    // this frame drew motion vectors; else the resolve gets none and `now` is stale
        bool before_drawn = true; // the previous frame did; else likewise for `before`
    };
    std::vector<Case> cases;

    { // An object moving one texel right reads its history one texel left; the texel it left rejects; the one
      // just ahead of it keeps its own (camera) history.
        MotionColumns now = empty;
        MotionColumns before = empty;
        span_of(now, 6, 8, object(1.0f, 1.0f, 1.0f));
        span_of(before, 5, 7, object(1.0f, 1.0f, 1.0f));
        cases.push_back({.what = "TAA motion: a moving object accumulates from its previous place, the pixel it "
                                 "uncovers rejects, the pixel ahead keeps its history",
                         .data = &still, .now = now, .before = before,
                         .expected = with(identity, {{5, kReject}, {6, at(5)}, {7, at(6)}, {8, at(7)}}),
                         .wrong = identity, .key = 0b1'1110'0000u});
        cases.push_back({.what = "TAA motion: dynamic pixels use the history (not rejected)",
                         .data = &still, .now = now, .before = before,
                         .expected = with(identity, {{5, kReject}, {6, at(5)}, {7, at(6)}, {8, at(7)}}),
                         .wrong = with(identity, {{5, kReject}, {6, kReject}, {7, kReject}, {8, kReject}}),
                         .key = 0b1'1100'0000u});
    }
    { // The first frame of a motion: its previous texels hold the still object (own motion 0), so the pixel it
      // uncovers keeps its history (the accepted limit, left to the clip).
        MotionColumns now = empty;
        MotionColumns before = empty;
        span_of(now, 6, 8, object(1.0f, 1.0f, 1.0f));
        span_of(before, 5, 7, object(0.0f, 0.0f, 1.0f));
        cases.push_back({.what = "TAA motion: on a motion's first frame the uncovered pixel keeps its history "
                                 "(accepted limit)",
                         .data = &still, .now = now, .before = before,
                         .expected = with(identity, {{6, at(5)}, {7, at(6)}, {8, at(7)}}),
                         .wrong = with(identity, {{5, kReject}, {6, at(5)}, {7, at(6)}, {8, at(7)}}),
                         .key = 0b10'0000u});
    }
    { // A static occluder (column 7, never in the motion image) in front of the moving object keeps its history.
        const MotionColumns now = columns_of({{6, object(1.0f, 1.0f, 1.0f)}, {8, object(1.0f, 1.0f, 1.0f)}});
        const MotionColumns before = columns_of({{5, object(1.0f, 1.0f, 1.0f)}, {6, object(1.0f, 1.0f, 1.0f)}});
        cases.push_back({.what = "TAA motion: a static occluder in front of a moving object keeps its history",
                         .data = &still, .now = now, .before = before,
                         .expected = with(identity, {{5, kReject}, {6, at(5)}, {8, at(7)}}),
                         .wrong = with(identity, {{5, kReject}, {6, at(5)}, {7, kReject}, {8, at(7)}}),
                         .key = 0b1000'0000u});
    }
    { // A still dynamic object (id 1) uncovered by a moving one (id 2) vacating its pixels rejects there, while the
      // moving object's own pixels accumulate.
        MotionColumns now = empty;
        MotionColumns before = empty;
        span_of(now, 2, 12, object(0.0f, 0.0f, 1.0f));
        span_of(before, 2, 12, object(0.0f, 0.0f, 1.0f));
        span_of(now, 6, 8, object(1.0f, 1.0f, 2.0f));
        span_of(before, 5, 7, object(1.0f, 1.0f, 2.0f));
        cases.push_back({.what = "TAA motion: a still dynamic object uncovered by a moving one rejects there",
                         .data = &still, .now = now, .before = before,
                         .expected = with(identity, {{5, kReject}, {6, at(5)}, {7, at(6)}, {8, at(7)}}),
                         .wrong = with(identity, {{6, at(5)}, {7, at(6)}, {8, at(7)}}), .key = 0b10'0000u});
    }
    { // A moving object (id 2, moving left) emerging from behind a still dynamic one (id 1, columns 8-12).
        MotionColumns now = empty;
        MotionColumns before = empty;
        span_of(now, 5, 7, object(-1.0f, 1.0f, 2.0f));
        span_of(before, 6, 7, object(-1.0f, 1.0f, 2.0f));
        span_of(now, 8, 12, object(0.0f, 0.0f, 1.0f));
        span_of(before, 8, 12, object(0.0f, 0.0f, 1.0f));
        cases.push_back({.what = "TAA motion: a moving object emerging from behind a still dynamic one rejects there",
                         .data = &still, .now = now, .before = before,
                         .expected = with(identity, {{5, at(6)}, {6, at(7)}, {7, kReject}}),
                         .wrong = with(identity, {{5, at(6)}, {6, at(7)}, {7, at(8)}}), .key = 0b1000'0000u});
    }
    { // Equal speeds, opposite directions: a front object (id 2) moving left reveals one behind it (id 1) moving
      // right. Their own motions are equal (1 pixel): only the identities tell the revealed pixels apart.
        MotionColumns now = empty;
        MotionColumns before = empty;
        span_of(now, 4, 6, object(-1.0f, 1.0f, 2.0f));
        span_of(before, 5, 7, object(-1.0f, 1.0f, 2.0f));
        span_of(now, 7, 11, object(1.0f, 1.0f, 1.0f));
        span_of(before, 8, 10, object(1.0f, 1.0f, 1.0f));
        const Mapping expected = with(identity, {{4, at(5)}, {5, at(6)}, {6, at(7)}, {7, kReject}, {8, kReject},
                                                 {9, at(8)}, {10, at(9)}, {11, at(10)}});
        cases.push_back({.what = "TAA motion: objects crossing at equal speed reject the revealed pixels (identity)",
                         .data = &still, .now = now, .before = before, .expected = expected,
                         .wrong = with(expected, {{7, at(6)}, {8, at(7)}}), .key = 0b1'1000'0000u});
    }
    { // A dynamic pixel whose previous position wasn't drawn (behind the previous camera) rejects.
        const MotionColumns now = columns_of({{6, object(0.0f, kMotionInvalid, 1.0f)}});
        cases.push_back({.what = "TAA motion: a dynamic pixel with an invalid previous projection rejects",
                         .data = &still, .now = now, .before = empty,
                         .expected = with(identity, {{6, kReject}}), .wrong = identity, .key = 0b100'0000u});
    }
    { // The camera moved half a texel: static column 5 fetches between texels 5 and 6, and texel 6 held a moving
      // object: rejected, though the texel it is centred on did not.
        const MotionColumns before = columns_of({{6, object(1.0f, 1.0f, 1.0f)}});
        Mapping expected{};
        for (std::uint32_t x = 0; x < kWidth; ++x) {
            expected[x] = static_cast<float>(x) + 1.0f; // halfway between texels x and x + 1
        }
        expected[5] = kReject;
        expected[6] = kReject;
        Mapping wrong = expected;
        wrong[5] = 6.0f;
        cases.push_back({.what = "TAA motion: a history footprint touching a moving object's texel only through "
                                 "bilinear filtering rejects",
                         .data = &half_texel, .now = empty, .before = before, .expected = expected, .wrong = wrong,
                         .key = 0b10'0000u});
    }
    { // A still dynamic object under alternating jitter: its rim texels shift between frames, but it didn't move,
      // so the background next to it keeps its history.
        MotionColumns now = empty;
        span_of(now, 6, 8, object(0.0f, 0.0f, 1.0f));
        cases.push_back({.what = "TAA motion: around a still dynamic object under alternating jitter the "
                                 "background keeps its history",
                         .data = &jittered, .now = now, .before = now, .expected = identity,
                         .wrong = with(identity, {{5, kReject}, {9, kReject}}), .key = 0b10'0010'0000u});
    }
    { // A still dynamic object under a translating camera (parallax against the distant background): it moved on
      // screen (one pixel left), the background didn't. Column 9's history is where the object was, but the object
      // itself didn't move (own motion 0): kept.
        MotionColumns now = empty;
        MotionColumns before = empty;
        span_of(now, 6, 8, object(-1.0f, 0.0f, 1.0f));
        span_of(before, 7, 9, object(-1.0f, 0.0f, 1.0f));
        cases.push_back({.what = "TAA motion: under a translating camera the background next to a still dynamic "
                                 "object keeps its history",
                         .data = &still, .now = now, .before = before,
                         .expected = with(identity, {{6, at(7)}, {7, at(8)}, {8, at(9)}}),
                         .wrong = with(identity, {{6, at(7)}, {7, at(8)}, {8, at(9)}, {9, kReject}}),
                         .key = 0b10'0000'0000u});
    }
    { // The previous motion image is read where the previous frame's jitter put it: one texel right here.
        const MotionColumns before = columns_of({{5, object(1.0f, 1.0f, 1.0f)}});
        cases.push_back({.what = "TAA motion: the previous coverage is read shifted by the jitter difference",
                         .data = &jittered, .now = empty, .before = before,
                         .expected = with(identity, {{4, kReject}}), .wrong = with(identity, {{5, kReject}}),
                         .key = 0b11'0000u});
    }
    { // Only this frame drew motion vectors: the previous image holds stale moving coverage from an older frame
      // (as a skipped pass leaves it), which neither test may consult.
        const MotionColumns now = columns_of({{6, object(1.0f, 1.0f, 2.0f)}});
        const MotionColumns stale = columns_of({{5, object(1.0f, 1.0f, 1.0f)}, {6, object(1.0f, 1.0f, 1.0f)}});
        cases.push_back({.what = "TAA motion: without the previous frame's flag, stale coverage rejects nothing",
                         .data = &still, .now = now, .before = stale,
                         .expected = with(identity, {{6, at(5)}}),
                         .wrong = with(identity, {{5, kReject}, {6, kReject}}), .key = 0b110'0000u,
                         .before_drawn = false});
        // Neither frame drew any: the slice-1 resolve, whatever both images hold.
        cases.push_back({.what = "TAA motion: with neither flag set the resolve is the camera-only one",
                         .data = &still, .now = now, .before = stale, .expected = identity,
                         .wrong = with(identity, {{5, kReject}, {6, at(5)}}), .key = 0b110'0000u,
                         .now_drawn = false, .before_drawn = false});
    }

    const auto close = [](float value, float expected) {
        return std::abs(value - expected) <= 2e-3f * std::max(expected, 1.0f); // NaN fails too
    };
    for (const Case& test : cases) {
        const Columns expected = reference(test.expected);
        const Columns wrong = reference(test.wrong);
        bool discriminating = true;
        for (std::uint32_t x = 0; x < kWidth; ++x) {
            if ((test.key & (1u << x)) != 0 && std::abs(expected[x] - wrong[x]) < 1e-2f) {
                log::warn("TAA motion case: column {} expected {} but the wrong mapping gives {} too", x, expected[x],
                          wrong[x]);
                discriminating = false;
            }
        }
        const Columns values = run(*test.data, test.now, test.now_drawn, test.before, test.before_drawn);
        bool ok = discriminating;
        for (std::uint32_t x = 0; x < kWidth; ++x) {
            if (!close(values[x], expected[x])) {
                log::warn("TAA motion: column {} is {}, expected {}", x, values[x], expected[x]);
                ok = false;
            }
        }
        c.check(ok, test.what);
    }
}

// CPU copy of sky_radiance() in sky.glsl.
glm::vec3 sky_radiance_reference(glm::vec3 dir)
{
    constexpr glm::vec3 kZenith{0.10f, 0.25f, 0.80f};
    constexpr glm::vec3 kHorizon{0.70f, 0.80f, 1.00f};
    constexpr glm::vec3 kGround{0.12f, 0.10f, 0.09f};
    const float up = dir.y;
    return up >= 0.0f ? glm::mix(kHorizon, kZenith, std::sqrt(up))
                      : glm::mix(kHorizon, kGround, std::sqrt(std::min(-up * 4.0f, 1.0f)));
}

// Skybox vs the analytic environment. The cube (256²) is bilinearly filtered, which rounds off the sky gradient's
// two slope discontinuities (F-021): the sqrt at the horizon (8% right at it) and the ground blend saturating 14.5°
// below it (2.2% there, on small values). Everywhere else the error is below 1%; the environment test checks the
// cube's texels themselves to 2e-3. Pixels within ~1.2° of the horizon get their own, looser tolerance (still on
// every channel) instead of loosening it for all pixels.
constexpr float kSkyTolerance = 3e-2f;
constexpr float kSkyHorizonBand = 0.02f;     // |dir.y| below this is near the horizon
constexpr float kSkyHorizonTolerance = 0.12f;

// CPU copy of cube_direction() in cube.glsl (Vulkan's cube face table): unnormalized direction through `st` of `face`.
glm::vec3 cube_direction_reference(std::uint32_t face, glm::vec2 st)
{
    switch (face) {
    case 0: return {1.0f, -st.y, -st.x};
    case 1: return {-1.0f, -st.y, st.x};
    case 2: return {st.x, 1.0f, st.y};
    case 3: return {st.x, -1.0f, -st.y};
    case 4: return {st.x, -st.y, 1.0f};
    default: return {-st.x, -st.y, -1.0f};
    }
}

// CPU copy of environment.glsl: the sky gradient plus the workshop panels.
struct PanelReference {
    glm::vec3 centre;
    glm::vec3 up_hint;
    glm::vec2 half_size;
    float softness;
    glm::vec3 radiance;
};
constexpr std::array kPanelsReference{
    PanelReference{.centre = {0.15f, 1.0f, 0.35f},
                   .up_hint = {0.0f, 0.0f, -1.0f},
                   .half_size = {0.55f, 0.35f},
                   .softness = 0.12f,
                   .radiance = {3.2f, 3.1f, 2.9f}},
    PanelReference{.centre = {-1.0f, 0.3f, -0.25f},
                   .up_hint = {0.0f, 1.0f, 0.0f},
                   .half_size = {0.30f, 0.45f},
                   .softness = 0.06f,
                   .radiance = {2.0f, 2.3f, 2.8f}},
    PanelReference{.centre = {0.8f, 0.12f, -1.0f},
                   .up_hint = {0.0f, 1.0f, 0.0f},
                   .half_size = {0.30f, 0.06f},
                   .softness = 0.04f,
                   .radiance = {3.5f, 2.6f, 1.6f}},
};

float panel_coverage_reference(const PanelReference& p, glm::vec3 dir)
{
    const glm::vec3 c = glm::normalize(p.centre);
    const float along = glm::dot(dir, c);
    if (along <= 0.0f) {
        return 0.0f;
    }
    const glm::vec3 right = glm::normalize(glm::cross(p.up_hint, c));
    const glm::vec3 up = glm::cross(c, right);
    const glm::vec2 q = glm::abs(glm::vec2{glm::dot(dir, right), glm::dot(dir, up)} / along);
    const glm::vec2 inside = 1.0f - glm::smoothstep(p.half_size - p.softness, p.half_size, q);
    return inside.x * inside.y;
}

glm::vec3 environment_reference(glm::vec3 dir)
{
    glm::vec3 radiance = sky_radiance_reference(dir);
    for (const PanelReference& panel : kPanelsReference) {
        radiance = glm::mix(radiance, panel.radiance, panel_coverage_reference(panel, dir));
    }
    return radiance;
}

// World-space view direction through `ndc`, unprojected as sky.frag does.
glm::vec3 view_direction_reference(const FrameData& frame, glm::vec2 ndc)
{
    const glm::vec4 near_point = frame.inverse_view_projection * glm::vec4{ndc, 1.0f, 1.0f};
    return glm::normalize(glm::vec3{near_point} / near_point.w - glm::vec3{frame.camera_position});
}

// CPU copy of lattice_noise.glsl: PCG3D lattice hash and value noise.
glm::uvec3 lattice_hash_reference(glm::uvec3 v)
{
    v = v * 1664525u + 1013904223u;
    v.x += v.y * v.z;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    v ^= v >> 16u;
    v.x += v.y * v.z;
    v.y += v.z * v.x;
    v.z += v.x * v.y;
    return v;
}

float lattice_value_reference(glm::ivec3 cell)
{
    return static_cast<float>(lattice_hash_reference(glm::uvec3{cell}).x >> 8u) * (1.0f / 16777216.0f);
}

float lattice_noise2_reference(glm::vec2 p)
{
    const glm::vec2 cell = glm::floor(p);
    const glm::ivec2 i{cell};
    const glm::vec2 f = p - cell;
    const glm::vec2 u = f * f * (3.0f - 2.0f * f);
    const auto at = [&](int x, int y) { return lattice_value_reference(glm::ivec3{i + glm::ivec2{x, y}, 0}); };
    return glm::mix(glm::mix(at(0, 0), at(1, 0), u.x), glm::mix(at(0, 1), at(1, 1), u.x), u.y);
}

// CPU copy of sky_background_radiance() in sky.glsl: the visible gradient, horizon colour below the horizon.
glm::vec3 sky_background_reference(glm::vec3 dir)
{
    constexpr glm::vec3 kVisibleZenith{0.015f, 0.10f, 0.62f};
    constexpr glm::vec3 kVisibleHorizon{0.30f, 0.62f, 1.30f};
    return glm::mix(kVisibleHorizon, kVisibleZenith, std::sqrt(std::max(dir.y, 0.0f)));
}

// CPU copy of sky_clouds.glsl: its constants under the same names, the cloud deck below, high clouds above, horizon haze.
namespace clouds {
constexpr glm::vec2 kCloudWind{0.012f, 0.005f};
constexpr glm::vec2 kCloudEvolve{-0.012f, 0.02f};
constexpr glm::mat2 kCloudOctave{1.6f, 1.2f, -1.2f, 1.6f};
constexpr float kDeckWarp = 0.9f;
constexpr float kDeckWarpScale = 0.55f;
constexpr float kCloudMinDetail = 0.004f;
constexpr glm::vec3 kCloudHaze{0.62f, 0.90f, 1.40f};
constexpr int kCloudPuffOctaves = 3;
constexpr float kCloudPuffScale = 3.1f;
constexpr float kCloudPuffMean = 0.3f;
constexpr float kCloudPuffStrength = 0.40f;
constexpr float kCloudPuffMax = 0.7f;
constexpr float kCloudPuffFade = 3.0f;
constexpr float kCloudPuffMinimum = 0.01f;
constexpr float kCloudSunStep = 0.13f;
constexpr float kCloudRelief = 2.2f;
constexpr float kCloudLight = 0.56f;
constexpr float kDeckScale = 1.7f;
constexpr float kDeckFade = 6.0f;
constexpr float kDeckLevel = 0.60f;
constexpr float kDeckDepth = 0.36f;
constexpr float kDeckHeight = 0.14f;
constexpr int kDeckSteps = 8;
constexpr int kDeckMarchOctaves = 2;
constexpr float kDeckSoftness = 0.34f;
constexpr glm::vec3 kDeckGap{0.025f, 0.14f, 0.62f};
constexpr glm::vec3 kDeckShadow{0.46f, 0.66f, 1.12f};
constexpr glm::vec3 kDeckLit{2.30f, 2.32f, 2.40f};
constexpr float kHighScale = 1.0f;
constexpr float kHighFade = 4.0f;
constexpr float kHighCoverageLow = 0.55f;
constexpr float kHighCoverageHigh = 0.66f;
constexpr float kHighCoreWidth = 0.3f;
constexpr glm::vec3 kHighShadow{0.48f, 0.66f, 1.10f};
constexpr glm::vec3 kHighLit{3.00f, 2.95f, 2.90f};
constexpr float kHazeHeight = 0.03f;

float base(glm::vec2 p)
{
    return ((2.0f * lattice_noise2_reference(p)) +
            lattice_noise2_reference((kCloudOctave * p) + glm::vec2{17.3f, 11.1f})) /
           3.0f;
}

float puff_density(glm::vec2 p, float puff_strength, int octaves, float time)
{
    float puffs = 0.0f;
    if (puff_strength > kCloudPuffMinimum) {
        float weight = 0.55f;
        glm::vec2 q =
            (kCloudOctave * p * (0.5f * kCloudPuffScale)) + glm::vec2{5.2f, 8.7f} + (kCloudEvolve * time);
        for (int o = 0; o < octaves; ++o) {
            puffs += weight * (std::abs((2.0f * lattice_noise2_reference(q)) - 1.0f) - kCloudPuffMean);
            q = (kCloudOctave * q) + glm::vec2{17.3f, 11.1f};
            weight *= 0.5f;
        }
    }
    return puff_strength * puffs;
}

float density(glm::vec2 p, float puff_strength, int octaves, float time)
{
    return base(p) + puff_density(p, puff_strength, octaves, time);
}

float puff_strength(float distance)
{
    const float fade = distance / kCloudPuffFade;
    return kCloudPuffStrength * std::exp(-fade * fade);
}

float light(glm::vec2 p, float density_here, float puffs, glm::vec2 sun_xz, float time)
{
    const float toward_sun = density(p + (kCloudSunStep * sun_xz), puffs, kCloudPuffOctaves, time);
    return std::clamp(kCloudLight + (kCloudRelief * (density_here - toward_sun)), 0.0f, 1.0f);
}

glm::vec3 deck(glm::vec2 plane, float distance, glm::vec2 sun_xz, float time)
{
    const float puffs = puff_strength(distance);
    const glm::vec2 bend_point = (plane + (kCloudWind * time)) * kDeckScale * kDeckWarpScale;
    const glm::vec2 bend{lattice_noise2_reference(bend_point + glm::vec2{3.7f, 41.9f}),
                         lattice_noise2_reference(bend_point + glm::vec2{29.3f, 7.1f})};
    const glm::vec2 drift = (kCloudWind * time) + ((bend - 0.5f) * (kDeckWarp / kDeckScale));
    float height = 1.0f;
    float previous = -1.0f;
    float nearest = -1.0f;
    for (int i = 0; i <= kDeckSteps; ++i) {
        const float ray = 1.0f - (static_cast<float>(i) / static_cast<float>(kDeckSteps));
        const glm::vec2 p = ((plane * (1.0f - (kDeckHeight * ray))) + drift) * kDeckScale;
        float marched = base(p) + (kCloudPuffMax * puffs);
        if (((marched - kDeckLevel) / kDeckDepth) - ray > -kDeckSoftness) {
            marched += puff_density(p, puffs, kDeckMarchOctaves, time) - (kCloudPuffMax * puffs);
        }
        const float over = ((marched - kDeckLevel) / kDeckDepth) - ray;
        if (over > nearest) {
            nearest = over;
            height = ray;
        }
        if (over >= 0.0f) {
            if (i > 0) {
                height = ray + (over / (over - previous) / static_cast<float>(kDeckSteps));
            }
            break;
        }
        previous = over;
    }
    const float coverage = glm::smoothstep(-kDeckSoftness, 0.0f, nearest);
    if (coverage <= 0.0f) {
        return kDeckGap;
    }
    const glm::vec2 p = ((plane * (1.0f - (kDeckHeight * height))) + drift) * kDeckScale;
    const float lit = light(p, density(p, puffs, kCloudPuffOctaves, time), puffs, sun_xz, time) *
                      (0.6f + (0.4f * height));
    return glm::mix(kDeckGap, glm::mix(kDeckShadow, kDeckLit, lit), coverage);
}
} // namespace clouds

glm::vec3 visible_sky_reference(glm::vec3 dir, glm::vec3 open_sky, glm::vec3 sun_dir, float time)
{
    using namespace clouds;
    const glm::vec2 xz{dir.x, dir.z};
    const glm::vec2 sun_xz{sun_dir.x, sun_dir.z};
    glm::vec3 radiance;
    if (dir.y > 0.0f) {
        const float distance = 1.0f / dir.y;
        const float detail = std::exp(-distance / kHighFade);
        radiance = open_sky;
        if (detail > kCloudMinDetail) {
            const glm::vec2 p = ((xz * distance) + (kCloudWind * time)) * kHighScale;
            const float puffs = puff_strength(distance);
            const float here = density(p, puffs, kCloudPuffOctaves, time);
            const float coverage = glm::smoothstep(kHighCoverageLow, kHighCoverageHigh, here) * detail;
            const float core = glm::smoothstep(kHighCoverageHigh, kHighCoverageHigh + kHighCoreWidth, here);
            const float lit = light(p, here, puffs, sun_xz, time) * (1.0f - (0.6f * core));
            radiance = glm::mix(open_sky, glm::mix(kHighShadow, kHighLit, lit), coverage);
        }
    } else {
        const float distance = 1.0f / std::max(-dir.y, 1e-6f);
        const float detail = std::exp(-distance / kDeckFade);
        radiance = kCloudHaze;
        if (detail > kCloudMinDetail) {
            radiance = glm::mix(kCloudHaze, deck(xz * distance, distance, sun_xz, time), detail);
        }
    }
    return glm::mix(radiance, kCloudHaze, std::exp(-std::abs(dir.y) / kHazeHeight));
}

// CPU copy of sky.frag for one pixel: gradient plus sun disk as the open sky, under the clouds at the frame's time.
glm::vec3 sky_reference(const FrameData& frame, glm::vec2 ndc)
{
    constexpr float kSunCosRadius = 0.9995f;
    constexpr float kSunDiskScale = 15.0f;
    const glm::vec3 dir = view_direction_reference(frame, ndc);
    const float sun =
        glm::smoothstep(kSunCosRadius - 0.0002f, kSunCosRadius, glm::dot(dir, glm::vec3{frame.sun_direction}));
    const glm::vec3 open_sky = sky_background_reference(dir) + (sun * kSunDiskScale * glm::vec3{frame.sun_color});
    return visible_sky_reference(dir, open_sky, glm::vec3{frame.sun_direction}, frame.time.x);
}

// Per-pixel relative error of a fullscreen test render against `reference(ndc)`, split into pixels near the horizon
// (|dir.y| < kSkyHorizonBand) and the rest. NaN counts as an infinite error.
struct SkyErrors {
    float worst = 0.0f;
    float worst_horizon = 0.0f;
};

template <std::size_t N, typename Reference>
SkyErrors sky_errors(const FrameData& frame, VkExtent2D extent, const std::array<glm::vec4, N>& pixels,
                     Reference reference)
{
    SkyErrors errors;
    for (std::uint32_t y = 0; y < extent.height; ++y) {
        for (std::uint32_t x = 0; x < extent.width; ++x) {
            // Pixel centres, as the rasterizer interpolates the fullscreen triangle's uv. Relative tolerance: the sun
            // is far brighter than the sky.
            const glm::vec2 ndc{(static_cast<float>(x) + 0.5f) / static_cast<float>(extent.width) * 2.0f - 1.0f,
                                (static_cast<float>(y) + 0.5f) / static_cast<float>(extent.height) * 2.0f - 1.0f};
            const glm::vec3 expected = reference(ndc);
            const glm::vec3 actual{pixels[(y * extent.width) + x]};
            const glm::vec3 error = glm::abs(actual - expected) / glm::max(glm::abs(expected), glm::vec3{0.05f});
            const bool finite = std::isfinite(error.r) && std::isfinite(error.g) && std::isfinite(error.b);
            float& bucket = std::abs(view_direction_reference(frame, ndc).y) < kSkyHorizonBand ? errors.worst_horizon
                                                                                                : errors.worst;
            bucket = finite ? std::max({bucket, error.r, error.g, error.b}) : std::numeric_limits<float>::infinity();
        }
    }
    return errors;
}

// Renders the visible sky through the renderer's recording path (sky_draw.hpp) for several cameras and times and
// compares every pixel with the CPU mirror (gradient, sun disk, clouds). Checks that the per-frame data reaches the
// shader through its buffer device address, that the sky follows the view direction, that the horizon is the haze
// band, that looking down shows a cloud deck with gaps and looking up scattered clouds, and that both drift with
// FrameData.time.
void test_sky(const GpuContext& gpu, Checker& c)
{
    log::info("Self test: per-frame data and skybox (gradient, sun, clouds)");
    constexpr VkExtent2D kExtent{.width = 17, .height = 17}; // odd: the centre pixel looks exactly along the view axis
    constexpr VkFormat kFormat = VK_FORMAT_R32G32B32A32_SFLOAT;
    constexpr std::size_t kPixels = std::size_t{kExtent.width} * kExtent.height;

    auto frame_data = Buffer::create(gpu, {.size = sizeof(FrameData),
                                           .usage = VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                           .memory = MemoryUsage::Dynamic,
                                           .debug_name = "self-test frame data"});
    auto output = Image::create(gpu, {.format = kFormat,
                                      .extent = kExtent,
                                      .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                                      .debug_name = "self-test sky output"});
    auto cache = PipelineCache::create(gpu, {});
    if (!c.expect(frame_data, "frame data buffer created") || !c.expect(output, "sky output image created") ||
        !c.expect(cache, "pipeline cache created")) {
        return;
    }
    c.check(frame_data->device_address() != 0, "frame data buffer has a device address");
    auto sky = create_sky_pipeline(gpu, *cache, kFormat, VK_FORMAT_UNDEFINED, "self-test sky");
    if (!c.expect(sky, "sky pipeline created")) {
        return;
    }

    struct View {
        std::string_view name;
        float yaw;
        float pitch;
        float time;
    };
    // The sun sits 20° up along +X (yaw -90°): only the "sun" views look straight at it. "looking up" and "looking
    // down" are drawn again 60 s later for the drift checks; the sun at 55 s, when its
    // ray is clear (the control), and again at 230 s, when a cloud covers part of it.
    constexpr float kDriftSeconds = 60.0f;
    constexpr float kSunClearSeconds = 55.0f;
    constexpr float kSunCoveredSeconds = 230.0f;
    const SunLight sun{.direction = {std::cos(0.349f), std::sin(0.349f), 0.0f}, .color = glm::vec3{50.0f}};
    constexpr std::array kViews{View{.name = "level", .yaw = 0.0f, .pitch = 0.0f, .time = 0.0f},
                                View{.name = "looking up", .yaw = 0.0f, .pitch = 1.0f, .time = 0.0f},
                                View{.name = "at the sun",
                                     .yaw = -1.5707964f,
                                     .pitch = 0.349f,
                                     .time = kSunClearSeconds},
                                View{.name = "behind", .yaw = std::numbers::pi_v<float>, .pitch = 0.3f, .time = 0.0f},
                                View{.name = "looking down", .yaw = 0.0f, .pitch = -1.45f, .time = 0.0f},
                                View{.name = "up, later", .yaw = 0.0f, .pitch = 1.0f, .time = kDriftSeconds},
                                View{.name = "down, later", .yaw = 0.0f, .pitch = -1.45f, .time = kDriftSeconds},
                                View{.name = "sun, covered",
                                     .yaw = -1.5707964f,
                                     .pitch = 0.349f,
                                     .time = kSunCoveredSeconds}};
    constexpr std::size_t kUp = 1;
    constexpr std::size_t kSun = 2;
    constexpr std::size_t kDown = 4;
    constexpr std::size_t kUpLater = 5;
    constexpr std::size_t kDownLater = 6;
    constexpr std::size_t kSunCovered = 7;
    std::vector<std::array<glm::vec4, kPixels>> images(kViews.size());
    std::array<FrameData, kViews.size()> frames{};
    for (std::size_t v = 0; v < kViews.size(); ++v) {
        const Camera camera{.position = {0.0f, 1.0f, 0.0f},
                            .orientation = yaw_pitch_orientation(kViews[v].yaw, kViews[v].pitch)};
        frames[v] = make_frame_data(camera, 1.0f, sun, kViews[v].time);
        if (frame_data->write(std::as_bytes(std::span{&frames[v], 1})) != VK_SUCCESS) {
            c.check(false, "frame data written");
            return;
        }
        const auto draw = [&](VkCommandBuffer cmd) { record_sky(cmd, *sky, frame_data->device_address()); };
        const auto record = [&](VkCommandBuffer cmd, VkBuffer dst) {
            record_offscreen_test(cmd, dst, *output, nullptr, draw);
        };
        const std::vector<std::byte> result = read_back(gpu, c, kPixels * sizeof(glm::vec4), record);
        if (result.size() != kPixels * sizeof(glm::vec4)) {
            return;
        }
        std::memcpy(images[v].data(), result.data(), result.size());

        const SkyErrors errors = sky_errors(frames[v], kExtent, images[v],
                                            [&](glm::vec2 ndc) { return sky_reference(frames[v], ndc); });
        const glm::vec3 centre{images[v][kPixels / 2]};
        log::info("         {:13}: centre ({:.3f}, {:.3f}, {:.3f}), worst relative error {:.2e} (at the horizon {:.2e})",
                  kViews[v].name, centre.r, centre.g, centre.b, errors.worst, errors.worst_horizon);
        c.check(errors.worst < kSkyTolerance && errors.worst_horizon < kSkyHorizonTolerance,
                std::format("sky matches the CPU reference ({})", kViews[v].name));
    }

    // Level: the centre looks exactly along the horizon, which is the haze band from both sides.
    const glm::vec3 level_centre{images[0][kPixels / 2]};
    c.check(glm::all(glm::lessThan(glm::abs(level_centre - clouds::kCloudHaze), glm::vec3{1e-3f})),
            "looking level shows the horizon haze band at the centre");

    // Looking down, an independent (GPU-side) count: sunlit deck tops (brighter than any open sky) and gaps (darker
    // than any cloud), by the green channel, which tracks brightness and moves least when the clouds' blue tint is
    // tuned. Guards a deck that is solid, empty or missing even if the shader and its CPU mirror
    // were wrong the same way.
    const auto deck_fractions = [&](std::size_t v) {
        std::size_t tops = 0;
        std::size_t gaps = 0;
        for (const glm::vec4& p : images[v]) {
            tops += static_cast<std::size_t>(p.g > 1.0f);
            gaps += static_cast<std::size_t>(p.g < 0.5f);
        }
        return std::pair{static_cast<float>(tops) / static_cast<float>(kPixels),
                         static_cast<float>(gaps) / static_cast<float>(kPixels)};
    };
    for (const std::size_t v : {kDown, kDownLater}) {
        const auto [tops, gaps] = deck_fractions(v);
        log::info("         {:13}: sunlit deck tops {:.0f}%, gaps {:.0f}%", kViews[v].name, tops * 100.0f,
                  gaps * 100.0f);
        c.check(tops > 0.1f && gaps > 0.05f && tops + gaps < 0.95f,
                std::format("looking down shows a cloud deck with sunlit tops and gaps ({})", kViews[v].name));
    }
    float deck_drift = 0.0f;
    for (std::size_t i = 0; i < kPixels; ++i) {
        deck_drift = std::max(deck_drift, glm::length(glm::vec3{images[kDown][i]} - glm::vec3{images[kDownLater][i]}));
    }
    c.check(deck_drift > 0.1f,
            std::format("the deck drifts over {:.0f} s (largest change {:.3f})", kDriftSeconds, deck_drift));

    // Overhead, an independent (GPU-side) count of cloudy pixels: those that differ visibly from the clear gradient.
    // Guards an always- or never-cloudy sky even if the shader and its CPU mirror were wrong the same way.
    const auto cloudy_fraction = [&](std::size_t v) {
        std::size_t cloudy = 0;
        for (std::uint32_t y = 0; y < kExtent.height; ++y) {
            for (std::uint32_t x = 0; x < kExtent.width; ++x) {
                const glm::vec2 ndc{(static_cast<float>(x) + 0.5f) / static_cast<float>(kExtent.width) * 2.0f - 1.0f,
                                    (static_cast<float>(y) + 0.5f) / static_cast<float>(kExtent.height) * 2.0f - 1.0f};
                const glm::vec3 clear = sky_background_reference(view_direction_reference(frames[v], ndc));
                cloudy += static_cast<std::size_t>(
                    glm::length(glm::vec3{images[v][(y * kExtent.width) + x]} - clear) > 0.1f);
            }
        }
        return static_cast<float>(cloudy) / static_cast<float>(kPixels);
    };
    const float up_cloudy = cloudy_fraction(kUp);
    const float up_later_cloudy = cloudy_fraction(kUpLater);
    log::info("         cloudy pixels looking up: {:.0f}% now, {:.0f}% {:.0f} s later", up_cloudy * 100.0f,
              up_later_cloudy * 100.0f, kDriftSeconds);
    c.check(up_cloudy > 0.1f && up_cloudy < 0.9f && up_later_cloudy > 0.1f && up_later_cloudy < 0.9f,
            "looking up shows some clouds and some clear sky");
    float drift = 0.0f;
    for (std::size_t i = 0; i < kPixels; ++i) {
        drift = std::max(drift, glm::length(glm::vec3{images[kUp][i]} - glm::vec3{images[kUpLater][i]}));
    }
    c.check(drift > 0.1f, std::format("clouds drift over {:.0f} s (largest change {:.3f})", kDriftSeconds, drift));

    // The sun disk shows through whatever cloud covers it. visible_sky() is affine in the open sky, so the share of
    // the open sky (and the sun disk) left at a direction is the difference of two evaluations. At kSunClearSeconds the sun's
    // ray is clear (the control); at kSunCoveredSeconds a cloud covers part of it, and the centre must match the
    // attenuated disk, so a shader that drew the disk over the clouds fails.
    const glm::vec3 sun_dir = glm::normalize(sun.direction);
    const auto open_sky_left = [&](float time) {
        return visible_sky_reference(sun_dir, glm::vec3{1.0f}, sun_dir, time).r -
               visible_sky_reference(sun_dir, glm::vec3{0.0f}, sun_dir, time).r;
    };
    const float clear_left = open_sky_left(kSunClearSeconds);
    const float covered_left = open_sky_left(kSunCoveredSeconds);
    const float clear_centre = images[kSun][kPixels / 2].r;
    const float covered_centre = images[kSunCovered][kPixels / 2].r;
    const float covered_expected = sky_reference(frames[kSunCovered], glm::vec2{0.0f}).r;
    log::info("         open sky left toward the sun: {:.3f} at {:.0f} s, {:.3f} at {:.0f} s (centre {:.1f}, expected {:.1f})",
              clear_left, kSunClearSeconds, covered_left, kSunCoveredSeconds, covered_centre, covered_expected);
    c.check(clear_left > 0.99f && clear_centre > 50.0f * 15.0f * 0.99f,
            "looking at the sun shows the full sun disk at the centre when no cloud covers it");
    c.check(covered_left > 0.1f && covered_left < 0.9f &&
                std::abs(covered_centre - covered_expected) < 0.03f * covered_expected &&
                covered_centre < clear_centre * (covered_left + 0.05f),
            "a cloud over the sun dims the sun disk by its coverage");
    c.check(glm::vec3{images[kUp][kPixels / 2]}.b > glm::vec3{images[0][kPixels / 2]}.r * 0.5f,
            "looking up is lit sky (not black)");
}

// The environment cube sampled by direction (environment_sample_test.frag) vs the analytic environment. The cube
// (256²) is bilinearly filtered, which rounds off the lighting sky's two slope discontinuities (F-021): see
// kSkyTolerance. Checks that the cube's faces are oriented as the hardware samples them: a view straight at the window
// panel must see it, and straight down the ground. (The skybox sampled this cube until 10.2h, G-041.)
void test_environment_sampling(const GpuContext& gpu, Checker& c)
{
    log::info("Self test: environment cube sampled by direction");
    constexpr VkExtent2D kExtent{.width = 9, .height = 9}; // odd: the centre pixel looks exactly along the view axis
    constexpr VkFormat kFormat = VK_FORMAT_R32G32B32A32_SFLOAT;
    constexpr std::size_t kPixels = std::size_t{kExtent.width} * kExtent.height;

    auto frame_data = Buffer::create(gpu, {.size = sizeof(FrameData),
                                           .usage = VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                           .memory = MemoryUsage::Dynamic,
                                           .debug_name = "self-test frame data"});
    auto output = Image::create(gpu, {.format = kFormat,
                                      .extent = kExtent,
                                      .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                                      .debug_name = "self-test environment sample output"});
    auto cache = PipelineCache::create(gpu, {});
    auto vertex = ShaderModule::load(gpu, "fullscreen.vert");
    auto fragment = ShaderModule::load(gpu, "environment_sample_test.frag");
    if (!c.expect(frame_data, "frame data buffer created") || !c.expect(output, "sample output image created") ||
        !c.expect(cache, "pipeline cache created") || !c.expect(vertex, "fullscreen vertex shader loaded") ||
        !c.expect(fragment, "environment sample shader loaded")) {
        return;
    }
    auto environment = Environment::create(gpu, *cache, {}); // the renderer's default size
    const VkDescriptorSetLayoutBinding cube_binding{
        .binding = 0,
        .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        .descriptorCount = 1,
        .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
    };
    auto inputs = DescriptorSetLayout::create_push(gpu, std::span{&cube_binding, 1}, "self-test environment sample");
    if (!c.expect(environment, "environment generated") || !c.expect(inputs, "sample descriptor layout created")) {
        return;
    }
    const VkDescriptorSetLayout set_layout = inputs->handle();
    auto pipeline = GraphicsPipeline::create(gpu, *cache,
                                             {.vertex = vertex->handle(),
                                              .fragment = fragment->handle(),
                                              .cull_mode = VK_CULL_MODE_NONE,
                                              .depth_test = false,
                                              .depth_write = false,
                                              .color_formats = std::span{&kFormat, 1},
                                              .push_constant_size = sizeof(VkDeviceAddress),
                                              .set_layouts = std::span{&set_layout, 1},
                                              .debug_name = "self-test environment sample"});
    if (!c.expect(pipeline, "environment sample pipeline created")) {
        return;
    }

    struct View {
        std::string_view name;
        float yaw;
        float pitch;
    };
    // The window panel's centre (-1, 0.3, -0.25) is 76° to the left of -Z (yaw +1.326) and 16.2° up. The views'
    // centres sample all six cube faces: -Z (level), +Y (looking up), +X (right), -X (window), +Z (behind), -Y (down).
    constexpr std::array kViews{View{.name = "level", .yaw = 0.0f, .pitch = 0.0f},
                                View{.name = "looking up", .yaw = 0.0f, .pitch = 1.0f},
                                View{.name = "right", .yaw = -1.5707964f, .pitch = 0.349f},
                                View{.name = "at the window", .yaw = 1.3258f, .pitch = 0.2829f},
                                View{.name = "behind", .yaw = std::numbers::pi_v<float>, .pitch = 0.3f},
                                View{.name = "looking down", .yaw = 0.0f, .pitch = -1.45f}};
    constexpr std::size_t kWindow = 3;
    constexpr std::size_t kDown = 5;
    std::array<glm::vec3, kViews.size()> centres{};
    for (std::size_t v = 0; v < kViews.size(); ++v) {
        const Camera camera{.position = {0.0f, 1.0f, 0.0f},
                            .orientation = yaw_pitch_orientation(kViews[v].yaw, kViews[v].pitch)};
        const FrameData data = make_frame_data(camera, 1.0f, SunLight{}, 0.0f);
        if (frame_data->write(std::as_bytes(std::span{&data, 1})) != VK_SUCCESS) {
            c.check(false, "frame data written");
            return;
        }
        const VkDeviceAddress address = frame_data->device_address();
        const auto draw = [&](VkCommandBuffer cmd) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline->handle());
            const VkDescriptorImageInfo cube_info{.sampler = environment->sampler(),
                                                  .imageView = environment->cube().view(),
                                                  .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            const VkWriteDescriptorSet write{
                .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                .dstBinding = 0,
                .descriptorCount = 1,
                .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                .pImageInfo = &cube_info,
            };
            vkCmdPushDescriptorSetKHR(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline->layout(), 0, 1, &write);
            vkCmdPushConstants(cmd, pipeline->layout(), VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                               sizeof(address), &address);
            vkCmdDraw(cmd, 3, 1, 0, 0);
        };
        const auto record = [&](VkCommandBuffer cmd, VkBuffer dst) {
            record_offscreen_test(cmd, dst, *output, nullptr, draw);
        };
        const std::vector<std::byte> result = read_back(gpu, c, kPixels * sizeof(glm::vec4), record);
        if (result.size() != kPixels * sizeof(glm::vec4)) {
            return;
        }
        std::array<glm::vec4, kPixels> pixels{};
        std::memcpy(pixels.data(), result.data(), result.size());
        const SkyErrors errors = sky_errors(data, kExtent, pixels, [&](glm::vec2 ndc) {
            return environment_reference(view_direction_reference(data, ndc));
        });
        centres[v] = glm::vec3{pixels[kPixels / 2]};
        log::info("         {:13}: centre ({:.3f}, {:.3f}, {:.3f}), worst relative error {:.2e} (at the horizon {:.2e})",
                  kViews[v].name, centres[v].r, centres[v].g, centres[v].b, errors.worst, errors.worst_horizon);
        c.check(errors.worst < kSkyTolerance && errors.worst_horizon < kSkyHorizonTolerance,
                std::format("environment cube matches the CPU reference ({})", kViews[v].name));
    }
    c.check(glm::all(glm::lessThan(glm::abs(centres[kWindow] - glm::vec3{2.0f, 2.3f, 2.8f}), glm::vec3{0.01f})),
            "looking at the window shows the window panel at the centre (cube faces oriented as sampled)");
    // Ground (0.12, 0.10, 0.09) straight down: catches a -Y face swapped with +Y (zenith blue) or a side face.
    c.check(glm::all(glm::lessThan(glm::abs(centres[kDown] - glm::vec3{0.12f, 0.10f, 0.09f}), glm::vec3{0.005f})),
            "looking down shows the ground at the centre");
}

// Reads mip `mip` of every layer of an RGBA16F `image` in SHADER_READ_ONLY_OPTIMAL layout (left as it was), layer
// after layer, as floats. Empty on failure.
std::vector<glm::vec4> read_image_mip(const GpuContext& gpu, Checker& c, const Image& image, std::uint32_t mip)
{
    const std::uint32_t side = std::max(image.extent().width >> mip, 1u);
    const std::size_t texels = std::size_t{side} * side * image.array_layers();
    const auto transition = [&](VkCommandBuffer cmd, VkImageLayout from, VkImageLayout to,
                                VkPipelineStageFlags2 src_stage, VkPipelineStageFlags2 dst_stage,
                                VkAccessFlags2 dst_access) {
        const VkImageMemoryBarrier2 image_barrier{
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
            .srcStageMask = src_stage,
            .dstStageMask = dst_stage,
            .dstAccessMask = dst_access,
            .oldLayout = from,
            .newLayout = to,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = image.handle(),
            .subresourceRange = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                                 .baseMipLevel = mip,
                                 .levelCount = 1,
                                 .layerCount = image.array_layers()},
        };
        const VkDependencyInfo dependency{.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                                          .imageMemoryBarrierCount = 1,
                                          .pImageMemoryBarriers = &image_barrier};
        vkCmdPipelineBarrier2(cmd, &dependency);
    };
    const auto record = [&](VkCommandBuffer cmd, VkBuffer dst) {
        transition(cmd, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                   VK_PIPELINE_STAGE_2_NONE, VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
        const VkBufferImageCopy region{
            .imageSubresource = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                                 .mipLevel = mip,
                                 .layerCount = image.array_layers()},
            .imageExtent = {.width = side, .height = side, .depth = 1},
        };
        vkCmdCopyImageToBuffer(cmd, image.handle(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst, 1, &region);
        transition(cmd, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                   VK_PIPELINE_STAGE_2_COPY_BIT, VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE);
    };
    const std::vector<std::byte> bytes = read_back(gpu, c, texels * sizeof(std::uint64_t), record);
    std::vector<glm::vec4> values;
    if (bytes.size() == texels * sizeof(std::uint64_t)) {
        std::vector<std::uint64_t> packed(texels); // one RGBA16F texel each, R in the lowest 16 bits
        std::memcpy(packed.data(), bytes.data(), bytes.size());
        values.reserve(texels);
        for (const std::uint64_t texel : packed) {
            values.push_back(glm::unpackHalf4x16(texel));
        }
    }
    return values;
}

// Environment::create() on a small cube: every mip 0 texel of every face matches the CPU environment along its
// texel-centre direction (generation and face table), and mip 1 is the 2×2 average of mip 0 (the blit chain).
void test_environment(const GpuContext& gpu, Checker& c)
{
    log::info("Self test: environment cube generation (texels per face, mips)");
    constexpr std::uint32_t kSize = 16;
    auto cache = PipelineCache::create(gpu, {});
    if (!c.expect(cache, "pipeline cache created")) {
        return;
    }
    auto environment = Environment::create(gpu, *cache, {.size = kSize});
    if (!c.expect(environment, "environment generated")) {
        return;
    }
    const Image& cube = environment->cube();
    const bool shape_ok =
        cube.cube() && cube.array_layers() == 6 && cube.mip_levels() == 5 && cube.extent().width == kSize;
    c.check(shape_ok, "environment is a 16² cube with a full mip chain (5 levels)");
    if (!shape_ok) {
        return; // the texel loops below assume this shape
    }

    const std::vector<glm::vec4> mip0 = read_image_mip(gpu, c, cube, 0);
    const std::vector<glm::vec4> mip1 = read_image_mip(gpu, c, cube, 1);
    if (mip0.empty() || mip1.empty()) {
        return;
    }

    // fp16 keeps 11 significant bits (relative step 4.9e-4); GPU and CPU math differ slightly on top of that.
    constexpr float kTolerance = 2e-3f;
    const auto relative_error = [](glm::vec3 actual, glm::vec3 expected) {
        const glm::vec3 e = glm::abs(actual - expected) / glm::max(glm::abs(expected), glm::vec3{0.05f});
        return std::isfinite(e.r) && std::isfinite(e.g) && std::isfinite(e.b)
                   ? std::max({e.r, e.g, e.b})
                   : std::numeric_limits<float>::infinity();
    };
    float worst_texel = 0.0f;
    bool alpha_ok = true;
    for (std::uint32_t face = 0; face < 6; ++face) {
        for (std::uint32_t y = 0; y < kSize; ++y) {
            for (std::uint32_t x = 0; x < kSize; ++x) {
                const glm::vec2 st = ((glm::vec2{x, y} + 0.5f) / static_cast<float>(kSize) * 2.0f) - 1.0f;
                const glm::vec3 expected = environment_reference(glm::normalize(cube_direction_reference(face, st)));
                const glm::vec4 actual = mip0[(((face * kSize) + y) * kSize) + x];
                worst_texel = std::max(worst_texel, relative_error(glm::vec3{actual}, expected));
                alpha_ok = alpha_ok && actual.a == 1.0f;
            }
        }
    }
    constexpr std::uint32_t kHalf = kSize / 2;
    float worst_mip = 0.0f;
    for (std::uint32_t face = 0; face < 6; ++face) {
        for (std::uint32_t y = 0; y < kHalf; ++y) {
            for (std::uint32_t x = 0; x < kHalf; ++x) {
                const auto parent = [&](std::uint32_t px, std::uint32_t py) {
                    return glm::vec3{mip0[(((face * kSize) + py) * kSize) + px]};
                };
                const glm::vec3 average = (parent(2 * x, 2 * y) + parent((2 * x) + 1, 2 * y) +
                                           parent(2 * x, (2 * y) + 1) + parent((2 * x) + 1, (2 * y) + 1)) *
                                          0.25f;
                const glm::vec3 actual{mip1[(((face * kHalf) + y) * kHalf) + x]};
                worst_mip = std::max(worst_mip, relative_error(actual, average));
            }
        }
    }
    log::info("         worst relative error: mip 0 texels {:.2e}, mip 1 vs 2x2 average {:.2e}", worst_texel,
              worst_mip);
    c.check(worst_texel < kTolerance && alpha_ok, "every mip 0 texel matches the environment along its direction");
    c.check(worst_mip < kTolerance, "mip 1 is the 2x2 average of mip 0");
}

// Material parameters of brdf.glsl's Material and ClearCoat. The lit tests draw them with lit.frag (no coat) or, when
// `material` is set, with that material (lit_coated.frag, which reads the coat from MeshDraw::params).
struct MaterialParams {
    glm::vec3 albedo{1.0f};
    float roughness = 0.5f;
    float metallic = 0.0f;
    float coat = 0.0f;           // ClearCoat::strength
    float coat_roughness = 0.0f; // ClearCoat::roughness
    std::uint32_t material = kDefaultMaterial;
    std::optional<glm::vec4> params; // MeshDraw::params instead of (coat, coat_roughness, 0, 0)
};

// CPU copy of v_smith_ggx_correlated() in brdf.glsl.
float v_smith_reference(float n_dot_v, float n_dot_l, float alpha)
{
    const float a2 = alpha * alpha;
    return 0.5f / ((n_dot_l * std::sqrt((n_dot_v * n_dot_v * (1.0f - a2)) + a2)) +
                   (n_dot_v * std::sqrt((n_dot_l * n_dot_l * (1.0f - a2)) + a2)));
}

// CPU copy of brdf_directional_coated() in brdf.glsl (brdf_directional() when m.coat is 0).
glm::vec3 brdf_reference(const MaterialParams& m, glm::vec3 n, glm::vec3 v, glm::vec3 l, float min_alpha)
{
    constexpr float kPi = std::numbers::pi_v<float>;
    constexpr float kDielectricF0 = 0.04f;
    constexpr float kMinRoughness = 0.045f;
    const float n_dot_l = glm::dot(n, l);
    if (n_dot_l <= 0.0f) {
        return glm::vec3{0.0f};
    }
    const float n_dot_v = std::max(glm::dot(n, v), 1e-4f);
    const glm::vec3 h = glm::normalize(l + v);
    const float n_dot_h = std::max(glm::dot(n, h), 0.0f);
    const float v_dot_h = std::max(glm::dot(v, h), 0.0f);

    const float roughness = std::clamp(m.roughness, kMinRoughness, 1.0f);
    const float alpha = std::max(roughness * roughness, min_alpha);
    const float a2 = alpha * alpha;
    const float d_denominator = (n_dot_h * n_dot_h * (a2 - 1.0f)) + 1.0f;
    const float d = a2 / (kPi * d_denominator * d_denominator);
    const float visibility = v_smith_reference(n_dot_v, n_dot_l, alpha);
    const glm::vec3 f0 = glm::mix(glm::vec3{kDielectricF0}, m.albedo, m.metallic);
    const glm::vec3 fresnel = f0 + ((1.0f - f0) * std::pow(1.0f - v_dot_h, 5.0f));
    const glm::vec3 diffuse = m.albedo * (1.0f - m.metallic) / kPi;
    const glm::vec3 base = (diffuse + (d * visibility * fresnel)) * n_dot_l;
    if (m.coat <= 0.0f) {
        return base;
    }
    const float coat_roughness = std::clamp(m.coat_roughness, kMinRoughness, 1.0f);
    const float coat_alpha = std::max(coat_roughness * coat_roughness, min_alpha);
    const float coat_a2 = coat_alpha * coat_alpha;
    const float coat_d_denominator = (n_dot_h * n_dot_h * (coat_a2 - 1.0f)) + 1.0f;
    const float coat_d = coat_a2 / (kPi * coat_d_denominator * coat_d_denominator);
    const float coat_fresnel = m.coat * (kDielectricF0 + ((1.0f - kDielectricF0) * std::pow(1.0f - v_dot_h, 5.0f)));
    const float coat_specular = coat_d * v_smith_reference(n_dot_v, n_dot_l, coat_alpha) * coat_fresnel;
    return (base * (1.0f - coat_fresnel)) + (coat_specular * n_dot_l);
}

// CPU copies of ibl_sampling.glsl.
glm::vec2 hammersley_reference(std::uint32_t i, std::uint32_t count)
{
    std::uint32_t bits = i; // reversed below, like GLSL's bitfieldReverse()
    bits = std::rotl(bits, 16);
    bits = ((bits & 0x55555555u) << 1u) | ((bits & 0xAAAAAAAAu) >> 1u);
    bits = ((bits & 0x33333333u) << 2u) | ((bits & 0xCCCCCCCCu) >> 2u);
    bits = ((bits & 0x0F0F0F0Fu) << 4u) | ((bits & 0xF0F0F0F0u) >> 4u);
    bits = ((bits & 0x00FF00FFu) << 8u) | ((bits & 0xFF00FF00u) >> 8u);
    return {static_cast<float>(i) / static_cast<float>(count), static_cast<float>(bits) * 2.3283064365386963e-10f};
}

glm::mat3 tangent_frame_reference(glm::vec3 n)
{
    const float s = n.z >= 0.0f ? 1.0f : -1.0f;
    const float a = -1.0f / (s + n.z);
    const float b = n.x * n.y * a;
    return {glm::vec3{1.0f + (s * n.x * n.x * a), s * b, -s * n.x}, glm::vec3{b, s + (n.y * n.y * a), -n.y}, n};
}

glm::vec3 sample_cosine_reference(glm::vec2 xi)
{
    const float phi = 2.0f * std::numbers::pi_v<float> * xi.x;
    const float r = std::sqrt(xi.y);
    return {r * std::cos(phi), r * std::sin(phi), std::sqrt(std::max(1.0f - xi.y, 0.0f))};
}

glm::vec3 sample_ggx_reference(glm::vec2 xi, float alpha)
{
    const float phi = 2.0f * std::numbers::pi_v<float> * xi.x;
    const float cos_theta = std::sqrt((1.0f - xi.y) / (1.0f + (((alpha * alpha) - 1.0f) * xi.y)));
    const float sin_theta = std::sqrt(std::max(1.0f - (cos_theta * cos_theta), 0.0f));
    return {sin_theta * std::cos(phi), sin_theta * std::sin(phi), cos_theta};
}

// CPU copy of brdf_lut.comp for one (n·v, perceptual roughness): (A, B, C) with the same 1024 Hammersley samples.
glm::vec3 brdf_lut_reference(float n_dot_v, float roughness)
{
    constexpr std::uint32_t kSamples = 1024;
    const float alpha = roughness * roughness;
    const glm::vec3 v{std::sqrt(1.0f - (n_dot_v * n_dot_v)), 0.0f, n_dot_v};
    glm::vec3 abc{0.0f};
    for (std::uint32_t i = 0; i < kSamples; ++i) {
        const glm::vec3 h = sample_ggx_reference(hammersley_reference(i, kSamples), alpha);
        const float v_dot_h = glm::dot(v, h);
        const glm::vec3 l = (2.0f * v_dot_h * h) - v;
        if (l.z > 0.0f && h.z > 0.0f && v_dot_h > 0.0f) {
            const float weight = v_smith_reference(n_dot_v, l.z, alpha) * 4.0f * l.z * v_dot_h / h.z;
            const float fc = std::pow(1.0f - v_dot_h, 5.0f);
            abc += glm::vec3{1.0f - fc, fc, v_dot_h * std::pow(1.0f - v_dot_h, 6.0f)} * weight;
        }
    }
    return abc / static_cast<float>(kSamples);
}

// The BRDF LUT as lit.frag samples it: fp16 texels (x = n·v, y = roughness at texel centres), bilinear, clamped.
glm::vec3 brdf_lut_sample_reference(float n_dot_v, float roughness, std::uint32_t size)
{
    const auto texel = [&](float x, float y) {
        const auto last = static_cast<float>(size - 1);
        const glm::vec2 centre = (glm::clamp(glm::vec2{x, y}, 0.0f, last) + 0.5f) / static_cast<float>(size);
        const glm::vec3 abc = brdf_lut_reference(centre.x, centre.y);
        return glm::vec3{glm::unpackHalf2x16(glm::packHalf2x16(glm::vec2{abc})),
                         glm::unpackHalf2x16(glm::packHalf2x16(glm::vec2{abc.z, 0.0f})).x};
    };
    const glm::vec2 coord = (glm::vec2{n_dot_v, roughness} * static_cast<float>(size)) - 0.5f;
    const glm::vec2 base = glm::floor(coord);
    const glm::vec2 f = coord - base;
    const glm::vec3 bottom = glm::mix(texel(base.x, base.y), texel(base.x + 1.0f, base.y), f.x);
    const glm::vec3 top = glm::mix(texel(base.x, base.y + 1.0f), texel(base.x + 1.0f, base.y + 1.0f), f.x);
    return glm::mix(bottom, top, f.y);
}

// CPU copy of lighting.glsl's image_based_light() when the irradiance cube is `irradiance` and the specular cube is
// `radiance` everywhere (at every mip it reads, for the base and for the clear coat).
glm::vec3 ibl_reference(const MaterialParams& m, glm::vec3 n, glm::vec3 v, glm::vec3 irradiance, glm::vec3 radiance,
                        std::uint32_t lut_size)
{
    constexpr float kDielectricF0 = 0.04f;
    constexpr float kMinRoughness = 0.045f;
    const float n_dot_v = std::clamp(glm::dot(n, v), 1e-4f, 1.0f);
    const float roughness = std::clamp(m.roughness, kMinRoughness, 1.0f);
    const glm::vec3 f0 = glm::mix(glm::vec3{kDielectricF0}, m.albedo, m.metallic);
    const glm::vec3 ab = brdf_lut_sample_reference(n_dot_v, roughness, lut_size);
    const glm::vec3 single = (f0 * ab.x) + ab.y;
    const float missing = 1.0f - (ab.x + ab.y);
    const glm::vec3 f_average = f0 + ((1.0f - f0) / 21.0f);
    const glm::vec3 multiple = single * f_average / (1.0f - (missing * f_average)) * missing;
    const glm::vec3 diffuse = m.albedo * (1.0f - m.metallic) * (1.0f - single - multiple);
    const glm::vec3 base = (single * radiance) + ((multiple + diffuse) * irradiance);
    if (m.coat <= 0.0f) {
        return base;
    }
    const float coat_roughness = std::clamp(m.coat_roughness, kMinRoughness, 1.0f);
    const glm::vec3 coat_ab = brdf_lut_sample_reference(n_dot_v, coat_roughness, lut_size);
    const float coat_reflectance = m.coat * ((kDielectricF0 * coat_ab.x) + coat_ab.y);
    return (base * (1.0f - coat_reflectance)) + (coat_reflectance * radiance);
}

// The lit tests' environment: uniform (so the IBL terms have an exact reference), with fp16-exact radiance and the
// renderer's LUT size.
constexpr glm::vec3 kLitAmbient{0.25f, 0.5f, 0.375f};
constexpr std::uint32_t kLitLutSize = 128;
constexpr std::uint32_t kLitShadowMapSize = 64;
constexpr std::uint32_t kLitTransmittanceSize = 256;

constexpr float kSunSinRadius = 0.0316f; // sky.glsl

float max_component(glm::vec3 v)
{
    return std::max({v.x, v.y, v.z});
}

// CPU copy of brdf.glsl's fresnel_dielectric().
float fresnel_dielectric_reference(float cos_i, float ior)
{
    const float g2 = (ior * ior) - 1.0f + (cos_i * cos_i);
    if (g2 < 0.0f) {
        return 1.0f;
    }
    const float g = std::sqrt(g2);
    const float a = (g - cos_i) / (g + cos_i);
    const float b = ((cos_i * (g + cos_i)) - 1.0f) / ((cos_i * (g - cos_i)) + 1.0f);
    return 0.5f * a * a * (1.0f + (b * b));
}

// sun_transmittance_test.frag's pattern on the CPU: `tint` beyond 0.1 radius on the -X side of a disc of `radius`
// around `centre`, seen along the sun direction `l`, white elsewhere.
struct TransmittancePattern {
    glm::vec3 centre{0.0f};
    float radius = 0.0f;
    glm::vec3 tint{1.0f};

    [[nodiscard]] glm::vec3 at(glm::vec3 point, glm::vec3 l) const
    {
        glm::vec3 lateral = point - centre;
        lateral -= glm::dot(lateral, l) * l; // seen from the sun, as in the shader
        return glm::length(lateral) <= radius && lateral.x < -0.1f * radius ? tint : glm::vec3{1.0f};
    }
};

constexpr int kLensSamples = 48; // lighting.glsl
constexpr float kTraceExtent = 3.0f;
constexpr float kTraceFade = 2.5f;

// lighting.glsl's direction off the sun axis for a receiver on it (any perpendicular will do).
glm::vec3 fallback_outward(glm::vec3 l)
{
    const glm::vec3 axis = std::abs(l.y) < 0.99f ? glm::vec3{0.0f, 1.0f, 0.0f} : glm::vec3{1.0f, 0.0f, 0.0f};
    return glm::normalize(glm::cross(l, axis));
}

// CPU copy of lighting.glsl's bessel_i0_scaled() (same coefficients, evaluated by Horner's rule).
float bessel_i0_scaled_reference(float x)
{
    const auto horner = [](std::span<const float> coefficients, float t) {
        float sum = 0.0f;
        for (const float coefficient : std::views::reverse(coefficients)) {
            sum = (sum * t) + coefficient;
        }
        return sum;
    };
    if (x < 3.75f) {
        constexpr std::array kSmall{1.0f, 3.5156229f, 3.0899424f, 1.2067492f, 0.2659732f, 0.0360768f, 0.0045813f};
        return std::exp(-x) * horner(kSmall, (x / 3.75f) * (x / 3.75f));
    }
    constexpr std::array kLarge{0.39894228f, 0.01328592f, 0.00225319f, -0.00157565f, 0.00916281f,
                                -0.02057706f, 0.02635537f, -0.01647633f, 0.00392377f};
    return horner(kLarge, 3.75f / x) / std::sqrt(x);
}

// CPU copy of lighting.glsl's sphere_landing().
float sphere_landing_reference(float b, float ior, float d)
{
    const float theta_i = std::asin(b);
    const float theta_t = std::asin(b / ior);
    const float deviation = 2.0f * (theta_i - theta_t);
    const float exit_angle = theta_i + std::numbers::pi_v<float> - (2.0f * theta_t);
    const float to_plane = std::cos(exit_angle) + d;
    if (to_plane <= 0.0f) {
        return b - (std::tan(theta_i - theta_t) * (std::cos(theta_i) + d));
    }
    if (std::cos(deviation) <= 0.05f) {
        return 1e6f;
    }
    return std::sin(exit_angle) - (std::tan(deviation) * to_plane);
}

// CPU copy of lighting.glsl's ring_transmittance(), with `pattern` as the map.
glm::vec3 ring_transmittance_reference(const TransmittancePattern& pattern, glm::vec3 centre, glm::vec3 toward,
                                       glm::vec3 l, float entry, float spread)
{
    constexpr float kRingSpreadDirectional = 32.0f;
    if (spread >= kRingSpreadDirectional) {
        return pattern.at(centre + (toward * entry), l);
    }
    const glm::vec3 across = glm::cross(l, toward);
    glm::vec3 sum{0.0f};
    float weights = 0.0f;
    for (int j = 0; j < 8; ++j) {
        const float phi = static_cast<float>(j) * (std::numbers::pi_v<float> / 4.0f);
        const float weight = std::exp(spread * (std::cos(phi) - 1.0f));
        sum += weight * pattern.at(centre + (((std::cos(phi) * toward) + (std::sin(phi) * across)) * entry), l);
        weights += weight;
    }
    return sum / weights;
}

// CPU copy of lighting.glsl's sun_occlusion(): sunlight left at `position` (receiver normal `n`) past the frame's
// sun occluders; `pattern`, if set, stands in for the sun transmittance map. The effect fades out as the receiver
// turns vertical (HANDBOOK A-066), exactly as in the shader.
glm::vec3 sun_occlusion_reference(const FrameData& frame, glm::vec3 position, glm::vec3 n, glm::vec3 l,
                                  const TransmittancePattern* pattern = nullptr)
{
    const float receiver = glm::smoothstep(0.0f, 0.6f, n.y);
    if (receiver <= 0.0f) {
        return glm::vec3{1.0f};
    }
    glm::vec3 light{1.0f};
    const auto count = std::min(static_cast<std::size_t>(frame.shadow.y), kMaxSunOccluders);
    for (std::size_t i = 0; i < count; ++i) {
        const glm::vec4 sphere = frame.occluder_spheres[i];
        const glm::vec4 glass = frame.occluder_glass[i];
        const float radius = sphere.w;
        const glm::vec3 to_centre = glm::vec3{sphere} - position;
        const float d = glm::dot(to_centre, l);
        if (radius <= 0.0f || d <= 0.0f || glm::dot(to_centre, to_centre) <= radius * radius) {
            continue;
        }
        const glm::vec3 lateral = (d * l) - to_centre;
        const float rho = glm::length(lateral);
        const float blur = std::max(kSunSinRadius * d, frame.occluder_lens[i].x * radius);
        float covered = 0.0f;
        glm::vec3 refracted{0.0f};
        if (rho < kTraceExtent * radius) {
            const glm::vec3 outward =
                rho > 1e-6f * radius ? lateral / rho : fallback_outward(l);
            const float rho_r = rho / radius;
            const float blur_r = 0.5f * blur / radius;
            const float d_r = d / radius;
            const float step_b = 1.0f / static_cast<float>(kLensSamples);
            float previous = 0.0f;
            bool has_previous = true;
            const float straight_width = std::max(blur_r, 0.75f * step_b);
            for (int k = 0; k < kLensSamples; ++k) {
                const float b = (static_cast<float>(k) + 0.5f) * step_b;
                const float straight_offset = rho_r - b;
                if (std::abs(straight_offset) <= 4.0f * straight_width) {
                    covered += b * step_b / (straight_width * straight_width) *
                               std::exp(-straight_offset * straight_offset / (2.0f * straight_width * straight_width)) *
                               bessel_i0_scaled_reference(rho_r * b / (straight_width * straight_width));
                }
                const float landing = sphere_landing_reference(b, glass.a, d_r);
                if (landing > 1e5f) {
                    has_previous = false;
                    continue;
                }
                const float spacing = has_previous ? std::abs(landing - previous) : 0.0f;
                previous = landing;
                has_previous = true;
                const float ring = std::abs(landing);
                const float width = std::max(blur_r, 0.75f * spacing);
                const float offset = rho_r - ring;
                if (std::abs(offset) > 4.0f * width) {
                    continue;
                }
                const float fresnel = fresnel_dielectric_reference(std::sqrt(1.0f - (b * b)), glass.a);
                const float sin_t = b / glass.a;
                glm::vec3 transmitted = (1.0f - fresnel) * (1.0f - fresnel) *
                                        glm::pow(glm::vec3{glass}, glm::vec3{std::sqrt(1.0f - (sin_t * sin_t))});
                const float spread = rho_r * ring / (width * width);
                if (pattern != nullptr && frame.shadow.x > 0.0f) {
                    const float side = landing < 0.0f ? -1.0f : 1.0f;
                    transmitted *= ring_transmittance_reference(*pattern, glm::vec3{sphere}, outward * side, l,
                                                                b * radius, spread);
                }
                const float density = b * step_b / (width * width) *
                                      std::exp(-offset * offset / (2.0f * width * width)) *
                                      bessel_i0_scaled_reference(spread);
                refracted += transmitted * density;
            }
        }
        const float overshoot = std::max(covered, 1.0f);
        const float fade = 1.0f - glm::smoothstep(kTraceFade * radius, kTraceExtent * radius, rho);
        light *= glm::mix(glm::vec3{1.0f}, (1.0f - (covered / overshoot)) + (refracted / overshoot), fade);
    }
    return glm::mix(glm::vec3{1.0f}, light, receiver);
}

// CPU copy of lighting.glsl's shade_surface() for one surface point: sun through the BRDF (with the sun disk's
// minimum lobe width) past the sun occluders (no shadow map), plus image-based ambient light from the lit tests'
// uniform environment; `radiance` overrides the specular cube's value.
glm::vec3 lit_reference(const FrameData& frame, const MaterialParams& m, glm::vec3 position, glm::vec3 normal,
                        glm::vec3 radiance = kLitAmbient, const TransmittancePattern* pattern = nullptr)
{
    const glm::vec3 n = glm::normalize(normal);
    const glm::vec3 v = glm::normalize(glm::vec3{frame.camera_position} - position);
    const glm::vec3 l{frame.sun_direction};
    const glm::vec3 direct = brdf_reference(m, n, v, l, kSunSinRadius) * glm::vec3{frame.sun_color} *
                             sun_occlusion_reference(frame, position, n, l, pattern);
    return direct + ibl_reference(m, n, v, kLitAmbient, radiance, kLitLutSize);
}

// brdf.glsl's Conductor.
struct ConductorParams {
    glm::vec3 f0{1.0f};
    glm::vec3 tint{1.0f};
    float roughness = 0.5f;
    float anisotropy = 0.0f;
};

constexpr float kF82Cosine = 1.0f / 7.0f;

// CPU copies of brdf.glsl's conductor functions.
glm::vec3 schlick_reference(glm::vec3 f0, float cosine)
{
    return f0 + ((1.0f - f0) * std::pow(1.0f - cosine, 5.0f));
}

glm::vec3 f82_factor_reference(glm::vec3 f0, glm::vec3 tint)
{
    return schlick_reference(f0, kF82Cosine) * (1.0f - tint) / (kF82Cosine * std::pow(1.0f - kF82Cosine, 6.0f));
}

glm::vec3 f82_reference(glm::vec3 f0, glm::vec3 tint, float cosine)
{
    return schlick_reference(f0, cosine) - (f82_factor_reference(f0, tint) * cosine * std::pow(1.0f - cosine, 6.0f));
}

float d_anisotropic_reference(float n_dot_h, float t_dot_h, float b_dot_h, float at, float ab)
{
    const glm::vec3 d{ab * t_dot_h, at * b_dot_h, at * ab * n_dot_h};
    const float w = at * ab / glm::dot(d, d);
    return at * ab * w * w / std::numbers::pi_v<float>;
}

glm::vec2 conductor_alphas_reference(const ConductorParams& m, float min_alpha)
{
    constexpr float kMinRoughness = 0.045f;
    const float roughness = std::clamp(m.roughness, kMinRoughness, 1.0f);
    const float alpha = roughness * roughness;
    const float anisotropy = std::clamp(m.anisotropy, -1.0f, 1.0f);
    return glm::max(alpha * glm::vec2{1.0f + anisotropy, 1.0f - anisotropy},
                    glm::vec2{std::max(kMinRoughness * kMinRoughness, min_alpha)});
}

glm::vec3 conductor_brdf_reference(const ConductorParams& m, glm::vec3 n, glm::vec3 t, glm::vec3 v, glm::vec3 l,
                                   float min_alpha)
{
    const float n_dot_l = glm::dot(n, l);
    if (n_dot_l <= 0.0f) {
        return glm::vec3{0.0f};
    }
    const glm::vec3 b = glm::cross(n, t);
    const glm::vec3 h = glm::normalize(l + v);
    const glm::vec3 tv{glm::dot(t, v), glm::dot(b, v), std::max(glm::dot(n, v), 1e-4f)};
    const glm::vec3 tl{glm::dot(t, l), glm::dot(b, l), n_dot_l};
    const glm::vec2 alphas = conductor_alphas_reference(m, min_alpha);
    const float d =
        d_anisotropic_reference(std::max(glm::dot(n, h), 0.0f), glm::dot(t, h), glm::dot(b, h), alphas.x, alphas.y);
    const float view = tl.z * glm::length(glm::vec3{alphas.x * tv.x, alphas.y * tv.y, tv.z});
    const float light = tv.z * glm::length(glm::vec3{alphas.x * tl.x, alphas.y * tl.y, tl.z});
    const float visibility = 0.5f / (view + light);
    return d * visibility * f82_reference(m.f0, m.tint, std::max(glm::dot(v, h), 0.0f)) * n_dot_l;
}

// CPU copy of lighting.glsl's image_based_light_conductor() in a uniform environment (where the bent reflection
// vector doesn't matter).
glm::vec3 conductor_ibl_reference(const ConductorParams& m, glm::vec3 n, glm::vec3 v, glm::vec3 irradiance,
                                  glm::vec3 radiance, std::uint32_t lut_size)
{
    constexpr float kMinRoughness = 0.045f;
    const float n_dot_v = std::clamp(glm::dot(n, v), 1e-4f, 1.0f);
    const glm::vec3 abc = brdf_lut_sample_reference(n_dot_v, std::clamp(m.roughness, kMinRoughness, 1.0f), lut_size);
    const glm::vec3 a = f82_factor_reference(m.f0, m.tint);
    const glm::vec3 single = (m.f0 * abc.x) + abc.y - (a * abc.z);
    const float missing = 1.0f - (abc.x + abc.y);
    const glm::vec3 f_average = m.f0 + ((1.0f - m.f0) / 21.0f) - (a / 126.0f);
    const glm::vec3 multiple = single * f_average / (1.0f - (missing * f_average)) * missing;
    return (single * radiance) + (multiple * irradiance);
}

// lighting.glsl's GroundProxy.
struct GroundParams {
    float height = 0.0f;
    glm::vec3 albedo{0.0f};
    float reach = 0.0f;
};

// CPU copies of lighting.glsl's local reflection proxies in the lit tests' setup (uniform environment kLitAmbient at
// every mip, no shadow map).
float ground_distance_reference(const GroundParams& g, glm::vec3 origin, glm::vec3 r)
{
    if (g.reach <= 0.0f || r.y > -1e-4f || origin.y < g.height) {
        return -1.0f;
    }
    return (g.height - origin.y) / r.y;
}

glm::vec3 ground_or_environment_reference(const FrameData& frame, const GroundParams& g, glm::vec3 origin,
                                          glm::vec3 r, float travelled)
{
    const float t = ground_distance_reference(g, origin, r);
    if (t < 0.0f) {
        return kLitAmbient;
    }
    const glm::vec3 p = origin + (t * r);
    const glm::vec3 l{frame.sun_direction};
    const glm::vec3 sun =
        glm::vec3{frame.sun_color} * sun_occlusion_reference(frame, p, glm::vec3{0.0f, 1.0f, 0.0f}, l) *
        std::max(l.y, 0.0f) / std::numbers::pi_v<float>;
    const glm::vec3 ground = g.albedo * (sun + kLitAmbient);
    const float x = std::clamp((travelled + t - (0.5f * g.reach)) / (0.5f * g.reach), 0.0f, 1.0f);
    const float fade = 1.0f - (x * x * (3.0f - (2.0f * x)));
    return glm::mix(kLitAmbient, ground, fade);
}

glm::vec3 glass_sphere_reference(const FrameData& frame, glm::vec3 centre, glm::vec3 tint, float ior,
                                 glm::vec3 contents, glm::vec3 p, glm::vec3 r, const GroundParams& g)
{
    constexpr float kMinRoughness = 0.045f;
    const glm::vec3 ns = glm::normalize(p - centre);
    const float cos_i = std::clamp(-glm::dot(r, ns), 0.0f, 1.0f);
    const float fresnel = fresnel_dielectric_reference(cos_i, ior);
    const glm::vec3 reflected = glm::reflect(r, ns);
    const glm::vec3 l{frame.sun_direction};
    glm::vec3 glint{0.0f};
    const float n_dot_l = glm::dot(ns, l);
    if (n_dot_l > 0.0f) {
        const glm::vec3 h = glm::normalize(l - r);
        const float alpha = std::max(kMinRoughness * kMinRoughness, kSunSinRadius);
        const float a2 = alpha * alpha;
        const float n_dot_h = std::max(glm::dot(ns, h), 0.0f);
        const float denominator = (n_dot_h * n_dot_h * (a2 - 1.0f)) + 1.0f;
        const float d = a2 / (std::numbers::pi_v<float> * denominator * denominator);
        glint = d * v_smith_reference(std::max(cos_i, 1e-4f), n_dot_l, alpha) *
                fresnel_dielectric_reference(std::max(glm::dot(-r, h), 0.0f), ior) * n_dot_l *
                glm::vec3{frame.sun_color};
    }
    const glm::vec3 mirrored = fresnel * ground_or_environment_reference(frame, g, p, reflected, 0.0f);
    const float sin_t = std::sqrt(1.0f - (cos_i * cos_i)) / ior;
    const float cos_t = std::sqrt(std::max(1.0f - (sin_t * sin_t), 0.0f));
    const float straight = 2.0f * std::max(glm::dot(centre - p, r), 0.0f);
    const glm::vec3 behind = ground_or_environment_reference(frame, g, p + (r * straight), r, 0.0f);
    // The contents (lighting.glsl): average swirl colour at fixed coverage, lit like a diffuse surface; the
    // uniform environment stands in for the irradiance cube.
    const float coverage =
        0.6f * (std::max({contents.r, contents.g, contents.b}) > 0.001f ? 1.0f : 0.0f);
    const glm::vec3 contents_radiance =
        contents * (kLitAmbient + (glm::vec3{frame.sun_color} * std::max(l.y, 0.0f) / std::numbers::pi_v<float>));
    const glm::vec3 through = glm::mix(glm::pow(tint, glm::vec3{cos_t}) * behind, contents_radiance, coverage);
    return glint + mirrored + ((1.0f - fresnel) * (1.0f - fresnel) * through);
}

glm::vec3 local_reflection_reference(const FrameData& frame, glm::vec3 origin, glm::vec3 r, float roughness,
                                     const GroundParams& g, bool trace_spheres)
{
    float nearest = 1e30f;
    int hit = -1;
    const int count = std::min(static_cast<int>(frame.shadow.y), static_cast<int>(kMaxSunOccluders));
    for (int i = 0; i < count; ++i) {
        const glm::vec4 sphere = frame.occluder_spheres[static_cast<std::size_t>(i)];
        const glm::vec3 to_centre = glm::vec3{sphere} - origin;
        const float along = glm::dot(to_centre, r);
        const float miss2 = glm::dot(to_centre, to_centre) - (along * along);
        const float r2 = sphere.w * sphere.w;
        const glm::vec4 glass = frame.occluder_glass[static_cast<std::size_t>(i)];
        const glm::vec4 lens = frame.occluder_lens[static_cast<std::size_t>(i)];
        const glm::vec3 contents{lens.y, lens.z, lens.w};
        const bool neutral = std::abs(glass.a - 1.0f) < 1e-4f &&
                             glm::all(glm::greaterThan(glm::vec3{glass}, glm::vec3{1.0f - 1e-4f})) &&
                             glm::all(glm::lessThanEqual(contents, glm::vec3{0.001f}));
        if (sphere.w <= 0.0f || neutral || along <= 0.0f || miss2 >= r2 || glm::dot(to_centre, to_centre) <= r2) {
            continue;
        }
        const float t = along - std::sqrt(r2 - miss2);
        if (t < nearest) {
            nearest = t;
            hit = i;
        }
    }
    const float ground = ground_distance_reference(g, origin, r);
    const glm::vec3 past_spheres = ground_or_environment_reference(frame, g, origin, r, 0.0f);
    const float x = std::clamp((roughness - 0.25f) / 0.35f, 0.0f, 1.0f);
    const float sharpness = 1.0f - (x * x * (3.0f - (2.0f * x)));
    if (trace_spheres && hit >= 0 && (ground < 0.0f || nearest < ground) && sharpness > 0.0f) {
        const auto i = static_cast<std::size_t>(hit);
        const glm::vec4 sphere = frame.occluder_spheres[i];
        const glm::vec4 glass = frame.occluder_glass[i];
        const glm::vec4 lens = frame.occluder_lens[i];
        const glm::vec3 ball =
            glass_sphere_reference(frame, glm::vec3{sphere}, glm::vec3{glass}, glass.a,
                                   glm::vec3{lens.y, lens.z, lens.w}, origin + (nearest * r), r, g);
        return glm::mix(past_spheres, ball, sharpness);
    }
    return past_spheres;
}

// CPU copy of shade_conductor() in the lit tests' setup (no shadow map, uniform environment), with the bent
// reflection vector and the local reflection proxies (the frame's spheres unless `trace_spheres` is false, `ground`).
glm::vec3 conductor_lit_reference(const FrameData& frame, const ConductorParams& m, glm::vec3 position, glm::vec3 n,
                                  glm::vec3 t, const GroundParams& ground = {}, bool trace_spheres = true)
{
    constexpr float kMinRoughness = 0.045f;
    const glm::vec3 v = glm::normalize(glm::vec3{frame.camera_position} - position);
    const glm::vec3 l{frame.sun_direction};
    const float roughness = std::clamp(m.roughness, kMinRoughness, 1.0f);
    const float anisotropy = std::clamp(m.anisotropy, -1.0f, 1.0f);
    const glm::vec3 smooth = anisotropy >= 0.0f ? glm::cross(n, t) : t;
    const glm::vec3 anisotropic_normal = glm::cross(glm::cross(smooth, v), smooth);
    const float bend = std::abs(anisotropy) * std::clamp(5.0f * roughness, 0.0f, 1.0f);
    const glm::vec3 bent = glm::length(anisotropic_normal) > 1e-4f
                               ? glm::normalize(glm::mix(n, glm::normalize(anisotropic_normal), bend))
                               : n;
    const glm::vec3 r = glm::reflect(-v, bent);
    const glm::vec3 radiance = local_reflection_reference(frame, position, r, roughness, ground, trace_spheres);
    return (conductor_brdf_reference(m, n, t, v, l, kSunSinRadius) * glm::vec3{frame.sun_color} *
            sun_occlusion_reference(frame, position, n, l)) +
           conductor_ibl_reference(m, n, v, kLitAmbient, radiance, kLitLutSize);
}

// CPU copy of lighting.glsl's probe_reflection() box projection: the sample direction from the capture
// `anchor` for the unit ray `r` from `position`, intersected with the probe box (centre + half extents). A zero
// half extent means no box: the ray itself.
glm::vec3 probe_box_direction_reference(glm::vec3 position, glm::vec3 r, glm::vec3 anchor, glm::vec3 centre,
                                        glm::vec3 half_extents)
{
    if (!glm::all(glm::greaterThan(half_extents, glm::vec3{0.0f}))) {
        return r;
    }
    const glm::vec3 planes = glm::mix(centre + half_extents, centre - half_extents, glm::lessThan(r, glm::vec3{0.0f}));
    const glm::vec3 distances =
        glm::mix(glm::vec3{1e30f}, (planes - position) / r, glm::greaterThan(glm::abs(r), glm::vec3{1e-6f}));
    const float distance = std::min({distances.x, distances.y, distances.z});
    if (distance <= 0.0f || distance >= 1e29f) {
        return r;
    }
    return glm::normalize((position + (r * distance)) - anchor);
}

// A + B on the BRDF LUT's smoothest row (roughness 1/64): Smith masking is negligible there (measured >= 0.9995).
constexpr float kSmoothReflectance = 0.99f;
// The GPU irradiance reads prefiltered environment mips (filtered importance sampling), which blur the ground's
// blend into the sky across the horizon: 2.2% on the ground-facing (-Y) face, <= 1% elsewhere (HANDBOOK F-022).
constexpr float kIrradianceTolerance = 3.5e-2f;
// The roughest specular mip reads blurred environment mips too; with no mip bias and 4096 samples it is within 1%
// on every face (HANDBOOK F-022, which also has the numbers with the bias and fewer samples).
constexpr float kSpecularTolerance = 2.5e-2f;

// specular.comp's estimator for one direction `n` (= v) and perceptual roughness, with GGX samples read from
// environment_reference() itself (no cube, no mips) and many more of them.
glm::vec3 specular_reference(glm::vec3 n, float roughness)
{
    constexpr std::uint32_t kSamples = 16384;
    const float alpha = roughness * roughness;
    const glm::mat3 frame = tangent_frame_reference(n);
    glm::vec3 sum{0.0f};
    float weight = 0.0f;
    for (std::uint32_t i = 0; i < kSamples; ++i) {
        const glm::vec3 h = sample_ggx_reference(hammersley_reference(i, kSamples), alpha);
        const glm::vec3 l = (2.0f * h.z * h) - glm::vec3{0.0f, 0.0f, 1.0f};
        if (l.z > 0.0f) {
            sum += environment_reference(glm::normalize(frame * l)) * l.z;
            weight += l.z;
        }
    }
    return sum / weight;
}

// Irradiance (E / pi) of the procedural environment around `n`, integrated finely on the CPU: a stratified
// 128 × 128 grid of cosine-weighted directions, each read from environment_reference() itself (no cube, no mips).
glm::vec3 irradiance_reference(glm::vec3 n)
{
    constexpr std::uint32_t kGrid = 128;
    const glm::mat3 frame = tangent_frame_reference(n);
    glm::dvec3 sum{0.0};
    for (std::uint32_t j = 0; j < kGrid; ++j) {
        for (std::uint32_t i = 0; i < kGrid; ++i) {
            const glm::vec2 xi = (glm::vec2{i, j} + 0.5f) / static_cast<float>(kGrid);
            sum += glm::dvec3{environment_reference(glm::normalize(frame * sample_cosine_reference(xi)))};
        }
    }
    return glm::vec3{sum / static_cast<double>(kGrid * kGrid)};
}

// The image-based lighting maps (HANDBOOK A-039).
// - White furnace: under a uniform environment of radiance L, every irradiance texel and every texel of every
//   specular mip equals L (both are normalized averages of L), and the BRDF LUT doesn't create energy (A, B >= 0,
//   A + B <= 1); a nearly smooth surface reflects almost everything.
// - The LUT matches the CPU integration with the same samples, texel for texel.
// - The irradiance of the procedural environment matches a fine CPU integration at the centre of every face: checks
//   the convolution's orientation and cosine weighting, not just its normalization.
void test_ibl(const GpuContext& gpu, Checker& c)
{
    log::info("Self test: image-based lighting (white furnace, BRDF LUT, irradiance)");
    auto cache = PipelineCache::create(gpu, {});
    if (!c.expect(cache, "pipeline cache created")) {
        return;
    }
    constexpr glm::vec3 kRadiance{0.5f, 1.0f, 2.0f};
    constexpr std::uint32_t kLutSize = 32;
    auto furnace = Environment::create(gpu, *cache,
                                       {.size = 16,
                                        .irradiance_size = 8,
                                        .specular_size = 16,
                                        .specular_mips = 5,
                                        .brdf_lut_size = kLutSize,
                                        .uniform_radiance = kRadiance});
    if (!c.expect(furnace, "uniform environment generated")) {
        return;
    }

    // Worst relative error of `texels` against `expected`; infinite for no texels or a NaN.
    const auto worst_error = [](std::span<const glm::vec4> texels, glm::vec3 expected) {
        float worst = texels.empty() ? std::numeric_limits<float>::infinity() : 0.0f;
        for (const glm::vec4& texel : texels) {
            const glm::vec3 e = glm::abs(glm::vec3{texel} - expected) / expected;
            const bool finite = std::isfinite(e.r) && std::isfinite(e.g) && std::isfinite(e.b);
            worst = finite ? std::max({worst, e.r, e.g, e.b}) : std::numeric_limits<float>::infinity();
        }
        return worst;
    };
    constexpr float kTolerance = 2e-3f; // fp16 storage plus summation order
    const float irradiance_error = worst_error(read_image_mip(gpu, c, furnace->irradiance(), 0), kRadiance);
    float specular_error = 0.0f;
    for (std::uint32_t mip = 0; mip < furnace->specular().mip_levels(); ++mip) {
        const std::vector<glm::vec4> texels = read_image_mip(gpu, c, furnace->specular(), mip);
        specular_error = std::max(specular_error, worst_error(texels, kRadiance));
    }
    log::info("         white furnace: worst relative error irradiance {:.2e}, specular (all {} mips) {:.2e}",
              irradiance_error, furnace->specular().mip_levels(), specular_error);
    c.check(irradiance_error < kTolerance, "white furnace: every irradiance texel equals the uniform radiance");
    c.check(specular_error < kTolerance, "white furnace: every texel of every specular mip equals the radiance");

    const std::vector<glm::vec4> lut = read_image_mip(gpu, c, furnace->brdf_lut(), 0);
    if (lut.size() != std::size_t{kLutSize} * kLutSize) {
        c.check(false, std::format("BRDF LUT read back with {} texels, expected {}", lut.size(), kLutSize * kLutSize));
        return;
    }
    bool bounded = true;
    float worst_lut = 0.0f;
    float smooth_min = std::numeric_limits<float>::infinity(); // A + B on the smoothest row
    for (std::uint32_t y = 0; y < kLutSize; ++y) {
        for (std::uint32_t x = 0; x < kLutSize; ++x) {
            const glm::vec3 actual{lut[(y * kLutSize) + x]};
            const glm::vec2 centre = (glm::vec2{x, y} + 0.5f) / static_cast<float>(kLutSize);
            const glm::vec3 expected = brdf_lut_reference(centre.x, centre.y);
            const glm::vec3 error = glm::abs(actual - expected);
            worst_lut = std::isfinite(error.x) && std::isfinite(error.y) && std::isfinite(error.z)
                            ? std::max({worst_lut, error.x, error.y, error.z})
                            : std::numeric_limits<float>::infinity();
            // C weighs μ (1 - μ)^6 <= 6^6 / 7^7 ≈ 0.057 by the same weights as A + B.
            bounded = bounded && actual.x >= 0.0f && actual.y >= 0.0f && actual.x + actual.y <= 1.0f + kTolerance &&
                      actual.z >= 0.0f && actual.z <= (0.057f * (actual.x + actual.y)) + kTolerance;
            if (y == 0) {
                smooth_min = std::min(smooth_min, actual.x + actual.y);
            }
        }
    }
    log::info("         BRDF LUT {}²: worst absolute error {:.2e}, smoothest row A + B >= {:.4f}", kLutSize, worst_lut,
              smooth_min);
    c.check(bounded, "BRDF LUT: scale and bias are non-negative and A + B <= 1; the F82 term C is within its bounds");
    c.check(worst_lut < kTolerance, "BRDF LUT matches the CPU integration texel for texel");
    c.check(smooth_min > kSmoothReflectance, "BRDF LUT: a nearly smooth surface reflects almost all light");

    constexpr std::uint32_t kIrradianceSize = 8;
    auto procedural = Environment::create(gpu, *cache,
                                          {.size = 64,
                                           .irradiance_size = kIrradianceSize,
                                           .specular_size = 8,
                                           .specular_mips = 4, // the last (roughness 1) is 1², at the face centres
                                           .brdf_lut_size = 4});
    if (!c.expect(procedural, "procedural environment generated")) {
        return;
    }
    const std::vector<glm::vec4> irradiance = read_image_mip(gpu, c, procedural->irradiance(), 0);
    constexpr std::size_t kIrradianceTexels = std::size_t{kIrradianceSize} * kIrradianceSize * 6;
    if (irradiance.size() != kIrradianceTexels) {
        c.check(false, std::format("irradiance read back with {} texels, expected {}", irradiance.size(),
                                   kIrradianceTexels));
        return;
    }
    constexpr std::uint32_t kTexel = kIrradianceSize / 2; // just off the face centre
    float worst_irradiance = 0.0f;
    for (std::uint32_t face = 0; face < 6; ++face) {
        const glm::vec2 st = ((glm::vec2{kTexel} + 0.5f) / static_cast<float>(kIrradianceSize) * 2.0f) - 1.0f;
        const glm::vec3 n = glm::normalize(cube_direction_reference(face, st));
        const glm::vec3 expected = irradiance_reference(n);
        const glm::vec3 actual{irradiance[(((face * kIrradianceSize) + kTexel) * kIrradianceSize) + kTexel]};
        const glm::vec3 error = glm::abs(actual - expected) / expected;
        log::info("         face {}: irradiance ({:.4f}, {:.4f}, {:.4f}), reference ({:.4f}, {:.4f}, {:.4f})", face,
                  actual.r, actual.g, actual.b, expected.r, expected.g, expected.b);
        worst_irradiance = std::isfinite(error.r) && std::isfinite(error.g) && std::isfinite(error.b)
                               ? std::max({worst_irradiance, error.r, error.g, error.b})
                               : std::numeric_limits<float>::infinity();
    }
    c.check(worst_irradiance < kIrradianceTolerance,
            std::format("irradiance of the procedural environment matches the CPU integration ({:.2e})",
                        worst_irradiance));

    // The roughest specular mip (roughness 1, one texel per face, along the face axis) against specular.comp's
    // estimator evaluated on the analytic environment; the sharp environment along the axis must differ clearly,
    // or this check couldn't tell a convolution from a copy.
    const Image& specular = procedural->specular();
    const std::vector<glm::vec4> roughest = read_image_mip(gpu, c, specular, specular.mip_levels() - 1);
    if (roughest.size() != 6) {
        c.check(false, std::format("roughest specular mip read back with {} texels, expected 6", roughest.size()));
        return;
    }
    float worst_specular = 0.0f;
    float sharpest_difference = 0.0f;
    for (std::uint32_t face = 0; face < 6; ++face) {
        const glm::vec3 n = glm::normalize(cube_direction_reference(face, glm::vec2{0.0f}));
        const glm::vec3 expected = specular_reference(n, 1.0f);
        const glm::vec3 actual{roughest[face]};
        const glm::vec3 error = glm::abs(actual - expected) / expected;
        const glm::vec3 sharp = environment_reference(n);
        log::info("         face {}: rough specular ({:.4f}, {:.4f}, {:.4f}), reference ({:.4f}, {:.4f}, {:.4f}), "
                  "sharp ({:.4f}, {:.4f}, {:.4f})",
                  face, actual.r, actual.g, actual.b, expected.r, expected.g, expected.b, sharp.r, sharp.g, sharp.b);
        worst_specular = std::isfinite(error.r) && std::isfinite(error.g) && std::isfinite(error.b)
                             ? std::max({worst_specular, error.r, error.g, error.b})
                             : std::numeric_limits<float>::infinity();
        const glm::vec3 difference = glm::abs(sharp - expected) / expected;
        sharpest_difference = std::max({sharpest_difference, difference.r, difference.g, difference.b});
    }
    c.check(sharpest_difference > 10.0f * kSpecularTolerance,
            "the roughest specular reference differs clearly from the sharp environment");
    c.check(worst_specular < kSpecularTolerance,
            std::format("roughest specular mip matches specular.comp's estimator on the CPU ({:.2e})", worst_specular));
}

// GPU resources for test_lit_meshes(), created together so the test body stays short.
struct LitTestResources {
    MeshPool pool;
    Buffer frame_data;
    Image output;
    Image depth;
    PipelineCache cache;
    Environment environment;
    ShadowMap shadow_map; // cleared (no shadows) unless a test draws into it
    LitPipelines pipelines;
    MeshRange box;
    std::uint32_t pattern_material = 0; // transparent, with sun_transmittance_test.frag
};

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

// Renders a near red box (model `near_model`) and then a larger green box (z from -4.5 to -1.5, x and y within
// ±1.5) behind it through record_mesh_draws(), the renderer's recording path, after drawing them into the shadow map
// with record_shadow_pass() if `shadows`. `extra` draws are appended to the list. Returns every pixel, row after row;
// empty on failure.
std::vector<glm::vec4> render_lit_box_pixels(const GpuContext& gpu, Checker& c, LitTestResources& r, VkExtent2D extent,
                                             const glm::mat4& near_model, const MaterialParams& near_material,
                                             bool shadows, std::span<const MeshDraw> extra = {})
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

// render_lit_box_pixels() without shadows: the centre and a corner pixel. Empty on failure.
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

// Checks the centre pixel of render_lit_boxes() against the CPU lighting reference for the near box's front face:
// back-face culling (an inside face would get no direct light), reverse-Z depth testing (the far box is drawn after
// the near one and must lose), and the lighting math. Runs with a normal and a mirrored (negative X scale) near box:
// the mirrored one must render identically, through the clockwise-front-face pipeline.
void test_lit_meshes(const GpuContext& gpu, Checker& c)
{
    log::info("Self test: lit meshes (culling, depth, lighting, mirrored models)");
    constexpr VkExtent2D kExtent{.width = 33, .height = 33};
    auto resources = create_lit_test_resources(gpu, c, kExtent);
    if (!resources) {
        return;
    }
    LitTestResources& r = *resources;

    // Camera on +Z looking at the origin; the sun shines from the camera's side, onto the boxes' +Z faces.
    const Camera camera{.position = {0.0f, 0.0f, 5.0f}};
    const SunLight sun{.direction = {0.0f, 0.3f, 1.0f}, .color = glm::vec3{3.0f}};
    const FrameData data = make_frame_data(camera, 1.0f, sun, 0.0f);
    if (r.frame_data.write(std::as_bytes(std::span{&data, 1})) != VK_SUCCESS) {
        c.check(false, "frame data written");
        return;
    }
    const MaterialParams near_material{.albedo = {0.8f, 0.1f, 0.1f}, .roughness = 0.4f};
    // The centre pixel looks straight down -Z onto the near box's +Z face at z = 0.5.
    const glm::vec3 expected = lit_reference(data, near_material, {0.0f, 0.0f, 0.5f}, {0.0f, 0.0f, 1.0f});
    for (const bool mirrored : {false, true}) {
        const glm::mat4 near_model = glm::scale(glm::mat4{1.0f}, glm::vec3{mirrored ? -0.5f : 0.5f, 0.5f, 0.5f});
        const auto pixels = render_lit_boxes(gpu, c, r, kExtent, near_model, near_material);
        if (!pixels) {
            return;
        }
        const auto [centre, corner] = *pixels;
        log::info("         {:8}: centre ({:.4f}, {:.4f}, {:.4f}), reference ({:.4f}, {:.4f}, {:.4f})",
                  mirrored ? "mirrored" : "normal", centre.r, centre.g, centre.b, expected.r, expected.g, expected.b);
        const glm::vec3 error = glm::abs(centre - expected) / glm::max(expected, glm::vec3{0.05f});
        c.check(glm::all(glm::lessThan(error, glm::vec3{1e-3f})),
                mirrored ? "mirrored near box: centre pixel is its lit front face"
                         : "centre pixel is the near box's lit front face (culling, depth and lighting match)");
        c.check(corner == glm::vec3{0.0f}, "pixels outside the boxes keep the clear color");
    }
}

// Screen-space ambient occlusion (ambient_occlusion.hpp) on a 1 m block standing on a wide floor, seen from above: the
// floor against the block's foot darkens, the open floor stays as it was, and what the sun adds is the same either way.
// Without FrameData::shadow.z the bound image must not be read at all.
void test_ambient_occlusion(const GpuContext& gpu, Checker& c)
{
    log::info("Self test: screen-space ambient occlusion");
    constexpr VkExtent2D kExtent{.width = 257, .height = 257};
    constexpr std::size_t kPixels = std::size_t{kExtent.width} * kExtent.height;
    auto resources = create_lit_test_resources(gpu, c, kExtent);
    if (!resources) {
        return;
    }
    LitTestResources& r = *resources;
    // Its own depth: the offscreen helper takes r.depth over without waiting for earlier uses.
    auto depth = Image::create(gpu, {.format = VK_FORMAT_D32_SFLOAT,
                                     .extent = kExtent,
                                     .usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | kAmbientOcclusionDepthUsage,
                                     .aspect = VK_IMAGE_ASPECT_DEPTH_BIT,
                                     .debug_name = "self-test ambient occlusion depth"});
    auto images = AmbientOcclusionImages::create(gpu, kExtent);
    auto pass = AmbientOcclusion::create(gpu, r.cache, VK_FORMAT_D32_SFLOAT);
    if (!c.expect(depth, "ambient occlusion depth created") || !c.expect(images, "ambient occlusion images created") ||
        !c.expect(pass, "ambient occlusion pipelines created")) {
        return;
    }
    const Camera camera{.position = {0.0f, 4.0f, 5.0f}, .orientation = yaw_pitch_orientation(0.0f, -0.7f)};
    const std::array draws{
        MeshDraw{.model = glm::scale(glm::translate(glm::mat4{1.0f}, glm::vec3{0.0f, -0.5f, 0.0f}),
                                     glm::vec3{8.0f, 0.5f, 8.0f}),
                 .mesh = r.box,
                 .color = glm::vec4{0.5f, 0.5f, 0.5f, 1.0f},
                 .roughness = 1.0f},
        MeshDraw{.model = glm::scale(glm::translate(glm::mat4{1.0f}, glm::vec3{0.0f, 0.5f, 0.0f}), glm::vec3{0.5f}),
                 .mesh = r.box,
                 .color = glm::vec4{0.5f, 0.5f, 0.5f, 1.0f},
                 .roughness = 1.0f},
    };
    const AmbientOcclusionInput input{.visibility = images->visibility.view(), .sampler = pass->samplers.depth.handle()};
    glm::mat4 view_projection{1.0f};
    const auto render = [&](float sun_strength, bool enabled) {
        FrameData data = make_frame_data(
            camera, 1.0f, SunLight{.direction = {0.3f, 1.0f, 0.6f}, .color = glm::vec3{sun_strength}}, 0.0f);
        data.shadow.z = enabled ? 1.0f : 0.0f;
        view_projection = data.projection * data.view;
        std::vector<glm::vec4> pixels;
        if (r.frame_data.write(std::as_bytes(std::span{&data, 1})) != VK_SUCCESS) {
            c.check(false, "frame data written");
            return pixels;
        }
        const std::vector<std::byte> bytes =
            read_back(gpu, c, kPixels * sizeof(glm::vec4), [&](VkCommandBuffer cmd, VkBuffer dst) {
                testing::test_barrier(
                    cmd, depth->handle(), VK_IMAGE_ASPECT_DEPTH_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                    VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE,
                    VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                    VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);
                record_ambient_occlusion(cmd, *pass, *images, *depth, r.pipelines, r.pool,
                                         r.frame_data.device_address(), draws);
                record_offscreen_test(cmd, dst, r.output, &r.depth, [&](VkCommandBuffer scene) {
                    record_mesh_draws(scene, r.pipelines, r.pool, r.environment, r.shadow_map,
                                      r.frame_data.device_address(), draws, MaterialPass::Opaque, {}, false, {}, input);
                });
            });
        if (bytes.size() == kPixels * sizeof(glm::vec4)) {
            pixels.resize(kPixels);
            std::memcpy(pixels.data(), bytes.data(), bytes.size());
        }
        return pixels;
    };
    const std::vector<glm::vec4> plain = render(0.0f, false);
    const std::vector<glm::vec4> occluded = render(0.0f, true);
    const std::vector<glm::vec4> sunny = render(3.0f, false);
    const std::vector<glm::vec4> sunny_occluded = render(3.0f, true);
    if (plain.empty() || occluded.empty() || sunny.empty() || sunny_occluded.empty()) {
        return;
    }
    const auto pixel = [&](glm::vec3 world) {
        const glm::vec4 clip = view_projection * glm::vec4{world, 1.0f};
        const glm::vec2 at = (glm::vec2{clip} / clip.w * 0.5f + 0.5f) * glm::vec2{kExtent.width, kExtent.height};
        return (static_cast<std::size_t>(at.y) * kExtent.width) + static_cast<std::size_t>(at.x);
    };
    const std::size_t foot = pixel({0.0f, 0.0f, 0.56f}); // the floor 6 cm in front of the block
    const std::size_t near = pixel({0.0f, 0.0f, 0.9f});
    const std::size_t open = pixel({0.0f, 0.0f, 2.2f}); // past the radius from the block
    const auto kept = [&](std::size_t i) { return occluded[i].g / plain[i].g; };
    log::info("         ambient light kept: at the foot {:.3f}, 40 cm out {:.3f}, open floor {:.3f}", kept(foot),
              kept(near), kept(open));
    c.check(kept(foot) > 0.4f && kept(foot) < 0.8f, "the floor at a block's foot loses ambient light");
    c.check(kept(near) > kept(foot) + 0.05f && kept(near) < 0.99f, "the shade fades away from the block");
    c.check(std::abs(kept(open) - 1.0f) < 0.02f, "the open floor keeps its ambient light");
    const float sun = sunny[foot].g - plain[foot].g;
    const float sun_occluded = sunny_occluded[foot].g - occluded[foot].g;
    c.check(sun > 0.1f && std::abs(sun - sun_occluded) < 1e-3f * sun, "ambient occlusion leaves sunlight alone");
}

// Ray against the box of procgen::box(1) (half extents 1) under `model`: the entry distance along `direction` (world
// units of `direction`'s length) and the entered face (axis 0-2, and whether it is the + side), or none (a miss, or
// the origin inside).
struct BoxHit {
    float t = 0.0f;
    int axis = 0;
    bool positive = false;
};
std::optional<BoxHit> ray_box(const glm::mat4& model, glm::vec3 origin, glm::vec3 direction)
{
    const glm::mat4 inverse = glm::inverse(model);
    const glm::vec3 o{inverse * glm::vec4{origin, 1.0f}};
    const glm::vec3 d{inverse * glm::vec4{direction, 0.0f}};
    BoxHit hit{.t = -std::numeric_limits<float>::infinity()};
    float exit = std::numeric_limits<float>::infinity();
    for (int axis = 0; axis < 3; ++axis) {
        if (std::abs(d[axis]) < 1e-12f) {
            if (std::abs(o[axis]) > 1.0f) {
                return std::nullopt;
            }
            continue;
        }
        const float near = (-std::copysign(1.0f, d[axis]) - o[axis]) / d[axis];
        const float far = (std::copysign(1.0f, d[axis]) - o[axis]) / d[axis];
        if (near > hit.t) {
            hit = {.t = near, .axis = axis, .positive = d[axis] < 0.0f};
        }
        exit = std::min(exit, far);
    }
    if (hit.t > exit || hit.t <= 0.0f) {
        return std::nullopt;
    }
    return hit;
}

// The motion pass (motion_vectors.hpp) through its production recording, after the renderer's scene pass
// (record_mesh_draws(), so it tests against the same depth), against a CPU reference: the ray through each pixel
// centre, the nearest box it hits, and that box's point under the previous model and camera. Checked on every
// pixel whose neighbourhood (±0.45 px) hits the same draw, so rasterization's edge rule doesn't matter.
void test_motion_vectors(const GpuContext& gpu, Checker& c)
{
    log::info("Self test: TAA motion vectors (dynamic draws, previous models, occlusion)");
    constexpr std::uint32_t kSize = 48;
    constexpr VkExtent2D kExtent{.width = kSize, .height = kSize};
    constexpr std::size_t kPixels = std::size_t{kSize} * kSize;
    auto resources = create_lit_test_resources(gpu, c, kExtent);
    if (!resources) {
        return;
    }
    LitTestResources& r = *resources;
    auto pipelines = MotionVectorPipelines::create(gpu, r.cache, VK_FORMAT_D32_SFLOAT);
    auto motion = Image::create(gpu, {.format = kMotionVectorFormat,
                                      .extent = kExtent,
                                      .usage = kMotionVectorUsage | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                                      .debug_name = "self-test motion vectors"});
    if (!c.expect(pipelines, "motion vector pipelines created") || !c.expect(motion, "motion image created")) {
        return;
    }

    const Camera camera{.position = {0.0f, 0.0f, 5.0f}};
    const FrameData still = make_frame_data(camera, 1.0f, SunLight{}, 0.0f);

    // Renders `draws` (the scene pass, then the motion pass) and reads the motion image back.
    const auto render = [&](const FrameData& data, std::span<const MeshDraw> draws) {
        std::vector<glm::vec4> texels;
        if (r.frame_data.write(std::as_bytes(std::span{&data, 1})) != VK_SUCCESS) {
            c.check(false, "frame data written");
            return texels;
        }
        bool recorded = false;
        const auto record = [&](VkCommandBuffer cmd, VkBuffer dst) {
            testing::detail::begin_offscreen_rendering(cmd, r.output, &r.depth);
            record_mesh_draws(cmd, r.pipelines, r.pool, r.environment, r.shadow_map, r.frame_data.device_address(),
                              draws);
            vkCmdEndRendering(cmd);
            recorded = record_motion_vectors(cmd, *pipelines, r.pool, *motion, r.depth,
                                             r.frame_data.device_address(), draws);
            if (!recorded) {
                return;
            }
            testing::test_barrier(cmd, motion->handle(), VK_IMAGE_ASPECT_COLOR_BIT,
                                  VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                  VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_NONE,
                                  VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
            const VkBufferImageCopy region{
                .imageSubresource = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .layerCount = 1},
                .imageExtent = {.width = kSize, .height = kSize, .depth = 1},
            };
            vkCmdCopyImageToBuffer(cmd, motion->handle(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst, 1, &region);
        };
        const std::vector<std::byte> result = read_back(gpu, c, kPixels * 4 * sizeof(std::uint16_t), record);
        if (!recorded || result.size() != kPixels * 4 * sizeof(std::uint16_t)) {
            c.check(recorded, "the motion pass recorded the dynamic draws");
            return texels;
        }
        std::vector<std::uint16_t> halves(kPixels * 4);
        std::memcpy(halves.data(), result.data(), result.size());
        texels.resize(kPixels);
        for (std::size_t i = 0; i < kPixels; ++i) {
            for (glm::length_t channel = 0; channel < 4; ++channel) {
                texels[i][channel] = glm::unpackHalf1x16(halves[(i * 4) + static_cast<std::size_t>(channel)]);
            }
        }
        return texels;
    };

    // The ray through a point of the image (pixels, y down as in the framebuffer).
    const auto ray = [&](const FrameData& data, glm::vec2 pixel) {
        const glm::vec2 ndc = (pixel / static_cast<float>(kSize)) * 2.0f - 1.0f;
        glm::vec4 near = data.inverse_view_projection * glm::vec4{ndc, 1.0f, 1.0f};
        near /= near.w;
        return std::pair{camera.position, glm::vec3{near} - camera.position};
    };
    // The draw (index) the ray through `pixel` hits first, and where.
    const auto nearest = [&](const FrameData& data, std::span<const MeshDraw> draws, glm::vec2 pixel) {
        const auto [origin, direction] = ray(data, pixel);
        std::optional<std::pair<std::size_t, BoxHit>> best;
        for (std::size_t i = 0; i < draws.size(); ++i) {
            const auto hit = ray_box(draws[i].model, origin, direction);
            if (hit && (!best || hit->t < best->second.t)) {
                best = std::pair{i, *hit};
            }
        }
        return best;
    };
    const auto to_pixels = [](glm::vec4 clip) {
        return ((glm::vec2{clip} / clip.w) * 0.5f + 0.5f) * static_cast<float>(kSize);
    };
    const auto drawn = [](glm::vec4 clip) { return clip.w > 0.0f && clip.z <= clip.w; };
    // motion.frag's texel for the surface point `world` of `draw` seen at pixel centre `pixel`.
    const auto expected_texel = [&](const FrameData& data, const MeshDraw& draw, glm::vec3 world, glm::vec2 pixel) {
        const glm::vec4 object = glm::inverse(draw.model) * glm::vec4{world, 1.0f};
        const glm::vec4 previous_clip = data.previous_view_projection * (draw.previous_model * object);
        const auto identity = static_cast<float>(motion_identity(draw.renderer_index));
        if (!drawn(previous_clip)) {
            return glm::vec4{0.0f, 0.0f, kMotionInvalid, identity};
        }
        const glm::vec2 previous = to_pixels(previous_clip);
        const glm::vec4 camera_clip = data.previous_view_projection * glm::vec4{world, 1.0f};
        const float own = drawn(camera_clip) ? glm::length(to_pixels(camera_clip) - previous) : 60000.0f;
        return glm::vec4{pixel - previous, own, identity};
    };
    // Compares every stable pixel with the reference; returns how many were checked (0 on failure).
    const auto matches = [&](const FrameData& data, std::span<const MeshDraw> draws,
                             const std::vector<glm::vec4>& texels, std::string_view what) {
        if (texels.size() != kPixels) {
            return std::size_t{0};
        }
        std::size_t checked = 0;
        for (std::uint32_t y = 0; y < kSize; ++y) {
            for (std::uint32_t x = 0; x < kSize; ++x) {
                const glm::vec2 centre{static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f};
                const auto hit = nearest(data, draws, centre);
                const auto same = [&](glm::vec2 offset) {
                    const auto other = nearest(data, draws, centre + offset);
                    return hit.has_value() == other.has_value() && (!hit || hit->first == other->first);
                };
                if (!same({0.45f, 0.0f}) || !same({-0.45f, 0.0f}) || !same({0.0f, 0.45f}) ||
                    !same({0.0f, -0.45f})) {
                    continue; // on an edge: either side is right
                }
                glm::vec4 expected{0.0f}; // cleared: no dynamic object
                if (hit && draws[hit->first].dynamic) {
                    const auto [origin, direction] = ray(data, centre);
                    expected = expected_texel(data, draws[hit->first], origin + hit->second.t * direction, centre);
                }
                const glm::vec4 actual = texels[(std::size_t{y} * kSize) + x];
                const auto near_enough = [](float a, float e) { return std::abs(a - e) <= 0.02f + 2e-3f * std::abs(e); };
                if (!near_enough(actual.r, expected.r) || !near_enough(actual.g, expected.g) ||
                    !near_enough(actual.b, expected.b) || actual.a != expected.a) {
                    log::warn("{}: pixel ({}, {}) is ({:.3f}, {:.3f}, {:.3f}, {}), expected ({:.3f}, {:.3f}, {:.3f}, {})",
                              what, x, y, actual.r, actual.g, actual.b, actual.a, expected.r, expected.g, expected.b,
                              expected.a);
                    return std::size_t{0};
                }
                ++checked;
            }
        }
        return checked;
    };
    const auto texel_at = [&](const std::vector<glm::vec4>& texels, std::uint32_t x, std::uint32_t y) {
        return texels.size() == kPixels ? texels[(std::size_t{y} * kSize) + x]
                                        : glm::vec4{std::numeric_limits<float>::quiet_NaN()};
    };
    const auto box = [&](glm::vec3 position, glm::vec3 scale, bool dynamic, glm::mat4 previous,
                         std::uint32_t renderer_index) {
        return MeshDraw{.model = glm::scale(glm::translate(glm::mat4{1.0f}, position), scale),
                        .mesh = r.box,
                        .dynamic = dynamic,
                        .previous_model = previous,
                        .renderer_index = renderer_index};
    };
    const auto translated = [](glm::vec3 position, glm::vec3 scale) {
        return glm::scale(glm::translate(glm::mat4{1.0f}, position), scale);
    };
    constexpr std::uint32_t kCentre = kSize / 2;
    // One pixel at the front face of a box at the origin with half extent 0.8: 4.2 m from the camera.
    const float pixel_metres = 2.0f * 4.2f * std::tan(camera.vertical_fov * 0.5f) / static_cast<float>(kSize);

    { // A dynamic box moved one pixel to the right since the previous frame.
        const std::array draws{box({0.0f, 0.0f, 0.0f}, glm::vec3{0.8f}, true,
                                   translated({-pixel_metres, 0.0f, 0.0f}, glm::vec3{0.8f}), 3)};
        const auto texels = render(still, draws);
        const std::size_t checked = matches(still, draws, texels, "translated box");
        const glm::vec4 centre = texel_at(texels, kCentre, kCentre);
        c.check(checked > 100 && std::abs(centre.r - 1.0f) < 0.02f && std::abs(centre.g) < 0.02f &&
                    std::abs(centre.b - 1.0f) < 0.02f && centre.a == static_cast<float>(motion_identity(3)),
                std::format("a dynamic box moved one texel writes that motion inside it ({} pixels checked)", checked));
        c.check(texel_at(texels, 0, 0) == glm::vec4{0.0f},
                "outside the dynamic box the motion image is cleared (identity 0: no object)");
    }
    { // At rest under a still camera.
        const std::array draws{box({0.0f, 0.0f, 0.0f}, glm::vec3{0.8f}, true, translated({}, glm::vec3{0.8f}), 0)};
        const auto texels = render(still, draws);
        const glm::vec4 centre = texel_at(texels, kCentre, kCentre);
        c.check(matches(still, draws, texels, "still box") > 100 && glm::length(glm::vec3{centre}) < 1e-3f,
                "a still dynamic box under a still camera writes zero motion");
    }
    { // A still board receding from 2 m to 10 m, under a camera that moved sideways: per-fragment projection.
        FrameData moved = still;
        moved.previous_view_projection =
            make_frame_data(Camera{.position = {0.5f, 0.0f, 5.0f}}, 1.0f, SunLight{}, 0.0f).view_projection;
        const glm::mat4 board = translated({1.0f, 0.0f, -1.0f}, {0.3f, 0.5f, 4.0f});
        const std::array draws{MeshDraw{.model = board, .mesh = r.box, .dynamic = true, .previous_model = board}};
        const auto texels = render(moved, draws);
        const std::size_t checked = matches(moved, draws, texels, "receding board");
        // How far a vertex-interpolated motion would be off at the checked pixels: the board's -X face, split into
        // either diagonal's triangles, interpolating its corners' motions with the fragment's barycentrics.
        float worst_interpolated = 0.0f;
        for (std::uint32_t y = 0; y < kSize; ++y) {
            for (std::uint32_t x = 0; x < kSize; ++x) {
                const glm::vec2 centre{static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f};
                const auto hit = nearest(moved, draws, centre);
                if (!hit || hit->second.axis != 0) {
                    continue;
                }
                const auto [origin, direction] = ray(moved, centre);
                const glm::vec3 world = origin + hit->second.t * direction;
                const glm::vec3 object{glm::inverse(board) * glm::vec4{world, 1.0f}};
                const auto vertex_motion = [&](float oy, float oz) {
                    const glm::vec4 p = board * glm::vec4{object.x, oy, oz, 1.0f};
                    return to_pixels(still.view_projection * p) - to_pixels(moved.previous_view_projection * p);
                };
                const glm::vec2 truth = centre - to_pixels(moved.previous_view_projection * glm::vec4{world, 1.0f});
                // Barycentrics on the face (y, z in [-1, 1]); either diagonal.
                const float u = (object.y + 1.0f) * 0.5f;
                const float v = (object.z + 1.0f) * 0.5f;
                const glm::vec2 m00 = vertex_motion(-1.0f, -1.0f);
                const glm::vec2 m10 = vertex_motion(1.0f, -1.0f);
                const glm::vec2 m01 = vertex_motion(-1.0f, 1.0f);
                const glm::vec2 m11 = vertex_motion(1.0f, 1.0f);
                const glm::vec2 diagonal_a = u >= v ? m00 + u * (m10 - m00) + v * (m11 - m10)
                                                    : m00 + v * (m01 - m00) + u * (m11 - m01);
                const glm::vec2 diagonal_b = u + v <= 1.0f ? m00 + u * (m10 - m00) + v * (m01 - m00)
                                                           : m11 + (1.0f - u) * (m01 - m11) + (1.0f - v) * (m10 - m11);
                worst_interpolated = std::max(worst_interpolated, std::min(glm::length(diagonal_a - truth),
                                                                           glm::length(diagonal_b - truth)));
            }
        }
        c.check(checked > 20 && worst_interpolated > 0.25f,
                std::format("motion is projected per fragment across a face spanning depths ({} pixels checked; "
                            "vertex interpolation would be off by up to {:.2f} px)",
                            checked, worst_interpolated));
    }
    { // A dynamic box behind a static occluder (which writes no motion): written only where visible.
        const std::array draws{box({0.0f, 0.0f, 2.0f}, glm::vec3{0.3f}, false, glm::mat4{1.0f}, 0),
                               box({0.0f, 0.0f, 0.0f}, glm::vec3{1.0f}, true,
                                   translated({0.0f, -pixel_metres, 0.0f}, glm::vec3{1.0f}), 1)};
        const auto texels = render(still, draws);
        const std::size_t checked = matches(still, draws, texels, "occluded box");
        c.check(checked > 100 && texel_at(texels, kCentre, kCentre) == glm::vec4{0.0f} &&
                    texel_at(texels, kCentre, kCentre - 8).a == static_cast<float>(motion_identity(1)),
                "a dynamic box behind a static occluder is written only where it is visible");
    }
    { // Two dynamic boxes overlapping, moving differently: the nearer one's motion wins, whatever the draw order.
        const std::array draws{box({0.0f, 0.0f, 0.0f}, glm::vec3{1.0f}, true,
                                   translated({-pixel_metres, 0.0f, 0.0f}, glm::vec3{1.0f}), 5),
                               box({0.0f, 0.0f, 1.5f}, glm::vec3{0.4f}, true,
                                   translated({0.0f, 0.0f + pixel_metres, 1.5f}, glm::vec3{0.4f}), 7)};
        const std::array reversed{draws[1], draws[0]};
        const auto texels = render(still, draws);
        const auto reversed_texels = render(still, reversed);
        c.check(matches(still, draws, texels, "overlapping boxes") > 100 &&
                    matches(still, reversed, reversed_texels, "overlapping boxes, reversed") > 100 &&
                    texel_at(texels, kCentre, kCentre).a == static_cast<float>(motion_identity(7)),
                "where two dynamic boxes overlap, the nearer one's motion is written");
    }
    { // A mirrored (negative determinant), rotated model goes through the clockwise pipeline: drawn, not culled.
        const glm::mat4 mirrored = glm::rotate(glm::scale(glm::mat4{1.0f}, glm::vec3{-0.8f, 0.8f, 0.8f}), 0.4f,
                                               glm::vec3{0.0f, 1.0f, 0.0f});
        const std::array draws{MeshDraw{.model = mirrored, .mesh = r.box, .dynamic = true,
                                        .previous_model = glm::translate(glm::mat4{1.0f}, {0.1f, 0.0f, 0.0f}) * mirrored,
                                        .renderer_index = 2}};
        const auto texels = render(still, draws);
        c.check(matches(still, draws, texels, "mirrored box") > 100 &&
                    texel_at(texels, kCentre, kCentre).a == static_cast<float>(motion_identity(2)),
                "a rotated mirrored dynamic model is drawn into the motion image");
    }
    { // The previous position behind the previous camera: the invalid sentinel instead of a motion.
        const std::array draws{box({0.0f, 0.0f, 0.0f}, glm::vec3{0.8f}, true,
                                   translated({0.0f, 0.0f, 8.0f}, glm::vec3{0.8f}), 4)};
        const auto texels = render(still, draws);
        c.check(matches(still, draws, texels, "box from behind the camera") > 100 &&
                    texel_at(texels, kCentre, kCentre).b == kMotionInvalid,
                "a dynamic box whose previous position was behind the camera writes the invalid sentinel");
    }
    { // A rippling cloth (MeshDraw::ripple): the pass bends it like the scene pass, by each frame's own clock.
        MeshDraw cloth = box({0.0f, 0.0f, 0.0f}, glm::vec3{0.8f}, true, translated({}, glm::vec3{0.8f}), 6);
        cloth.ripple = 0.2f;
        const std::array draws{cloth};
        FrameData resting = still;
        resting.time.y = resting.time.z = 1.0f;
        FrameData blowing = resting;
        blowing.time.z = 0.5f;
        const auto count = [&](const std::vector<glm::vec4>& texels, float least_own) {
            return std::ranges::count_if(texels, [&](const glm::vec4& texel) {
                return texel.a == static_cast<float>(motion_identity(6)) && texel.b >= least_own;
            });
        };
        const auto resting_texels = render(resting, draws);
        const auto blowing_texels = render(blowing, draws);
        const auto visible = count(resting_texels, 0.0f);
        c.check(visible > 100 && count(resting_texels, 1e-2f) == 0 && count(blowing_texels, 0.0f) == visible &&
                    count(blowing_texels, 0.1f) > visible / 2,
                std::format("a rippling cloth writes its ripple's motion at the scene's depth, and none while the clock "
                            "stands still ({} pixels)", visible));
    }
    { // No dynamic draw: the recorder records nothing and says so.
        const std::array draws{box({0.0f, 0.0f, 0.0f}, glm::vec3{0.8f}, false, glm::mat4{1.0f}, 0)};
        auto one_shot = OneShotCommands::begin(gpu);
        if (c.expect(one_shot, "one-shot command buffer begun")) {
            const bool recorded = record_motion_vectors(one_shot->cmd(), *pipelines, r.pool, *motion, r.depth,
                                                        r.frame_data.device_address(), draws);
            c.expect(one_shot->submit_and_wait(), "empty command buffer submitted");
            c.check(!recorded && !has_dynamic_draws(draws), "a list without dynamic draws records no motion pass");
        }
    }
}

// The physically based BRDF (brdf.glsl through lit.frag) on the GPU against the CPU reference, for a sweep of
// materials and geometry: the near box is turned about Y so its front face sees the camera at different angles (n·v),
// and the sun is placed per case, including the exact mirror direction (the highlight peak, n·h = 1) for a medium
// and a very smooth surface (the latter clamped to the sun disk's lobe width), grazing light, and light from behind.
void test_brdf(const GpuContext& gpu, Checker& c)
{
    log::info("Self test: physically based BRDF (GPU vs CPU reference)");
    constexpr VkExtent2D kExtent{.width = 33, .height = 33};
    auto resources = create_lit_test_resources(gpu, c, kExtent);
    if (!resources) {
        return;
    }
    LitTestResources& r = *resources;

    struct Case {
        std::string_view name;
        float turn;          // radians about +Y; the front face normal is (sin, 0, cos)
        glm::vec3 sun;       // towards the sun; zero: the mirror direction of the view about the normal
        MaterialParams material;
    };
    constexpr glm::vec3 kMirror{0.0f};
    const std::array cases{
        Case{.name = "rough dielectric", .turn = 0.3f, .sun = {0.4f, 0.5f, 1.0f},
             .material = {.albedo = {0.7f, 0.5f, 0.3f}, .roughness = 1.0f}},
        Case{.name = "peak, medium", .turn = 0.5f, .sun = kMirror,
             .material = {.albedo = {0.2f, 0.4f, 0.8f}, .roughness = 0.3f}},
        Case{.name = "peak, smooth (sun lobe)", .turn = 0.5f, .sun = kMirror,
             .material = {.albedo = {0.2f, 0.4f, 0.8f}, .roughness = 0.1f}},
        Case{.name = "metal, off-peak", .turn = -0.4f, .sun = {-0.2f, 0.6f, 1.0f},
             .material = {.albedo = {0.95f, 0.64f, 0.54f}, .roughness = 0.35f, .metallic = 1.0f}},
        Case{.name = "grazing view", .turn = 1.3f, .sun = {0.0f, 1.0f, 0.4f},
             .material = {.albedo = {0.5f, 0.5f, 0.5f}, .roughness = 0.6f, .metallic = 0.5f}},
        Case{.name = "sun behind", .turn = 0.0f, .sun = {0.0f, 0.2f, -1.0f},
             .material = {.albedo = {0.6f, 0.6f, 0.6f}, .roughness = 0.2f}},
    };
    const Camera camera{.position = {0.0f, 0.0f, 5.0f}};
    const glm::vec3 view{0.0f, 0.0f, 1.0f}; // towards the camera from the centre pixel's surface point
    for (const Case& test : cases) {
        const glm::vec3 normal{std::sin(test.turn), 0.0f, std::cos(test.turn)};
        const glm::vec3 sun_direction =
            test.sun == kMirror ? (2.0f * glm::dot(normal, view) * normal) - view : glm::normalize(test.sun);
        const FrameData data =
            make_frame_data(camera, 1.0f, SunLight{.direction = sun_direction, .color = glm::vec3{3.0f}}, 0.0f);
        if (r.frame_data.write(std::as_bytes(std::span{&data, 1})) != VK_SUCCESS) {
            c.check(false, "frame data written");
            return;
        }
        // Wide and thin, so the centre ray still meets the front face when it is turned far (n·v down to 0.27); the
        // non-uniform scale also exercises the normal matrix.
        const glm::mat4 near_model = glm::scale(glm::rotate(glm::mat4{1.0f}, test.turn, glm::vec3{0.0f, 1.0f, 0.0f}),
                                                glm::vec3{3.0f, 3.0f, 0.5f});
        const auto pixels = render_lit_boxes(gpu, c, r, kExtent, near_model, test.material);
        if (!pixels) {
            return;
        }
        // The centre ray (down -Z from the camera) meets the turned front face, n·p = 0.5, at z = 0.5 / cos(turn).
        const glm::vec3 position{0.0f, 0.0f, 0.5f / std::cos(test.turn)};
        const glm::vec3 expected = lit_reference(data, test.material, position, normal);
        const glm::vec3 actual = (*pixels)[0];
        log::info("         {:24}: centre ({:.4f}, {:.4f}, {:.4f}), reference ({:.4f}, {:.4f}, {:.4f})", test.name,
                  actual.r, actual.g, actual.b, expected.r, expected.g, expected.b);
        const glm::vec3 error = glm::abs(actual - expected) / glm::max(expected, glm::vec3{0.05f});
        c.check(glm::all(glm::lessThan(error, glm::vec3{1e-3f})),
                std::format("BRDF matches the CPU reference ({})", test.name));
    }
}

// A custom material through the production path: Kiln's lit_coated.frag, added with add_lit_material() as a game
// material would be, drawn by record_mesh_draws() with MeshDraw::material and params, against the CPU reference of
// the clear-coat model (direct and image-based). Also: a coat of strength 0 reproduces lit.frag, the coat changes the
// result clearly (so the test can't pass with it ignored), and a shader that doesn't exist is reported as an error.
void test_clear_coat(const GpuContext& gpu, Checker& c)
{
    log::info("Self test: custom material pipeline and clear coat (GPU vs CPU reference)");
    constexpr VkExtent2D kExtent{.width = 33, .height = 33};
    auto resources = create_lit_test_resources(gpu, c, kExtent);
    if (!resources) {
        return;
    }
    LitTestResources& r = *resources;
    const std::size_t materials_before = r.pipelines.materials.size(); // lit.frag and the resources' own
    auto coated = add_lit_material(gpu, r.cache, r.pipelines,
                                   {.fragment_shader = "lit_coated.frag", .debug_name = "self-test coated"});
    if (!c.expect(coated, "custom material (lit_coated.frag) added")) {
        return;
    }
    c.check(*coated == materials_before, "an added material gets the next index");
    auto missing = add_lit_material(gpu, r.cache, r.pipelines,
                                    {.fragment_shader = "no-such-shader.frag", .debug_name = "self-test missing"});
    c.check(!missing && r.pipelines.materials.size() == materials_before + 1,
            "a material whose shader doesn't exist fails without being added");

    struct Case {
        std::string_view name;
        float turn;    // radians about +Y; the front face normal is (sin, 0, cos)
        glm::vec3 sun; // towards the sun; zero: the mirror direction of the view about the normal
        MaterialParams material;
    };
    constexpr glm::vec3 kMirror{0.0f};
    // A rough red base, so the coat's sharp lobe and its environment reflection stand out.
    const auto base = [&](float coat, float coat_roughness) {
        return MaterialParams{.albedo = {0.6f, 0.15f, 0.1f}, .roughness = 0.8f, .coat = coat,
                              .coat_roughness = coat_roughness, .material = *coated};
    };
    const std::array cases{
        Case{.name = "coat peak", .turn = 0.5f, .sun = kMirror, .material = base(1.0f, 0.1f)},
        Case{.name = "coat off-peak", .turn = -0.3f, .sun = {0.4f, 0.5f, 1.0f}, .material = base(1.0f, 0.3f)},
        Case{.name = "half coat, grazing view", .turn = 1.2f, .sun = {0.0f, 1.0f, 0.4f}, .material = base(0.5f, 0.2f)},
        Case{.name = "no coat (= lit.frag)", .turn = 0.5f, .sun = kMirror, .material = base(0.0f, 0.1f)},
    };
    const Camera camera{.position = {0.0f, 0.0f, 5.0f}};
    const glm::vec3 view{0.0f, 0.0f, 1.0f}; // towards the camera from the centre pixel's surface point
    for (const Case& test : cases) {
        const glm::vec3 normal{std::sin(test.turn), 0.0f, std::cos(test.turn)};
        const glm::vec3 sun_direction =
            test.sun == kMirror ? (2.0f * glm::dot(normal, view) * normal) - view : glm::normalize(test.sun);
        const FrameData data =
            make_frame_data(camera, 1.0f, SunLight{.direction = sun_direction, .color = glm::vec3{3.0f}}, 0.0f);
        if (r.frame_data.write(std::as_bytes(std::span{&data, 1})) != VK_SUCCESS) {
            c.check(false, "frame data written");
            return;
        }
        const glm::mat4 near_model = glm::scale(glm::rotate(glm::mat4{1.0f}, test.turn, glm::vec3{0.0f, 1.0f, 0.0f}),
                                                glm::vec3{3.0f, 3.0f, 0.5f});
        const auto pixels = render_lit_boxes(gpu, c, r, kExtent, near_model, test.material);
        if (!pixels) {
            return;
        }
        const glm::vec3 position{0.0f, 0.0f, 0.5f / std::cos(test.turn)};
        const glm::vec3 expected = lit_reference(data, test.material, position, normal);
        MaterialParams uncoated = test.material;
        uncoated.coat = 0.0f;
        const glm::vec3 without_coat = lit_reference(data, uncoated, position, normal);
        const glm::vec3 actual = (*pixels)[0];
        log::info("         {:24}: centre ({:.4f}, {:.4f}, {:.4f}), reference ({:.4f}, {:.4f}, {:.4f})", test.name,
                  actual.r, actual.g, actual.b, expected.r, expected.g, expected.b);
        const glm::vec3 error = glm::abs(actual - expected) / glm::max(expected, glm::vec3{0.05f});
        c.check(glm::all(glm::lessThan(error, glm::vec3{1e-3f})),
                std::format("custom material matches the CPU reference ({})", test.name));
        if (test.material.coat > 0.0f) {
            const float change = glm::length(expected - without_coat) / glm::length(without_coat);
            c.check(change > 0.02f, std::format("the coat changes the result ({}: {:.1f}%)", test.name, change * 100.0f));
        }
    }
}

// The conductor model (HANDBOOK A-053): brdf.glsl's anisotropic GGX and F82 Fresnel, lighting.glsl's
// shade_conductor(), through lit_conductor.frag as a custom material.
// CPU, on the reference functions:
//   - anisotropic GGX is a normalized distribution (∫ D (n·h) dω = 1) for isotropic and strongly stretched lobes, and
//     a white conductor's directional albedo (sun only) stays <= 1;
//   - F82 equals Schlick at normal incidence and with tint 1, and tint × Schlick at 82°;
//   - a white conductor in a white furnace reflects the environment exactly (IBL with the LUT's third channel).
// GPU against the CPU reference: isotropic with tint 1 (= lit.frag's metal), tinted, anisotropic at the peak and off
// it, grazing, and the furnace; and the highlight stretching along the tangent, not the bitangent.
void test_conductor(const GpuContext& gpu, Checker& c)
{
    log::info("Self test: conductors (anisotropic GGX, F82 Fresnel; GPU vs CPU reference)");
    // ∫ D cos θh dω = ∫ D cos⁴θh dx dy over the slopes (x, y) of h = normalize(-x, -y, 1).
    for (const glm::vec2 alphas : {glm::vec2{0.3f, 0.3f}, glm::vec2{0.6f, 0.06f}, glm::vec2{0.05f, 0.4f}}) {
        constexpr int kGrid = 600;
        const glm::vec2 extent = 40.0f * alphas; // the slopes beyond hold < 0.1% of the distribution
        double sum = 0.0;
        for (int j = 0; j < kGrid; ++j) {
            for (int i = 0; i < kGrid; ++i) {
                const glm::vec2 slope =
                    ((glm::vec2{i, j} + 0.5f) / static_cast<float>(kGrid) * 2.0f - 1.0f) * extent;
                const glm::vec3 h = glm::normalize(glm::vec3{-slope, 1.0f});
                sum += static_cast<double>(d_anisotropic_reference(h.z, h.x, h.y, alphas.x, alphas.y) *
                                           std::pow(h.z, 4.0f));
            }
        }
        const double cell = 4.0 * static_cast<double>(extent.x * extent.y) / (kGrid * kGrid);
        const double integral = sum * cell;
        log::info("         anisotropic GGX at ({}, {}): ∫ D cos dω = {:.5f}", alphas.x, alphas.y, integral);
        c.check(std::abs(integral - 1.0) < 3e-3,
                std::format("anisotropic GGX ({}, {}) is normalized", alphas.x, alphas.y));
    }
    {
        // Directional albedo of a white, strongly anisotropic conductor for a few views: a stratified grid over the
        // hemisphere of light directions (cos θ, φ).
        constexpr int kGrid = 384;
        const ConductorParams white{.roughness = 0.6f, .anisotropy = 0.6f};
        float worst = 0.0f;
        for (const float view_angle : {0.0f, 0.6f, 1.2f}) {
            const glm::vec3 v{std::sin(view_angle), 0.0f, std::cos(view_angle)};
            double sum = 0.0;
            for (int j = 0; j < kGrid; ++j) {
                for (int i = 0; i < kGrid; ++i) {
                    const float z = (static_cast<float>(j) + 0.5f) / kGrid;
                    const float phi = 2.0f * std::numbers::pi_v<float> * (static_cast<float>(i) + 0.5f) / kGrid;
                    const float r = std::sqrt(1.0f - (z * z));
                    const glm::vec3 l{r * std::cos(phi), r * std::sin(phi), z};
                    sum += static_cast<double>(
                        conductor_brdf_reference(white, {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f, 0.0f}, v, l, 0.0f).x);
                }
            }
            // The BRDF times n·l, integrated over dω = dz dφ.
            worst = std::max(worst, static_cast<float>(sum * 2.0 * std::numbers::pi / (kGrid * kGrid)));
        }
        log::info("         white anisotropic conductor: directional albedo at most {:.4f}", worst);
        c.check(worst <= 1.0f && worst > 0.8f, "a white anisotropic conductor reflects at most what it receives");
    }
    {
        const glm::vec3 f0{0.53f, 0.51f, 0.50f};
        const glm::vec3 tint{0.9f, 0.92f, 0.95f};
        const glm::vec3 at_normal = f82_reference(f0, tint, 1.0f);
        const glm::vec3 at_82 = f82_reference(f0, tint, kF82Cosine);
        const glm::vec3 untinted = f82_reference(f0, glm::vec3{1.0f}, 0.3f);
        c.check(glm::all(glm::lessThan(glm::abs(at_normal - f0), glm::vec3{1e-6f})) &&
                    glm::all(glm::lessThan(glm::abs(at_82 - (tint * schlick_reference(f0, kF82Cosine))),
                                           glm::vec3{1e-6f})) &&
                    glm::all(glm::lessThan(glm::abs(untinted - schlick_reference(f0, 0.3f)), glm::vec3{1e-6f})),
                "F82 Fresnel: f0 at normal incidence, tint x Schlick at 82 degrees, Schlick with tint 1");
        float worst = 0.0f;
        for (const float n_dot_v : {0.05f, 0.3f, 0.7f, 1.0f}) {
            for (const float roughness : {0.1f, 0.5f, 1.0f}) {
                const ConductorParams white{.roughness = roughness, .anisotropy = 0.5f};
                const glm::vec3 reflected = conductor_ibl_reference(white, {0.0f, 0.0f, 1.0f},
                                                                    {std::sqrt(1.0f - (n_dot_v * n_dot_v)), 0.0f, n_dot_v},
                                                                    glm::vec3{1.0f}, glm::vec3{1.0f}, kLitLutSize);
                worst = std::max(worst, glm::length(reflected - glm::vec3{1.0f}));
            }
        }
        c.check(worst < 1e-4f, std::format("white furnace: a white conductor reflects all ambient light ({:.1e})", worst));
    }

    constexpr VkExtent2D kExtent{.width = 33, .height = 33};
    auto resources = create_lit_test_resources(gpu, c, kExtent);
    if (!resources) {
        return;
    }
    LitTestResources& r = *resources;
    auto conductor = add_lit_material(gpu, r.cache, r.pipelines,
                                      {.fragment_shader = "lit_conductor.frag", .debug_name = "self-test conductor"});
    if (!c.expect(conductor, "conductor material (lit_conductor.frag) added")) {
        return;
    }
    struct Case {
        std::string_view name;
        float turn;      // radians about +Y; the front face normal is (sin, 0, cos), its tangent (cos, 0, -sin)
        glm::vec3 sun;   // towards the sun; zero: the mirror direction of the view about the normal
        float sun_power; // sun color (white)
        ConductorParams material;
    };
    constexpr glm::vec3 kMirror{0.0f};
    const glm::vec3 steel{0.53f, 0.51f, 0.50f};
    const glm::vec3 steel_tint{0.92f, 0.94f, 0.97f};
    const std::array cases{
        Case{.name = "isotropic, Schlick", .turn = 0.5f, .sun = kMirror, .sun_power = 3.0f,
             .material = {.f0 = steel, .roughness = 0.3f}},
        Case{.name = "tinted, off-peak", .turn = -0.4f, .sun = {-0.2f, 0.6f, 1.0f}, .sun_power = 3.0f,
             .material = {.f0 = steel, .tint = steel_tint, .roughness = 0.35f}},
        Case{.name = "anisotropic peak", .turn = 0.3f, .sun = kMirror, .sun_power = 3.0f,
             .material = {.f0 = steel, .tint = steel_tint, .roughness = 0.4f, .anisotropy = 0.8f}},
        Case{.name = "anisotropic, off-peak", .turn = -0.3f, .sun = {0.5f, 0.4f, 1.0f}, .sun_power = 3.0f,
             .material = {.f0 = {0.9f, 0.8f, 0.45f}, .tint = {1.0f, 0.97f, 0.85f}, .roughness = 0.5f,
                          .anisotropy = -0.6f}},
        Case{.name = "grazing view", .turn = 1.25f, .sun = {0.0f, 1.0f, 0.4f}, .sun_power = 3.0f,
             .material = {.f0 = steel, .tint = {0.7f, 0.8f, 0.9f}, .roughness = 0.6f, .anisotropy = 0.4f}},
        Case{.name = "white furnace", .turn = 0.7f, .sun = {0.0f, 1.0f, 0.0f}, .sun_power = 0.0f,
             .material = {.roughness = 0.7f, .anisotropy = 0.7f}},
    };
    const Camera camera{.position = {0.0f, 0.0f, 5.0f}};
    const glm::vec3 view{0.0f, 0.0f, 1.0f};
    // Renders the centre pixel of a conductor box turned by `turn` under `sun`; nullopt on failure.
    const auto render = [&](float turn, glm::vec3 sun_direction, float sun_power,
                            const ConductorParams& m) -> std::optional<glm::vec3> {
        const FrameData data = make_frame_data(
            camera, 1.0f, SunLight{.direction = sun_direction, .color = glm::vec3{sun_power}}, 0.0f);
        if (r.frame_data.write(std::as_bytes(std::span{&data, 1})) != VK_SUCCESS) {
            c.check(false, "frame data written");
            return std::nullopt;
        }
        const glm::mat4 model =
            glm::scale(glm::rotate(glm::mat4{1.0f}, turn, glm::vec3{0.0f, 1.0f, 0.0f}), glm::vec3{3.0f, 3.0f, 0.5f});
        const MaterialParams params{.albedo = m.f0, .roughness = m.roughness, .material = *conductor,
                                    .params = glm::vec4{m.tint, m.anisotropy}};
        const auto pixels = render_lit_boxes(gpu, c, r, kExtent, model, params);
        if (!pixels) {
            return std::nullopt;
        }
        return (*pixels)[0];
    };
    for (const Case& test : cases) {
        const glm::vec3 normal{std::sin(test.turn), 0.0f, std::cos(test.turn)};
        const glm::vec3 tangent{std::cos(test.turn), 0.0f, -std::sin(test.turn)};
        const glm::vec3 sun_direction =
            test.sun == kMirror ? (2.0f * glm::dot(normal, view) * normal) - view : glm::normalize(test.sun);
        const auto actual = render(test.turn, sun_direction, test.sun_power, test.material);
        if (!actual) {
            return;
        }
        const glm::vec3 position{0.0f, 0.0f, 0.5f / std::cos(test.turn)};
        const FrameData data = make_frame_data(
            camera, 1.0f, SunLight{.direction = sun_direction, .color = glm::vec3{test.sun_power}}, 0.0f);
        const glm::vec3 expected = conductor_lit_reference(data, test.material, position, normal, tangent);
        log::info("         {:24}: centre ({:.4f}, {:.4f}, {:.4f}), reference ({:.4f}, {:.4f}, {:.4f})", test.name,
                  actual->r, actual->g, actual->b, expected.r, expected.g, expected.b);
        const glm::vec3 error = glm::abs(*actual - expected) / glm::max(expected, glm::vec3{0.05f});
        c.check(glm::all(glm::lessThan(error, glm::vec3{1e-3f})),
                std::format("conductor matches the CPU reference ({})", test.name));
        if (test.material.anisotropy == 0.0f && test.material.tint == glm::vec3{1.0f}) {
            // An isotropic conductor with tint 1 is lit.frag's metal of albedo f0.
            const glm::vec3 metal = lit_reference(
                data, MaterialParams{.albedo = test.material.f0, .roughness = test.material.roughness, .metallic = 1.0f},
                position, normal);
            c.check(glm::length(metal - expected) < 1e-4f * glm::length(metal),
                    "an isotropic conductor with tint 1 is the metallic/roughness metal");
        }
        if (test.name == "white furnace") {
            c.check(glm::all(glm::lessThan(glm::abs(*actual - kLitAmbient), glm::vec3{2e-3f})),
                    "white furnace on the GPU: a white anisotropic conductor reflects the environment");
        }
    }
    // The highlight stretches along the tangent with anisotropy > 0: the sun 0.35 rad off the mirror direction
    // along the tangent lights the surface more than the same offset along the bitangent.
    const float turn = 0.4f;
    const glm::vec3 normal{std::sin(turn), 0.0f, std::cos(turn)};
    const glm::vec3 tangent{std::cos(turn), 0.0f, -std::sin(turn)};
    const glm::vec3 mirror = (2.0f * glm::dot(normal, view) * normal) - view;
    const glm::vec3 bitangent = glm::cross(normal, tangent);
    const ConductorParams brushed{.f0 = steel, .tint = steel_tint, .roughness = 0.3f, .anisotropy = 0.8f};
    const auto along_t = render(turn, glm::normalize(mirror + (0.35f * tangent)), 3.0f, brushed);
    const auto along_b = render(turn, glm::normalize(mirror + (0.35f * bitangent)), 3.0f, brushed);
    const auto ambient = render(turn, mirror, 0.0f, brushed);
    if (!along_t || !along_b || !ambient) {
        return;
    }
    // Local reflection proxies (A-054): the face turned to look down (normal (0, -sin, cos)), so its reflection ray
    // (0, -sin 2a, cos 2a) meets lit_conductor.frag's ground at y = -1, once directly and once through a glass sphere
    // placed on the ray; the ground and the ball must change the result clearly from the environment alone. A third
    // case puts the same ball there with a contents colour: glass_sphere_reference's contents contribution must
    // change the result again from the black-contents ball, or removing it from lighting.glsl would still pass.
    {
        constexpr float kTilt = 0.4f;
        const glm::vec3 tilted_normal{0.0f, -std::sin(kTilt), std::cos(kTilt)};
        const glm::vec3 tilted_position{0.0f, 0.0f, 0.5f / std::cos(kTilt)};
        const glm::vec3 ray{0.0f, -std::sin(2.0f * kTilt), std::cos(2.0f * kTilt)};
        const GroundParams ground{.height = -1.0f, .albedo = {0.6f, 0.5f, 0.4f}, .reach = 4.0f};
        const ConductorParams steel_like{.f0 = steel, .tint = steel_tint, .roughness = 0.1f, .anisotropy = 0.3f};
        const SunLight sun{.direction = {0.3f, 1.0f, 0.6f}, .color = glm::vec3{3.0f}};
        const std::array ball{SunOccluder{.centre = tilted_position + (0.8f * ray) + glm::vec3{0.05f, 0.0f, 0.0f},
                                          .radius = 0.3f,
                                          .transmittance = {0.9f, 0.6f, 0.3f},
                                          .ior = 1.5f}};
        SunOccluder contents_ball = ball[0];
        contents_ball.contents = {1.0f, 0.12f, 0.55f}; // distinct from the tint, so the contribution can't hide in it
        const std::array ball_with_contents{contents_ball};
        for (const int reflection_case : {0, 1, 2}) { // 0: ground, 1: ball (black contents), 2: ball with contents
            std::span<const SunOccluder> occluders;
            if (reflection_case == 1) {
                occluders = ball;
            } else if (reflection_case == 2) {
                occluders = ball_with_contents;
            }
            const FrameData data = make_frame_data(camera, 1.0f, sun, 0.0f, {}, occluders);
            if (r.frame_data.write(std::as_bytes(std::span{&data, 1})) != VK_SUCCESS) {
                c.check(false, "frame data written");
                return;
            }
            const glm::mat4 model =
                glm::scale(glm::rotate(glm::mat4{1.0f}, kTilt, glm::vec3{1.0f, 0.0f, 0.0f}), glm::vec3{3.0f, 3.0f, 0.5f});
            const MaterialParams params{.albedo = steel_like.f0, .roughness = steel_like.roughness,
                                        .metallic = ground.reach, .material = *conductor,
                                        .params = glm::vec4{steel_like.tint, steel_like.anisotropy}};
            const auto pixels = render_lit_boxes(gpu, c, r, kExtent, model, params);
            if (!pixels) {
                return;
            }
            const glm::vec3 actual = (*pixels)[0];
            const glm::vec3 expected =
                conductor_lit_reference(data, steel_like, tilted_position, tilted_normal, {1.0f, 0.0f, 0.0f}, ground);
            // The proxy under test removed, the rest unchanged: no ground in the ground case, no sphere reflection
            // (still shading the sun) in the black-contents ball case, the black-contents ball in the contents case.
            glm::vec3 baseline;
            std::string_view name;
            if (reflection_case == 0) {
                baseline =
                    conductor_lit_reference(data, steel_like, tilted_position, tilted_normal, {1.0f, 0.0f, 0.0f});
                name = "reflecting the ground";
            } else if (reflection_case == 1) {
                baseline = conductor_lit_reference(data, steel_like, tilted_position, tilted_normal, {1.0f, 0.0f, 0.0f},
                                                   ground, false);
                name = "reflecting a glass ball";
            } else {
                const FrameData black_ball_data =
                    make_frame_data(camera, 1.0f, sun, 0.0f, {}, std::span<const SunOccluder>{ball});
                baseline = conductor_lit_reference(black_ball_data, steel_like, tilted_position, tilted_normal,
                                                   {1.0f, 0.0f, 0.0f}, ground);
                name = "reflecting a ball with contents";
            }
            log::info("         {:24}: centre ({:.4f}, {:.4f}, {:.4f}), reference ({:.4f}, {:.4f}, {:.4f}), "
                      "without it ({:.4f}, {:.4f}, {:.4f})",
                      name, actual.r, actual.g, actual.b, expected.r, expected.g, expected.b, baseline.r, baseline.g,
                      baseline.b);
            const glm::vec3 error = glm::abs(actual - expected) / glm::max(expected, glm::vec3{0.05f});
            c.check(glm::all(glm::lessThan(error, glm::vec3{1e-3f})),
                    std::format("conductor matches the CPU reference ({})", name));
            c.check(glm::length(expected - baseline) > 0.05f * glm::length(baseline),
                    std::format("the local proxy changes the reflection ({})", name));
        }
    }
    log::info("         sun off the peak along the tangent: {:.4f}, along the bitangent: {:.4f} (ambient {:.4f})",
              along_t->g, along_b->g, ambient->g);
    c.check(along_t->g - ambient->g > 4.0f * (along_b->g - ambient->g),
            "anisotropy > 0 stretches the highlight along the tangent");
}

// The scene color capture through the production path: opaque boxes drawn by record_mesh_draws(), then
// record_scene_color_capture(), then the transparent pass of the same draw list. A transparent box covering the whole
// view with scene_copy_test.frag must reproduce the opaque image at every pixel (the copies, the resumed pass with
// color loaded, bindings 5 and 6) and report the opaque depth (the near box's distance at the centre, the sky in a
// corner).
// Two transparent markers check the depth state: one between the two opaque boxes shows (the opaque depth is tested,
// the covering box wrote none), one behind the near box doesn't. The opaque pass must skip the transparent draws.
void test_scene_color_capture(const GpuContext& gpu, Checker& c)
{
    log::info("Self test: scene color capture and transparent pass");
    constexpr VkExtent2D kExtent{.width = 33, .height = 33};
    auto resources = create_lit_test_resources(gpu, c, kExtent);
    if (!resources) {
        return;
    }
    LitTestResources& r = *resources;
    auto copy = Image::create(gpu, {.format = r.output.format(),
                                    .extent = kExtent,
                                    .usage = kSceneColorCopyUsage,
                                    .debug_name = "self-test scene color copy"});
    auto depth_copy = Image::create(gpu, {.format = VK_FORMAT_D32_SFLOAT,
                                          .extent = kExtent,
                                          .usage = kSceneDepthCopyUsage,
                                          .aspect = VK_IMAGE_ASPECT_DEPTH_BIT,
                                          .debug_name = "self-test scene depth copy"});
    auto samplers = SceneSamplers::create(gpu);
    auto material = add_lit_material(gpu, r.cache, r.pipelines,
                                     {.fragment_shader = "scene_copy_test.frag",
                                      .debug_name = "self-test scene copy",
                                      .pass = MaterialPass::Transparent});
    if (!c.expect(copy, "scene color copy created") || !c.expect(depth_copy, "scene depth copy created") ||
        !c.expect(samplers, "scene samplers created") ||
        !c.expect(material, "transparent material (scene_copy_test.frag) added")) {
        return;
    }
    const Camera camera{.position = {0.0f, 0.0f, 5.0f}};
    const FrameData data =
        make_frame_data(camera, 1.0f, SunLight{.direction = {0.0f, 0.3f, 1.0f}, .color = glm::vec3{3.0f}}, 0.0f);
    if (r.frame_data.write(std::as_bytes(std::span{&data, 1})) != VK_SUCCESS) {
        c.check(false, "frame data written");
        return;
    }
    const auto box_at = [](glm::vec3 position, glm::vec3 scale) {
        return glm::scale(glm::translate(glm::mat4{1.0f}, position), scale);
    };
    constexpr glm::vec4 kMarker{1.0f, 0.0f, 1.0f, 1.0f};
    // The visible marker sits at x = 1 in front of the far box (front face z = 0.2): pixel (22, 16).
    constexpr std::size_t kMarkerPixel = (16 * 33) + 22;
    const std::array draws{
        // A transparent draw first: the opaque pass must skip it (it would otherwise write the copy of nothing).
        MeshDraw{.model = box_at({0.0f, 0.0f, 2.5f}, {4.0f, 4.0f, 1.0f}), .mesh = r.box, .material = *material},
        MeshDraw{.model = box_at({0.0f, 0.0f, 0.0f}, glm::vec3{0.5f}), .mesh = r.box,
                 .color = {0.8f, 0.1f, 0.1f, 1.0f}},
        MeshDraw{.model = box_at({0.0f, 0.0f, -3.0f}, glm::vec3{1.5f}), .mesh = r.box,
                 .color = {0.1f, 0.8f, 0.1f, 1.0f}},
        MeshDraw{.model = box_at({1.0f, 0.0f, 0.0f}, glm::vec3{0.2f}), .mesh = r.box, .material = *material,
                 .params = kMarker},
        MeshDraw{.model = box_at({0.0f, 0.0f, -1.0f}, glm::vec3{0.2f}), .mesh = r.box, .material = *material,
                 .params = kMarker},
    };
    const SceneInputs inputs = samplers->inputs(*copy, *depth_copy);
    const std::size_t pixel_count = std::size_t{kExtent.width} * kExtent.height;
    const auto render = [&](bool transparent) {
        const auto opaque_pass = [&](VkCommandBuffer cmd) {
            record_mesh_draws(cmd, r.pipelines, r.pool, r.environment, r.shadow_map, r.frame_data.device_address(),
                              draws);
        };
        const auto transparent_pass = [&](VkCommandBuffer cmd) {
            if (transparent) {
                record_mesh_draws(cmd, r.pipelines, r.pool, r.environment, r.shadow_map,
                                  r.frame_data.device_address(), draws, MaterialPass::Transparent, inputs);
            }
        };
        const std::vector<std::byte> bytes =
            read_back(gpu, c, pixel_count * sizeof(glm::vec4), [&](VkCommandBuffer cmd, VkBuffer dst) {
                record_offscreen_scene_test(cmd, dst, r.output, r.depth, *copy, *depth_copy, opaque_pass,
                                            transparent_pass);
            });
        std::vector<glm::vec4> pixels;
        if (bytes.size() == pixel_count * sizeof(glm::vec4)) {
            pixels.resize(pixel_count);
            std::memcpy(pixels.data(), bytes.data(), bytes.size());
        }
        return pixels;
    };
    const std::vector<glm::vec4> opaque = render(false);
    const std::vector<glm::vec4> composed = render(true);
    if (opaque.empty() || composed.empty()) {
        return;
    }
    // Every pixel but the visible marker's (a few pixels around kMarkerPixel) must be the opaque image.
    std::size_t mismatches = 0;
    std::size_t marker_pixels = 0;
    for (std::size_t i = 0; i < pixel_count; ++i) {
        if (glm::vec3{composed[i]} == glm::vec3{kMarker}) {
            ++marker_pixels;
        } else if (glm::vec3{composed[i]} != glm::vec3{opaque[i]}) {
            ++mismatches;
        }
    }
    c.check(mismatches == 0, std::format("the transparent pass reproduces the opaque image from the copy ({} of {} "
                                         "pixels differ)", mismatches, pixel_count));
    c.check(marker_pixels > 0 && marker_pixels < 16, std::format("only the visible marker differs ({} pixels)",
                                                                 marker_pixels));
    c.check(glm::vec3{opaque[pixel_count / 2]} != glm::vec3{0.0f} && glm::vec3{opaque[kMarkerPixel]} != glm::vec3{0.0f},
            "the opaque pass drew the boxes (and skipped the transparent draws)");
    const float centre_distance = composed[pixel_count / 2].a;
    log::info("         centre: scene depth as distance {:.5f} (near box front face: 4.5)", centre_distance);
    c.check(std::abs(centre_distance - 4.5f) < 1e-4f, "scene depth at the centre is the near box's distance");
    c.check(composed[0].a > 1e29f, "scene depth where nothing was drawn is the sky");
    c.check(glm::vec3{composed[kMarkerPixel]} == glm::vec3{kMarker},
            "a transparent draw in front of opaque geometry shows (the covering transparent box wrote no depth)");
    c.check(glm::vec3{composed[pixel_count / 2]} == glm::vec3{opaque[pixel_count / 2]},
            "a transparent draw behind opaque geometry is depth-tested away");
}

// Screen-space reflections (HANDBOOK A-062): a reflective box at the centre marches a ray (screen_reflection_test.frag)
// at a red opaque box beside and behind it, through the production capture and reflective pass; the centre pixel must
// read the red box's colour. A ray that leaves the screen, and a rough surface (confidence fades out by roughness
// 0.35), must read the shader's grey fallback instead. The reflective box writes depth like an opaque one, which the
// capture's resumed writable depth attachment allows while the march samples the depth copy.
void test_screen_reflection(const GpuContext& gpu, Checker& c)
{
    log::info("Self test: screen-space reflections (reflective pass)");
    constexpr VkExtent2D kExtent{.width = 65, .height = 65};
    auto resources = create_lit_test_resources(gpu, c, kExtent);
    if (!resources) {
        return;
    }
    LitTestResources& r = *resources;
    auto copy = Image::create(gpu, {.format = r.output.format(),
                                    .extent = kExtent,
                                    .usage = kSceneColorCopyUsage,
                                    .debug_name = "self-test reflection color copy"});
    auto depth_copy = Image::create(gpu, {.format = VK_FORMAT_D32_SFLOAT,
                                          .extent = kExtent,
                                          .usage = kSceneDepthCopyUsage,
                                          .aspect = VK_IMAGE_ASPECT_DEPTH_BIT,
                                          .debug_name = "self-test reflection depth copy"});
    auto samplers = SceneSamplers::create(gpu);
    auto mirror = add_lit_material(gpu, r.cache, r.pipelines,
                                   {.fragment_shader = "screen_reflection_test.frag",
                                    .debug_name = "self-test screen reflection",
                                    .pass = MaterialPass::Reflective});
    if (!c.expect(copy, "reflection color copy created") || !c.expect(depth_copy, "reflection depth copy created") ||
        !c.expect(samplers, "scene samplers created") ||
        !c.expect(mirror, "reflective material (screen_reflection_test.frag) added")) {
        return;
    }
    const Camera camera{.position = {0.0f, 0.0f, 5.0f}};
    const FrameData data =
        make_frame_data(camera, 1.0f, SunLight{.direction = {0.0f, 0.3f, 1.0f}, .color = glm::vec3{3.0f}}, 0.0f);
    if (r.frame_data.write(std::as_bytes(std::span{&data, 1})) != VK_SUCCESS) {
        c.check(false, "frame data written");
        return;
    }
    const SceneInputs inputs = samplers->inputs(*copy, *depth_copy);
    // The centre pixel, for a march direction and roughness. The red box (centre x = 1.5, z = -3, half extent 1) is
    // in the copy; the mirror box (half extent 0.5 at the origin) is drawn after it and covers the centre.
    const auto centre = [&](glm::vec3 direction, float roughness,
                            bool capturing = false) -> std::optional<glm::vec3> {
        FrameData variant = data;
        variant.probe_position.w = capturing ? kProbeFlagEnabled + kProbeFlagCapturing : 0.0f;
        if (r.frame_data.write(std::as_bytes(std::span{&variant, 1})) != VK_SUCCESS) {
            c.check(false, "frame data written");
            return std::nullopt;
        }
        const std::array draws{
            MeshDraw{.model = glm::scale(glm::translate(glm::mat4{1.0f}, glm::vec3{1.5f, 0.0f, -3.0f}),
                                         glm::vec3{1.0f}),
                     .mesh = r.box,
                     .color = {0.8f, 0.1f, 0.1f, 1.0f}},
            MeshDraw{.model = glm::scale(glm::mat4{1.0f}, glm::vec3{0.5f}),
                     .mesh = r.box,
                     .material = *mirror,
                     .params = glm::vec4{direction, roughness}},
        };
        const std::size_t pixel_count = std::size_t{kExtent.width} * kExtent.height;
        const auto opaque_pass = [&](VkCommandBuffer cmd) {
            record_mesh_draws(cmd, r.pipelines, r.pool, r.environment, r.shadow_map, r.frame_data.device_address(),
                              draws);
        };
        const auto reflective_pass = [&](VkCommandBuffer cmd) {
            record_mesh_draws(cmd, r.pipelines, r.pool, r.environment, r.shadow_map, r.frame_data.device_address(),
                              draws, MaterialPass::Reflective, inputs);
        };
        const std::vector<std::byte> bytes =
            read_back(gpu, c, pixel_count * sizeof(glm::vec4), [&](VkCommandBuffer cmd, VkBuffer dst) {
                record_offscreen_scene_test(cmd, dst, r.output, r.depth, *copy, *depth_copy, opaque_pass,
                                            reflective_pass);
            });
        if (bytes.size() != pixel_count * sizeof(glm::vec4)) {
            return std::nullopt;
        }
        std::vector<glm::vec4> pixels(pixel_count);
        std::memcpy(pixels.data(), bytes.data(), bytes.size());
        return glm::vec3{pixels[pixel_count / 2]};
    };
    // From the mirror's front face (z = 0.5) this ray lands on the red box's front face (z = -2) near x = 1.1.
    const auto hit = centre({0.45f, 0.0f, -1.0f}, 0.06f);
    const auto miss = centre({-0.45f, 0.8f, -0.4f}, 0.06f); // up and away: leaves the screen, hits nothing
    const auto rough = centre({0.45f, 0.0f, -1.0f}, 0.6f);  // same hit, but roughness fades confidence out
    // Same known hit with the capturing flag set (PLAN 10.2g no-scene path): the march must early-out, so the
    // result is the grey fallback even though the ray would hit. Toggling only the flag is what makes this
    // check able to fail.
    const auto capturing = centre({0.45f, 0.0f, -1.0f}, 0.06f, true);
    // Down and towards the camera: out of the frame's bottom over sky (no geometry in the copy's bottom row at
    // the centre column), the cloud-sea-below-the-edge case (G-045). The march must report a floor exit
    // (magenta in screen_reflection_test.frag), not a miss and not the sky colour clamped.
    const auto floor_exit = centre({0.0f, -0.6f, 0.8f}, 0.06f);
    // Down and away, shallow enough to stay in frame for the whole march and crossing nothing: a floor exit
    // at the full march distance. Its confidence must not carry the march-distance fade (0 there), or the
    // ground proxy lighting.glsl substitutes would blend at weight 0; the proxy's reach fade is the guard.
    const auto full_distance_exit = centre({0.0f, -0.1f, -1.0f}, 0.06f);
    // Steeper: the bottom crossing is ~10.8 m out and the first sampled exit ~11.3 m (the march steps
    // are coarse by then), where the march-distance fade is ~0.04. A floor exit's confidence must not
    // carry that fade (the full-distance exit above has none), or confidence would jump as the exit
    // point crosses the march's end; the ground proxy's reach fade is the guard. Magenta at confidence
    // 0.9 reads r = 0.925; with the fade it would read ~0.28. The ray must be this steep: at -0.85 the
    // bottom crossing is ~12.5 m out, past the 12 m march limit, so the ray took the full-distance exit
    // and this check passed even with the fade restored.
    const auto late_bottom_exit = centre({0.0f, -0.9f, -1.0f}, 0.06f);
    if (!hit || !miss || !rough || !capturing || !floor_exit || !full_distance_exit || !late_bottom_exit) {
        return;
    }
    log::info("         mirror centre: hit ({:.4f}, {:.4f}, {:.4f}), miss ({:.4f}, {:.4f}, {:.4f}), rough ({:.4f}, "
              "{:.4f}, {:.4f})",
              hit->r, hit->g, hit->b, miss->r, miss->g, miss->b, rough->r, rough->g, rough->b);
    c.check(hit->r > 0.2f && hit->r > 2.0f * hit->g && hit->r > 2.0f * hit->b,
            "a mirror facing a red box reads the box's colour (screen-space reflection hit)");
    c.check(glm::all(glm::lessThan(glm::abs(*miss - glm::vec3{0.25f}), glm::vec3{1e-4f})),
            "a reflection ray that leaves the screen falls back (confidence 0)");
    c.check(glm::all(glm::lessThan(glm::abs(*rough - glm::vec3{0.25f}), glm::vec3{1e-4f})),
            "a rough surface's screen-space reflection fades out (confidence 0)");
    c.check(glm::all(glm::lessThan(glm::abs(*capturing - glm::vec3{0.25f}), glm::vec3{1e-4f})),
            "while capturing into the probe, the march early-outs on a ray that would otherwise hit");
    log::info("         mirror centre: floor exit ({:.4f}, {:.4f}, {:.4f})", floor_exit->r, floor_exit->g,
              floor_exit->b);
    c.check(floor_exit->r > 0.5f && floor_exit->b > 0.5f && floor_exit->g < 0.2f,
            "a downward ray out of the bottom over sky reports a floor exit, not a miss or clamped sky");
    log::info("         mirror centre: full-distance floor exit ({:.4f}, {:.4f}, {:.4f})", full_distance_exit->r,
              full_distance_exit->g, full_distance_exit->b);
    c.check(full_distance_exit->r > 0.5f && full_distance_exit->b > 0.5f && full_distance_exit->g < 0.2f,
            "a downward ray marching the full distance reports a floor exit at nonzero confidence");
    log::info("         mirror centre: late bottom floor exit ({:.4f}, {:.4f}, {:.4f})", late_bottom_exit->r,
              late_bottom_exit->g, late_bottom_exit->b);
    c.check(late_bottom_exit->r > 0.8f && late_bottom_exit->b > 0.8f && late_bottom_exit->g < 0.2f,
            "a late bottom floor exit keeps full confidence (no march-distance fade on floor exits)");
}

// The environment fallback of the production metal path (HANDBOOK A-062, PLAN 10.2f): a polished conductor in the
// reflective pass (screen_reflection_conductor_test.frag: shade_conductor() with a screen-space reflection marched
// along its own reflection vector, as game/shaders/metal.frag does) whose reflection ray leaves the screen past an
// empty scene must read the environment: the GPU result equals the CPU reference of the plain conductor in the lit
// tests' uniform environment, as in test_conductor. With a red box on the same ray, the result must move away from
// that reference, so the fallback check can't pass by the shader ignoring the screen reflection.
void test_screen_reflection_environment(const GpuContext& gpu, Checker& c)
{
    log::info("Self test: screen-space reflection falls back to the environment (production conductor path)");
    constexpr VkExtent2D kExtent{.width = 65, .height = 65};
    auto resources = create_lit_test_resources(gpu, c, kExtent);
    if (!resources) {
        return;
    }
    LitTestResources& r = *resources;
    auto copy = Image::create(gpu, {.format = r.output.format(),
                                    .extent = kExtent,
                                    .usage = kSceneColorCopyUsage,
                                    .debug_name = "self-test environment fallback color copy"});
    auto depth_copy = Image::create(gpu, {.format = VK_FORMAT_D32_SFLOAT,
                                          .extent = kExtent,
                                          .usage = kSceneDepthCopyUsage,
                                          .aspect = VK_IMAGE_ASPECT_DEPTH_BIT,
                                          .debug_name = "self-test environment fallback depth copy"});
    auto samplers = SceneSamplers::create(gpu);
    auto metal = add_lit_material(gpu, r.cache, r.pipelines,
                                  {.fragment_shader = "screen_reflection_conductor_test.frag",
                                   .debug_name = "self-test reflective conductor",
                                   .pass = MaterialPass::Reflective});
    if (!c.expect(copy, "environment fallback color copy created") ||
        !c.expect(depth_copy, "environment fallback depth copy created") ||
        !c.expect(samplers, "scene samplers created") ||
        !c.expect(metal, "reflective conductor material (screen_reflection_conductor_test.frag) added")) {
        return;
    }
    // A polished, untinted, isotropic steel face turned by kTurn about +Y (normal (sin, 0, cos), tangent (cos, 0, -sin))
    // seen from the camera at z = 5: its mirror ray (sin 2a, 0, cos 2a) runs right and slightly away from the camera,
    // out of the screen's right edge. Polished (roughness 0.06), so the screen reflection is at full strength where
    // it hits anything.
    constexpr float kTurn = 0.9f;
    const ConductorParams steel{.f0 = {0.53f, 0.51f, 0.50f}, .roughness = 0.06f};
    const glm::vec3 normal{std::sin(kTurn), 0.0f, std::cos(kTurn)};
    const glm::vec3 tangent{std::cos(kTurn), 0.0f, -std::sin(kTurn)};
    const glm::vec3 position{0.0f, 0.0f, 0.5f / std::cos(kTurn)}; // the front face (half depth 0.5) at the centre
    const glm::vec3 ray = glm::reflect(-glm::normalize(glm::vec3{0.0f, 0.0f, 5.0f} - position), normal);
    const Camera camera{.position = {0.0f, 0.0f, 5.0f}};
    const FrameData data =
        make_frame_data(camera, 1.0f, SunLight{.direction = {0.0f, 1.0f, 0.4f}, .color = glm::vec3{3.0f}}, 0.0f);
    if (r.frame_data.write(std::as_bytes(std::span{&data, 1})) != VK_SUCCESS) {
        c.check(false, "frame data written");
        return;
    }
    const SceneInputs inputs = samplers->inputs(*copy, *depth_copy);
    // The centre pixel with the steel face, and a red slab 1.5 m along its mirror ray (in the copy, on screen, in
    // front of the steel face) when `with_box`.
    const auto centre = [&](bool with_box) -> std::optional<glm::vec3> {
        const MeshDraw steel_face{
            .model = glm::scale(glm::rotate(glm::mat4{1.0f}, kTurn, glm::vec3{0.0f, 1.0f, 0.0f}),
                                glm::vec3{3.0f, 3.0f, 0.5f}),
            .mesh = r.box,
            .color = {steel.f0, 1.0f},
            .roughness = steel.roughness,
            .material = *metal,
            .params = glm::vec4{steel.tint, steel.anisotropy}};
        // Wide and thin, its front face through the ray 1.5 m out: the ray, running mostly sideways, crosses that
        // camera-facing face. A small cube would be entered through its side, which the camera can't see, and the
        // march's thickness test would rightly reject it.
        const glm::vec3 landing = position + (1.5f * ray);
        const glm::mat4 slab = glm::translate(glm::mat4{1.0f}, landing - glm::vec3{0.0f, 0.0f, 0.2f});
        const MeshDraw red_box{.model = glm::scale(slab, glm::vec3{0.6f, 0.6f, 0.2f}),
                               .mesh = r.box,
                               .color = {0.8f, 0.1f, 0.1f, 1.0f}};
        const std::array with{red_box, steel_face};
        const std::span<const MeshDraw> all{with};
        const std::span<const MeshDraw> draws = with_box ? all : all.subspan(1);
        const std::size_t pixel_count = std::size_t{kExtent.width} * kExtent.height;
        const auto opaque_pass = [&](VkCommandBuffer cmd) {
            record_mesh_draws(cmd, r.pipelines, r.pool, r.environment, r.shadow_map, r.frame_data.device_address(),
                              draws);
        };
        const auto reflective_pass = [&](VkCommandBuffer cmd) {
            record_mesh_draws(cmd, r.pipelines, r.pool, r.environment, r.shadow_map, r.frame_data.device_address(),
                              draws, MaterialPass::Reflective, inputs);
        };
        const std::vector<std::byte> bytes =
            read_back(gpu, c, pixel_count * sizeof(glm::vec4), [&](VkCommandBuffer cmd, VkBuffer dst) {
                record_offscreen_scene_test(cmd, dst, r.output, r.depth, *copy, *depth_copy, opaque_pass,
                                            reflective_pass);
            });
        if (bytes.size() != pixel_count * sizeof(glm::vec4)) {
            return std::nullopt;
        }
        std::vector<glm::vec4> pixels(pixel_count);
        std::memcpy(pixels.data(), bytes.data(), bytes.size());
        return glm::vec3{pixels[pixel_count / 2]};
    };
    const auto miss = centre(false);
    const auto hit = centre(true);
    if (!miss || !hit) {
        return;
    }
    const glm::vec3 expected = conductor_lit_reference(data, steel, position, normal, tangent);
    log::info("         steel centre: miss ({:.4f}, {:.4f}, {:.4f}), box on the ray ({:.4f}, {:.4f}, {:.4f}), "
              "environment reference ({:.4f}, {:.4f}, {:.4f})",
              miss->r, miss->g, miss->b, hit->r, hit->g, hit->b, expected.r, expected.g, expected.b);
    const glm::vec3 error = glm::abs(*miss - expected) / glm::max(expected, glm::vec3{0.05f});
    c.check(glm::all(glm::lessThan(error, glm::vec3{1e-3f})),
            "a metal reflection ray that leaves the screen reads the environment (CPU conductor reference)");
    c.check(hit->r - expected.r > 0.05f * expected.r && hit->r > 1.5f * hit->b,
            "with a box on the same ray, the screen-space reflection replaces the environment (the check is live)");
}

// The reflective-to-transparent handoff (HANDBOOK A-062): after the reflective pass, a second capture must put the
// reflective draws into the copies the transparent pass samples, colour and depth alike, and the reflective draws
// must have written the depth attachment. A green opaque box fills the centre; a reflective box in front of it
// writes the screen-reflection shader's exact grey fallback (its ray misses); a transparent consumer in front of
// that (scene_copy_test.frag) writes the copy's colour and depth distance at the centre; a magenta transparent
// marker behind the reflective box must be depth-tested away by it. Without the second capture the centre reads
// green at the opaque box's distance; with reflective depth writes disabled the copied distance is the opaque
// box's and the marker shows through, overwriting the centre magenta.
void test_reflective_capture(const GpuContext& gpu, Checker& c)
{
    log::info("Self test: reflective capture for the transparent pass");
    constexpr VkExtent2D kExtent{.width = 65, .height = 65};
    auto resources = create_lit_test_resources(gpu, c, kExtent);
    if (!resources) {
        return;
    }
    LitTestResources& r = *resources;
    auto copy = Image::create(gpu, {.format = r.output.format(),
                                    .extent = kExtent,
                                    .usage = kSceneColorCopyUsage,
                                    .debug_name = "self-test reflective color copy"});
    auto depth_copy = Image::create(gpu, {.format = VK_FORMAT_D32_SFLOAT,
                                          .extent = kExtent,
                                          .usage = kSceneDepthCopyUsage,
                                          .aspect = VK_IMAGE_ASPECT_DEPTH_BIT,
                                          .debug_name = "self-test reflective depth copy"});
    auto samplers = SceneSamplers::create(gpu);
    auto mirror = add_lit_material(gpu, r.cache, r.pipelines,
                                   {.fragment_shader = "screen_reflection_test.frag",
                                    .debug_name = "self-test reflective capture mirror",
                                    .pass = MaterialPass::Reflective});
    auto consumer = add_lit_material(gpu, r.cache, r.pipelines,
                                     {.fragment_shader = "scene_copy_test.frag",
                                      .debug_name = "self-test reflective capture consumer",
                                      .pass = MaterialPass::Transparent});
    if (!c.expect(copy, "reflective color copy created") || !c.expect(depth_copy, "reflective depth copy created") ||
        !c.expect(samplers, "scene samplers created") ||
        !c.expect(mirror, "reflective material (screen_reflection_test.frag) added") ||
        !c.expect(consumer, "transparent material (scene_copy_test.frag) added")) {
        return;
    }
    const Camera camera{.position = {0.0f, 0.0f, 5.0f}};
    const FrameData data =
        make_frame_data(camera, 1.0f, SunLight{.direction = {0.0f, 0.3f, 1.0f}, .color = glm::vec3{3.0f}}, 0.0f);
    if (r.frame_data.write(std::as_bytes(std::span{&data, 1})) != VK_SUCCESS) {
        c.check(false, "frame data written");
        return;
    }
    const auto box_at = [](glm::vec3 position, glm::vec3 scale) {
        return glm::scale(glm::translate(glm::mat4{1.0f}, position), scale);
    };
    constexpr glm::vec4 kMarker{1.0f, 0.0f, 1.0f, 1.0f};
    const std::array draws{
        // Opaque, behind everything: front face z = -1.5, centre distance 6.5 from the camera.
        MeshDraw{.model = box_at({0.0f, 0.0f, -3.0f}, glm::vec3{1.5f}),
                 .mesh = r.box,
                 .color = {0.1f, 0.8f, 0.1f, 1.0f}},
        // Reflective, in front of it: front face z = 0.5, centre distance 4.5. The march direction misses, so it
        // writes the shader's exact grey (0.25) fallback.
        MeshDraw{.model = box_at({0.0f, 0.0f, 0.0f}, glm::vec3{0.5f}),
                 .mesh = r.box,
                 .material = *mirror,
                 .params = {-0.45f, 0.8f, -0.4f, 0.06f}},
        // Transparent consumer, in front of the reflective box: writes the second capture's colour (rgb) and depth
        // distance (a) at the centre.
        MeshDraw{.model = box_at({0.0f, 0.0f, 1.5f}, glm::vec3{0.5f}), .mesh = r.box, .material = *consumer},
        // Transparent marker behind the reflective box (front face z = -0.8, centre distance 5.8), drawn after the
        // consumer: only the reflective box's depth write keeps it from overwriting the centre.
        MeshDraw{.model = box_at({0.0f, 0.0f, -1.0f}, glm::vec3{0.2f}),
                 .mesh = r.box,
                 .material = *consumer,
                 .params = kMarker},
    };
    const SceneInputs inputs = samplers->inputs(*copy, *depth_copy);
    const std::size_t pixel_count = std::size_t{kExtent.width} * kExtent.height;
    const auto pass = [&](MaterialPass which) {
        return [&, which](VkCommandBuffer cmd) {
            record_mesh_draws(cmd, r.pipelines, r.pool, r.environment, r.shadow_map, r.frame_data.device_address(),
                              draws, which, inputs);
        };
    };
    const std::vector<std::byte> bytes =
        read_back(gpu, c, pixel_count * sizeof(glm::vec4), [&](VkCommandBuffer cmd, VkBuffer dst) {
            record_offscreen_reflective_scene_test(cmd, dst, r.output, r.depth, *copy, *depth_copy,
                                                   pass(MaterialPass::Opaque), pass(MaterialPass::Reflective),
                                                   pass(MaterialPass::Transparent));
        });
    if (bytes.size() != pixel_count * sizeof(glm::vec4)) {
        return;
    }
    std::vector<glm::vec4> pixels(pixel_count);
    std::memcpy(pixels.data(), bytes.data(), bytes.size());
    const glm::vec4 centre = pixels[pixel_count / 2];
    log::info("         centre: copied colour ({:.4f}, {:.4f}, {:.4f}), copied depth distance {:.5f} "
              "(reflective front face: 4.5, opaque: 6.5)",
              centre.r, centre.g, centre.b, centre.a);
    c.check(glm::all(glm::lessThan(glm::abs(glm::vec3{centre} - glm::vec3{0.25f}), glm::vec3{1e-4f})),
            "the second capture puts the reflective colour in the copy the transparent pass samples");
    c.check(std::abs(centre.a - 4.5f) < 1e-4f,
            "the second capture puts the reflective depth in the copy (reflective draws write depth)");
    c.check(glm::vec3{centre} != glm::vec3{kMarker},
            "a transparent draw behind reflective geometry is depth-tested away");
}


// Reflection probe capture (PLAN 10.2g slice 1): six faces rendered from the origin with no scene copies.
// A red opaque box on +X, a reflective box on -X (its shader's grey fallback: the capturing flag early-outs
// the march, and the dummy inputs must not be sampled), a magenta transparent box on -Z and a green opaque
// box on +Y must each land at the centre of their face, pinning the cube face placement (a wrong basis puts
// boxes on wrong faces or culls them). Centre samples alone do not pin the in-face axes (a 180° roll
// preserves forward and winding), so two off-centre boxes on +X pin those: yellow above centre (+Y is up)
// and cyan right of centre (-Z is right on +X). The 64² cube has 7 mip levels; the last mip's +X texel is
// compared with the mean of the +X base face, proving the mip chain was built from the capture.
void test_reflection_probe_capture(const GpuContext& gpu, Checker& c)
{
    log::info("Self test: reflection probe capture (six faces, no scene copies)");
    constexpr VkExtent2D kExtent{.width = 65, .height = 65}; // lit resources; the probe faces are 64²
    auto resources = create_lit_test_resources(gpu, c, kExtent);
    if (!resources) {
        return;
    }
    LitTestResources& r = *resources;
    // Pipelines for the probe's colour format (the lit resources render into RGBA32F).
    auto pipelines = create_lit_pipelines(gpu, r.cache, ReflectionProbe::kFormat, ReflectionProbe::kDepthFormat,
                                          "self-test probe lit");
    auto sky = create_sky_pipeline(gpu, r.cache, ReflectionProbe::kFormat, ReflectionProbe::kDepthFormat,
                                   "self-test probe sky");
    auto probe = ReflectionProbe::create(gpu, {.face_size = 64});
    if (!c.expect(pipelines, "probe lit pipelines created") || !c.expect(sky, "probe sky pipeline created") ||
        !c.expect(probe, "reflection probe created")) {
        return;
    }
    auto mirror = add_lit_material(gpu, r.cache, *pipelines,
                                   {.fragment_shader = "probe_capture_test.frag",
                                    .debug_name = "self-test probe mirror",
                                    .pass = MaterialPass::Reflective});
    auto glass = add_lit_material(gpu, r.cache, *pipelines,
                                  {.fragment_shader = "lit.frag",
                                   .debug_name = "self-test probe transparent",
                                   .pass = MaterialPass::Transparent});
    if (!c.expect(mirror, "reflective material added") || !c.expect(glass, "transparent material added")) {
        return;
    }
    const auto box_at = [](glm::vec3 position, float scale = 1.0f) {
        return glm::scale(glm::translate(glm::mat4{1.0f}, position), glm::vec3{scale});
    };
    const std::array draws{
        MeshDraw{.model = box_at({3.0f, 0.0f, 0.0f}), .mesh = r.box, .color = {0.8f, 0.1f, 0.1f, 1.0f}},
        MeshDraw{.model = box_at({-3.0f, 0.0f, 0.0f}),
                 .mesh = r.box,
                 .material = *mirror,
                 .params = {1.0f, 0.0f, 0.0f, 0.06f}},
        MeshDraw{.model = box_at({0.0f, 3.0f, 0.0f}), .mesh = r.box, .color = {0.1f, 0.8f, 0.1f, 1.0f}},
        MeshDraw{.model = box_at({0.0f, 0.0f, -3.0f}),
                 .mesh = r.box,
                 .color = {0.8f, 0.1f, 0.8f, 1.0f},
                 .material = *glass},
        // Off-centre on +X, pinning the in-face axes: yellow above centre, cyan towards -Z (right on +X).
        MeshDraw{.model = box_at({3.0f, 1.8f, 0.0f}, 0.5f), .mesh = r.box, .color = {0.8f, 0.8f, 0.1f, 1.0f}},
        MeshDraw{.model = box_at({3.0f, 0.0f, -1.8f}, 0.5f), .mesh = r.box, .color = {0.1f, 0.8f, 0.8f, 1.0f}},
    };
    const Camera camera{.position = {0.0f, 0.0f, 5.0f}};
    const FrameData base =
        make_frame_data(camera, 1.0f, SunLight{.direction = {0.0f, 0.3f, 1.0f}, .color = glm::vec3{3.0f}}, 0.0f);
    c.check(probe->current().mip_levels() == 7, "a 64x64 probe cube has 7 mip levels");
    // Centre texel of every face (mip 0), the two off-centre +X texels, the last mip's +X texel, then the
    // whole +X base face for the mip-mean comparison. All RGBA16F texels.
    constexpr std::uint32_t kFaceTexels = 64 * 64;
    constexpr std::uint32_t kTexels = ReflectionProbe::kFaces + 3 + kFaceTexels;
    const auto record = [&](VkCommandBuffer cmd, VkBuffer dst) {
        record_reflection_probe_capture(cmd, *probe, *pipelines, r.pool, r.environment, r.shadow_map, *sky, base,
                                        glm::vec3{0.0f}, draws, 0);
        const Image& cube = probe->current();
        const VkImageMemoryBarrier2 to_transfer{
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
            .srcStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
            .srcAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
            .dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
            .dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT,
            .oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            .newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = cube.handle(),
            .subresourceRange = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                                 .levelCount = cube.mip_levels(),
                                 .layerCount = ReflectionProbe::kFaces},
        };
        const VkDependencyInfo dependency{.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                                          .imageMemoryBarrierCount = 1,
                                          .pImageMemoryBarriers = &to_transfer};
        vkCmdPipelineBarrier2(cmd, &dependency);
        const auto texel_region = [](std::uint32_t index, std::uint32_t mip, std::uint32_t layer, std::int32_t x,
                                     std::int32_t y, std::uint32_t width = 1, std::uint32_t height = 1) {
            return VkBufferImageCopy{.bufferOffset = index * sizeof(std::uint64_t),
                                     .imageSubresource = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                                                          .mipLevel = mip,
                                                          .baseArrayLayer = layer,
                                                          .layerCount = 1},
                                     .imageOffset = {.x = x, .y = y},
                                     .imageExtent = {.width = width, .height = height, .depth = 1}};
        };
        std::array<VkBufferImageCopy, ReflectionProbe::kFaces + 4> regions{};
        for (std::uint32_t face = 0; face < ReflectionProbe::kFaces; ++face) {
            regions[face] = texel_region(face, 0, face, 32, 32);
        }
        regions[6] = texel_region(6, 0, 0, 32, 12);  // above +X centre: the yellow box
        regions[7] = texel_region(7, 0, 0, 51, 32);  // right of +X centre: the cyan box
        regions[8] = texel_region(8, cube.mip_levels() - 1, 0, 0, 0); // last mip +X
        regions[9] = texel_region(9, 0, 0, 0, 0, 64, 64);            // whole +X base face
        vkCmdCopyImageToBuffer(cmd, cube.handle(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst,
                               static_cast<std::uint32_t>(regions.size()), regions.data());
        VkImageMemoryBarrier2 to_sampled = to_transfer;
        to_sampled.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
        to_sampled.srcAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
        to_sampled.dstStageMask = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
        to_sampled.dstAccessMask = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
        to_sampled.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        to_sampled.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        const VkDependencyInfo back{.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                                    .imageMemoryBarrierCount = 1,
                                    .pImageMemoryBarriers = &to_sampled};
        vkCmdPipelineBarrier2(cmd, &back);
    };
    const std::vector<std::byte> bytes = read_back(gpu, c, kTexels * sizeof(std::uint64_t), record);
    if (bytes.size() != kTexels * sizeof(std::uint64_t)) {
        return;
    }
    std::array<glm::vec4, ReflectionProbe::kFaces + 3> centres{};
    const std::span<const std::byte> view{bytes};
    const auto texel_at = [&](std::uint32_t i) {
        std::uint64_t texel = 0;
        std::memcpy(&texel, view.subspan(i * sizeof(texel), sizeof(texel)).data(), sizeof(texel));
        return glm::unpackHalf4x16(texel);
    };
    for (std::uint32_t i = 0; i < centres.size(); ++i) {
        centres[i] = texel_at(i);
    }
    glm::vec4 base_mean{0.0f};
    for (std::uint32_t i = 0; i < kFaceTexels; ++i) {
        base_mean += texel_at(ReflectionProbe::kFaces + 3 + i);
    }
    base_mean /= static_cast<float>(kFaceTexels);
    const auto show = [&](std::string_view face, glm::vec4 colour) {
        log::info("         probe {}: ({:.4f}, {:.4f}, {:.4f})", face, colour.r, colour.g, colour.b);
    };
    show("+X centre", centres[0]);
    show("-X centre", centres[1]);
    show("+Y centre", centres[2]);
    show("-Z centre", centres[5]);
    show("+X above centre", centres[6]);
    show("+X right of centre", centres[7]);
    show("last mip +X texel", centres[8]);
    log::info("         probe +X base mean: ({:.4f}, {:.4f}, {:.4f})", base_mean.r, base_mean.g, base_mean.b);
    c.check(probe->captured(), "probe reports a capture");
    c.check(centres[0].r > 0.15f && centres[0].r > 2.0f * centres[0].g && centres[0].r > 2.0f * centres[0].b,
            "the red opaque box lands at the +X face centre");
    // The -X box's material writes this colour only when probe_capturing() is set; without the flag its march
    // towards the face camera would read the grey fallback instead, so this fails if the flag is not recorded.
    // Blue 0.375 (not 0.875) also pins enabled clear: this is the first capture, binding 7 is the environment
    // stand-in, and it must not be sampled as a local capture.
    c.check(glm::all(glm::lessThan(glm::abs(glm::vec3{centres[1]} - glm::vec3{0.125f, 0.625f, 0.375f}),
                                   glm::vec3{1e-3f})),
            "the reflective box lands at the -X face centre shaded with capturing set and enabled clear");
    c.check(centres[2].g > 0.2f && centres[2].g > 2.0f * centres[2].r,
            "the green opaque box lands at the +Y face centre");
    c.check(centres[5].r > 0.2f && centres[5].b > 0.2f && centres[5].g < 0.5f * centres[5].r,
            "the magenta transparent box lands at the -Z face centre");
    c.check(centres[6].r > 0.15f && centres[6].g > 0.15f && centres[6].b < 0.5f * centres[6].r,
            "the yellow box lands above the +X centre (+Y is up on the face)");
    c.check(centres[7].g > 0.15f && centres[7].b > 0.15f && centres[7].r < 0.5f * centres[7].g,
            "the cyan box lands right of the +X centre (-Z is right on the face)");
    // Successive 2x2 box blits in FP16: the last texel is the base mean up to rounding at each level.
    c.check(glm::all(glm::lessThan(glm::abs(glm::vec3{centres[8]} - glm::vec3{base_mean}), glm::vec3{0.01f})),
            "the last mip texel is the mean of the +X base face (mip chain built)");
}


// Reflection probe sampling (PLAN 10.2g slice 2): conductors read binding 7 through shade_conductor(), with
// the probe replacing the environment/ground/contents fallback, SSR winning where it has a nearer validated
// hit, and the analytic sphere kept for distance arbitration and stale/rim sphere hits. A controlled-ray test
// material (probe_sampling_test.frag) aims the reflection ray; the capture scenes are opaque boxes and a green
// sphere standing in for the marble (its contents proxy is magenta, so probe colour and proxy colour can't be
// confused). The main renders use a dim sun so the centre pixel is mostly the reflected radiance under test;
// captures use a bright one so the captured scene is well lit.
void test_reflection_probe_sampling(const GpuContext& gpu, Checker& c)
{
    log::info("Self test: reflection probe sampling (conductors, arbitration, stale and rim marble)");
    constexpr VkExtent2D kExtent{.width = 65, .height = 65};
    auto resources = create_lit_test_resources(gpu, c, kExtent);
    if (!resources) {
        return;
    }
    LitTestResources& r = *resources;
    auto pipelines = create_lit_pipelines(gpu, r.cache, ReflectionProbe::kFormat, ReflectionProbe::kDepthFormat,
                                          "self-test probe sampling lit");
    auto sky = create_sky_pipeline(gpu, r.cache, ReflectionProbe::kFormat, ReflectionProbe::kDepthFormat,
                                   "self-test probe sampling sky");
    auto probe = ReflectionProbe::create(gpu, {.face_size = 64});
    auto copy = Image::create(gpu, {.format = r.output.format(),
                                    .extent = kExtent,
                                    .usage = kSceneColorCopyUsage,
                                    .debug_name = "self-test probe sampling color copy"});
    auto depth_copy = Image::create(gpu, {.format = VK_FORMAT_D32_SFLOAT,
                                          .extent = kExtent,
                                          .usage = kSceneDepthCopyUsage,
                                          .aspect = VK_IMAGE_ASPECT_DEPTH_BIT,
                                          .debug_name = "self-test probe sampling depth copy"});
    auto samplers = SceneSamplers::create(gpu);
    auto pool = MeshPool::create(gpu, {.max_vertices = 4096, .max_indices = 8192});
    if (!c.expect(pipelines, "probe lit pipelines created") || !c.expect(sky, "probe sky pipeline created") ||
        !c.expect(probe, "reflection probe created") || !c.expect(copy, "scene color copy created") ||
        !c.expect(depth_copy, "scene depth copy created") || !c.expect(samplers, "scene samplers created") ||
        !c.expect(pool, "mesh pool created")) {
        return;
    }
    UploadBatch upload{gpu};
    auto box = pool->add(upload, procgen::box(glm::vec3{1.0f}));
    auto sphere = pool->add(upload, procgen::icosphere(2));
    auto uploaded = upload.submit();
    auto sampling = add_lit_material(gpu, r.cache, r.pipelines,
                                     {.fragment_shader = "probe_sampling_test.frag",
                                      .debug_name = "self-test probe sampling",
                                      .pass = MaterialPass::Reflective});
    auto opaque_conductor = add_lit_material(gpu, r.cache, r.pipelines,
                                             {.fragment_shader = "lit_conductor.frag",
                                              .debug_name = "self-test opaque conductor"});
    auto probe_conductor = add_lit_material(gpu, r.cache, *pipelines,
                                            {.fragment_shader = "screen_reflection_conductor_test.frag",
                                             .debug_name = "self-test probe reflective conductor",
                                             .pass = MaterialPass::Reflective});
    auto bottom_exit = add_lit_material(gpu, r.cache, r.pipelines,
                                        {.fragment_shader = "probe_bottom_exit_test.frag",
                                         .debug_name = "self-test probe bottom exit",
                                         .pass = MaterialPass::Reflective});
    auto footprint = add_lit_material(gpu, r.cache, r.pipelines,
                                      {.fragment_shader = "probe_footprint_test.frag",
                                       .debug_name = "self-test probe footprint",
                                       .pass = MaterialPass::Reflective});
    // The controlled-ray material again, in the probe's format: a reflective draw inside a capture.
    auto probe_sampling = add_lit_material(gpu, r.cache, *pipelines,
                                           {.fragment_shader = "probe_sampling_test.frag",
                                            .debug_name = "self-test probe sampling in capture",
                                            .pass = MaterialPass::Reflective});
    if (!c.expect(box, "box added") || !c.expect(sphere, "sphere added") || !c.expect(uploaded, "meshes uploaded") ||
        !c.expect(sampling, "probe sampling material added") ||
        !c.expect(opaque_conductor, "opaque conductor material added") ||
        !c.expect(probe_conductor, "probe reflective conductor material added") ||
        !c.expect(bottom_exit, "probe bottom-exit material added") ||
        !c.expect(footprint, "probe footprint material added") ||
        !c.expect(probe_sampling, "probe sampling-in-capture material added")) {
        return;
    }
    const SceneInputs inputs = samplers->inputs(*copy, *depth_copy);
    const Camera camera{.position = {0.0f, 0.0f, 5.0f}};
    constexpr float kLodScale = 6.0f; // 64² probe: 7 mips
    const auto frame = [&](float flags, glm::vec3 anchor, glm::vec3 box_centre, glm::vec3 half_extents,
                           glm::vec4 recorded_marble = glm::vec4{0.0f}, float travel = 0.0f,
                           std::span<const SunOccluder> occluders = {}, float sun_power = 0.3f) {
        FrameData data = make_frame_data(camera, 1.0f,
                                         SunLight{.direction = {0.0f, 1.0f, 0.4f}, .color = glm::vec3{sun_power}},
                                         0.0f, {}, occluders);
        data.probe_position = glm::vec4{anchor, flags};
        data.probe_marble = recorded_marble;
        data.probe_box_centre = glm::vec4{box_centre, kLodScale};
        data.probe_box_half_extents = glm::vec4{half_extents, travel};
        return data;
    };
    const auto box_at = [&](glm::vec3 position, glm::vec3 scale, glm::vec3 color,
                            std::uint32_t material = kDefaultMaterial, glm::vec4 params = glm::vec4{0.0f}) {
        return MeshDraw{.model = glm::scale(glm::translate(glm::mat4{1.0f}, position), scale),
                        .mesh = *box,
                        .color = glm::vec4{color, 1.0f},
                        .roughness = 0.06f,
                        .material = material,
                        .params = params};
    };
    // One capture submission, waited: slot 0 is then free to reuse (reflection_probe.hpp's slot contract).
    const auto capture = [&](std::span<const MeshDraw> draws, glm::vec3 anchor, const FrameData& base) {
        auto commands = OneShotCommands::begin(gpu);
        if (!c.expect(commands, "one-shot command buffer begun")) {
            return false;
        }
        const bool recorded = record_reflection_probe_capture(commands->cmd(), *probe, *pipelines, *pool,
                                                              r.environment, r.shadow_map, *sky, base, anchor, draws, 0);
        c.check(recorded, "probe capture recorded");
        return recorded && c.expect(commands->submit_and_wait(), "probe capture submitted");
    };
    // Capture, then read the centre texel of one face back in the same submission.
    const auto capture_face_centre = [&](std::span<const MeshDraw> draws, glm::vec3 anchor, const FrameData& base,
                                         std::uint32_t face) -> std::optional<glm::vec4> {
        bool recorded = false;
        const std::vector<std::byte> bytes = read_back(gpu, c, sizeof(std::uint64_t), [&](VkCommandBuffer cmd,
                                                                                          VkBuffer dst) {
            recorded = record_reflection_probe_capture(cmd, *probe, *pipelines, *pool, r.environment, r.shadow_map,
                                                       *sky, base, anchor, draws, 0);
            if (!recorded) {
                return; // no capture recorded: don't copy the stale cube and pass on its texel
            }
            const Image& cube = probe->current();
            const auto barrier = [&](VkImageLayout from, VkImageLayout to, VkPipelineStageFlags2 src_stage,
                                     VkAccessFlags2 src_access, VkPipelineStageFlags2 dst_stage,
                                     VkAccessFlags2 dst_access) {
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
                    .image = cube.handle(),
                    .subresourceRange = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                                         .levelCount = cube.mip_levels(),
                                         .layerCount = ReflectionProbe::kFaces},
                };
                const VkDependencyInfo dependency{.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                                                  .imageMemoryBarrierCount = 1,
                                                  .pImageMemoryBarriers = &image_barrier};
                vkCmdPipelineBarrier2(cmd, &dependency);
            };
            barrier(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                    VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT,
                    VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
            const VkBufferImageCopy region{.imageSubresource = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                                                                .baseArrayLayer = face,
                                                                .layerCount = 1},
                                           .imageOffset = {.x = 32, .y = 32},
                                           .imageExtent = {.width = 1, .height = 1, .depth = 1}};
            vkCmdCopyImageToBuffer(cmd, cube.handle(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst, 1, &region);
            barrier(VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                    VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
                    VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        });
        c.check(recorded, "probe capture recorded");
        if (!recorded || bytes.size() != sizeof(std::uint64_t)) {
            return std::nullopt;
        }
        std::uint64_t texel = 0;
        std::memcpy(&texel, bytes.data(), sizeof(texel));
        return glm::unpackHalf4x16(texel);
    };
    // The centre pixel of the main view: opaque draws into the copy, then the reflective pass, both with the
    // probe bound on binding 7 (or the environment stand-in for a null ProbeInput).
    const auto centre = [&](const FrameData& data, std::span<const MeshDraw> draws,
                            const ProbeInput& probe_input) -> std::optional<glm::vec3> {
        if (r.frame_data.write(std::as_bytes(std::span{&data, 1})) != VK_SUCCESS) {
            c.check(false, "frame data written");
            return std::nullopt;
        }
        const std::size_t pixel_count = std::size_t{kExtent.width} * kExtent.height;
        const auto opaque_pass = [&](VkCommandBuffer cmd) {
            record_mesh_draws(cmd, r.pipelines, *pool, r.environment, r.shadow_map, r.frame_data.device_address(),
                              draws, MaterialPass::Opaque, {}, false, probe_input);
        };
        const auto reflective_pass = [&](VkCommandBuffer cmd) {
            record_mesh_draws(cmd, r.pipelines, *pool, r.environment, r.shadow_map, r.frame_data.device_address(),
                              draws, MaterialPass::Reflective, inputs, false, probe_input);
        };
        const std::vector<std::byte> bytes =
            read_back(gpu, c, pixel_count * sizeof(glm::vec4), [&](VkCommandBuffer cmd, VkBuffer dst) {
                record_offscreen_scene_test(cmd, dst, r.output, r.depth, *copy, *depth_copy, opaque_pass,
                                            reflective_pass);
            });
        if (bytes.size() != pixel_count * sizeof(glm::vec4)) {
            return std::nullopt;
        }
        std::vector<glm::vec4> pixels(pixel_count);
        std::memcpy(pixels.data(), bytes.data(), bytes.size());
        return glm::vec3{pixels[pixel_count / 2]};
    };
    const auto steel = [&](glm::vec3 ray) {
        return box_at({0.0f, 0.0f, 0.0f}, glm::vec3{0.5f}, glm::vec3{1.0f}, *sampling, glm::vec4{ray, 0.06f});
    };
    const auto show = [&](std::string_view name, glm::vec3 colour) {
        log::info("         {:28}: ({:.4f}, {:.4f}, {:.4f})", name, colour.r, colour.g, colour.b);
    };

    // Parallax formula on the CPU (the GPU case below proves the shader's): a downward ray from (1, 0, 0) meets
    // the box's floor at (1, -2, 0), so from the anchor (2, 1, 0) it samples along (-1, -3, 0).
    const glm::vec3 corrected = probe_box_direction_reference({1.0f, 0.0f, 0.0f}, {0.0f, -1.0f, 0.0f},
                                                              {2.0f, 1.0f, 0.0f}, {0.0f, -1.0f, 0.0f},
                                                              {4.0f, 1.0f, 4.0f});
    c.check(glm::length(corrected - glm::normalize(glm::vec3{-1.0f, -3.0f, 0.0f})) < 1e-6f,
            "box projection aims the sample at the box floor point from the anchor");
    c.check(probe_box_direction_reference({1.0f, 0.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, {2.0f, 1.0f, 0.0f},
                                          {0.0f, -1.0f, 0.0f}, glm::vec3{0.0f}) == glm::vec3{0.0f, -1.0f, 0.0f},
            "no probe box samples the ray plain");

    // Reflective-in-probe: a conductor box on -X facing a red box on +X. The first capture samples the
    // environment stand-in (no previous capture); the second samples the first capture and mirrors the red
    // box; the third is identical to the second (determinism once warmed up).
    {
        const std::array draws{
            box_at({3.0f, 0.0f, 0.0f}, glm::vec3{1.0f}, {0.8f, 0.1f, 0.1f}),
            box_at({-3.0f, 0.0f, 0.0f}, glm::vec3{1.0f}, glm::vec3{1.0f}, *probe_conductor,
                   glm::vec4{1.0f, 1.0f, 1.0f, 0.0f}),
        };
        const FrameData base = frame(0.0f, glm::vec3{0.0f}, glm::vec3{0.0f}, glm::vec3{10.0f},
                                     glm::vec4{0.0f}, 0.0f, {}, 3.0f);
        const auto first = capture_face_centre(draws, glm::vec3{0.0f}, base, 1); // -X face
        const auto second = capture_face_centre(draws, glm::vec3{0.0f}, base, 1);
        const auto third = capture_face_centre(draws, glm::vec3{0.0f}, base, 1);
        if (!first || !second || !third) {
            return;
        }
        show("reflective in probe, first", glm::vec3{*first});
        show("reflective in probe, second", glm::vec3{*second});
        c.check(first->g > first->r, "the first capture's reflective draw samples the environment, not the red box");
        c.check(second->r > 1.5f * second->g && second->r > 1.5f * second->b,
                "the second capture's reflective draw mirrors the red box from the previous capture");
        c.check(glm::all(glm::lessThan(glm::abs(glm::vec3{*third} - glm::vec3{*second}), glm::vec3{1e-4f})),
                "two captures of a static scene give identical centre pixels");
        c.check(probe->capture_position() == glm::vec3{0.0f}, "the probe records the capture anchor");
        // Moved anchor: scene and anchor both shift +8 in Y. The conductor's ray (+X from (-2.5, 8, 0)) meets
        // the probe box at (10, 8, 0); box-projected from the previous capture's anchor (the origin) that
        // samples the previous cube along (10, 8, 0), well above the red box, so it reads the environment
        // again. Sampling it from the new anchor (0, 8, 0) instead would aim along +X and mirror the red box,
        // so green-dominant here pins the previous anchor in the face frame data.
        const std::array moved_draws{
            box_at({3.0f, 8.0f, 0.0f}, glm::vec3{1.0f}, {0.8f, 0.1f, 0.1f}),
            box_at({-3.0f, 8.0f, 0.0f}, glm::vec3{1.0f}, glm::vec3{1.0f}, *probe_conductor,
                   glm::vec4{1.0f, 1.0f, 1.0f, 0.0f}),
        };
        const auto moved = capture_face_centre(moved_draws, glm::vec3{0.0f, 8.0f, 0.0f}, base, 1);
        if (!moved) {
            return;
        }
        show("reflective in probe, moved", glm::vec3{*moved});
        c.check(moved->g > moved->r,
                "a capture from a moved anchor samples the previous cube from its own anchor");
        c.check(probe->capture_position() == glm::vec3{0.0f, 8.0f, 0.0f},
                "the probe records the moved capture anchor for the main view");
    }

    // Mirror through the probe, with parallax: the ray (0.8, 0, -0.6) from the steel face (0, 0, 0.5) meets
    // the probe box (centre origin, half extents 2) at (2, 0, -1); from the anchor (0, 2, 0.5) that direction
    // holds a red box, while the uncorrected ray direction holds a blue one. SSR finds nothing (empty copy),
    // so red at the centre is the probe, box-projected. Disabled, the same face reads the uniform environment
    // (green-dominant), identically whether binding 7 holds the probe or the environment stand-in.
    {
        const glm::vec3 anchor{0.0f, 2.0f, 0.5f};
        const glm::vec3 ray{0.8f, 0.0f, -0.6f};
        const glm::vec3 corrected_dir = probe_box_direction_reference({0.0f, 0.0f, 0.5f}, ray, anchor,
                                                                      glm::vec3{0.0f}, glm::vec3{2.0f});
        const std::array capture_draws{
            box_at(anchor + (3.0f * corrected_dir), glm::vec3{0.35f}, {0.8f, 0.1f, 0.1f}),
            box_at(anchor + (3.0f * ray), glm::vec3{0.35f}, {0.1f, 0.1f, 0.8f}),
        };
        if (!capture(capture_draws, anchor,
                     frame(0.0f, anchor, glm::vec3{0.0f}, glm::vec3{2.0f}, glm::vec4{0.0f}, 0.0f, {}, 3.0f))) {
            return;
        }
        const std::array draws{steel(ray)};
        const auto enabled = centre(frame(kProbeFlagEnabled, anchor, glm::vec3{0.0f}, glm::vec3{2.0f}), draws,
                                    probe->input());
        const auto disabled = centre(frame(0.0f, anchor, glm::vec3{0.0f}, glm::vec3{2.0f}), draws, probe->input());
        const auto disabled_stand_in =
            centre(frame(0.0f, anchor, glm::vec3{0.0f}, glm::vec3{2.0f}), draws, ProbeInput{});
        if (!enabled || !disabled || !disabled_stand_in) {
            return;
        }
        show("mirror through probe", *enabled);
        show("mirror, probe disabled", *disabled);
        c.check(enabled->r > 1.5f * enabled->g && enabled->r > 1.5f * enabled->b,
                "a mirror facing a red box reads it through the probe, box-projected (SSR forced to miss)");
        c.check(disabled->g > disabled->r && disabled->g > disabled->b,
                "with the probe disabled the same mirror reads the environment fallback");
        c.check(glm::length(*disabled - *disabled_stand_in) < 1e-6f,
                "probe disabled is identical with the probe or the environment bound on binding 7");
    }

    // Opaque conductor: binding 7 is pushed for the opaque pass too. The front face reflects +Z, where the
    // capture holds a blue box; disabled it reads the environment.
    {
        const std::array capture_draws{box_at({0.0f, 0.0f, 3.0f}, glm::vec3{1.0f}, {0.1f, 0.1f, 0.8f})};
        if (!capture(capture_draws, glm::vec3{0.0f},
                     frame(0.0f, glm::vec3{0.0f}, glm::vec3{0.0f}, glm::vec3{0.0f}, glm::vec4{0.0f}, 0.0f, {}, 3.0f))) {
            return;
        }
        const std::array draws{box_at({0.0f, 0.0f, 0.0f}, glm::vec3{0.5f}, glm::vec3{1.0f}, *opaque_conductor,
                                      glm::vec4{1.0f, 1.0f, 1.0f, 0.0f})};
        const auto enabled = centre(frame(kProbeFlagEnabled, glm::vec3{0.0f}, glm::vec3{0.0f}, glm::vec3{0.0f}),
                                    draws, probe->input());
        const auto disabled = centre(frame(0.0f, glm::vec3{0.0f}, glm::vec3{0.0f}, glm::vec3{0.0f}), draws,
                                     probe->input());
        if (!enabled || !disabled) {
            return;
        }
        show("opaque conductor, probe", *enabled);
        c.check(enabled->b > 1.5f * enabled->r && enabled->b > enabled->g,
                "an opaque conductor samples the probe on binding 7");
        c.check(disabled->g > disabled->r, "an opaque conductor with the probe disabled reads the environment");
    }

    // The marble: a green sphere on the reflection ray, captured from an anchor offset towards the camera and
    // up (the slice-3 placement). Its contents proxy is magenta.
    {
        const glm::vec3 origin{0.0f, 0.0f, 0.5f}; // the steel face's centre
        const glm::vec3 ray{0.8f, 0.0f, -0.6f};
        const glm::vec3 marble = origin + (1.2f * ray);
        const glm::vec3 anchor{0.672f, 0.8f, 1.354f}; // ~1.79 m from the marble centre
        const std::array capture_draws{MeshDraw{.model = glm::scale(glm::translate(glm::mat4{1.0f}, marble),
                                                                    glm::vec3{0.5f}),
                                                .mesh = *sphere,
                                                .color = {0.1f, 0.8f, 0.2f, 1.0f}}};
        if (!capture(capture_draws, anchor,
                     frame(0.0f, anchor, glm::vec3{0.0f}, glm::vec3{4.0f}, glm::vec4{marble, 0.5f}, 0.0f, {}, 3.0f))) {
            return;
        }
        const auto occluder = [&](glm::vec3 centre_offset) {
            return std::array{SunOccluder{.centre = marble + centre_offset,
                                          .radius = 0.5f,
                                          .transmittance = {0.9f, 0.9f, 0.9f},
                                          .ior = 1.5f,
                                          .contents = {0.8f, 0.05f, 0.8f}}};
        };
        const auto marble_frame = [&](float flags, std::span<const SunOccluder> occluders, float travel = 0.0f) {
            return frame(flags, anchor, glm::vec3{0.0f}, glm::vec3{4.0f}, glm::vec4{marble, 0.5f}, travel,
                         occluders);
        };
        const std::array draws{steel(ray)};
        const auto fresh_occluders = occluder(glm::vec3{0.0f});
        const auto enabled = centre(marble_frame(kProbeFlagEnabled, fresh_occluders), draws, probe->input());
        const auto disabled = centre(marble_frame(0.0f, fresh_occluders), draws, probe->input());
        if (!enabled || !disabled) {
            return;
        }
        show("marble through probe", *enabled);
        show("marble, probe disabled", *disabled);
        c.check(enabled->g > 1.5f * enabled->r && enabled->g > 1.5f * enabled->b,
                "the marble's colour comes through the probe, not the contents average");
        c.check(disabled->r > disabled->g && disabled->b > disabled->g,
                "with the probe disabled the marble reads the contents-average proxy");

        // Arbitration: a red slab in the scene copy behind the marble. With the marble on the ray the probe
        // marble wins over the SSR floor hit; without the marble the SSR hit replaces the probe fill.
        const std::array slab_draws{
            box_at(origin + (2.2f * ray) - glm::vec3{0.0f, 0.0f, 0.2f}, {0.6f, 0.6f, 0.2f}, {0.8f, 0.1f, 0.1f}),
            steel(ray),
        };
        const auto occluded = centre(marble_frame(kProbeFlagEnabled, fresh_occluders), slab_draws, probe->input());
        const auto unoccluded = centre(marble_frame(kProbeFlagEnabled, {}), slab_draws, probe->input());
        if (!occluded || !unoccluded) {
            return;
        }
        show("marble occludes SSR", *occluded);
        show("SSR without marble", *unoccluded);
        c.check(occluded->g > 1.5f * occluded->r,
                "the marble occludes the SSR hit behind it (sphere-distance arbitration)");
        c.check(unoccluded->r > 1.5f * unoccluded->g,
                "without the marble the SSR hit replaces the probe fill");

        // Stale: the marble moved 0.30 m without recapture and the stale flag is set: the contents proxy, not
        // the probe background behind where the marble was. Moved 0.05 m, still trusted: the probe marble.
        const auto stale_occluders = occluder({0.0f, 0.3f, 0.0f});
        const auto stale = centre(marble_frame(kProbeFlagEnabled + kProbeFlagStale, stale_occluders), draws,
                                  probe->input());
        const auto moved_occluders = occluder({0.0f, 0.05f, 0.0f});
        const auto moved = centre(marble_frame(kProbeFlagEnabled, moved_occluders), draws, probe->input());
        if (!stale || !moved) {
            return;
        }
        show("stale marble", *stale);
        show("marble moved 0.05 m", *moved);
        c.check(stale->r > stale->g && stale->b > stale->g,
                "a stale marble reads the contents proxy, not the probe background");
        c.check(moved->g > 1.5f * moved->r, "a marble moved 0.05 m still reads through the probe");

        // Rim guard: at that same 0.05 m move, a ray grazing the far rim (hit direction 17° from the recorded
        // centre as seen from the anchor, outside the recorded disc's 16.2°) reads the contents proxy while
        // the centre ray above still reads the probe marble.
        const std::array rim_draws{steel(glm::normalize(glm::vec3{0.541f, 0.279f, -0.794f}))};
        const auto rim = centre(marble_frame(kProbeFlagEnabled, moved_occluders), rim_draws, probe->input());
        if (!rim) {
            return;
        }
        show("rim hit, marble moved", *rim);
        // Magenta-ish like the stale proxy above (direct sun whitens this ray's normal, so r and g are close),
        // and nothing like the probe marble's green (g eight times r there).
        c.check(rim->b > rim->g && rim->g < 1.1f * rim->r,
                "a rim hit outside the recorded disc reads the contents proxy (rim guard)");

        // Per-face disc: the marble back at the recorded centre (displacement 0, stale flag off) but the
        // capture travelled 0.05 m between faces. A ray whose hit direction is 15.4° from the recorded centre
        // is inside the unshrunk disc (16.2°) and outside the travel-shrunk one (14.6°): proxy with the
        // travel, probe marble without it.
        const std::array edge_draws{steel(glm::normalize(glm::vec3{0.827f, -0.206f, -0.524f}))};
        const auto edge_travelled =
            centre(marble_frame(kProbeFlagEnabled, fresh_occluders, 0.05f), edge_draws, probe->input());
        const auto edge_still = centre(marble_frame(kProbeFlagEnabled, fresh_occluders), edge_draws, probe->input());
        if (!edge_travelled || !edge_still) {
            return;
        }
        show("disc edge, travel 0.05 m", *edge_travelled);
        show("disc edge, no travel", *edge_still);
        c.check(edge_travelled->r > edge_travelled->g && edge_travelled->b > edge_travelled->g,
                "a hit outside the travel-shrunk disc reads the contents proxy");
        c.check(edge_still->g > edge_still->r && edge_still->g > edge_still->b,
                "the same hit inside the unshrunk disc reads the probe marble");
    }

    // Footprint sampling (G-047): a red box on +Z in the capture. The footprint material's ray rotates
    // about Y per screen pixel: at 0.001 rad/px the centre pixel magnifies the probe image (well under a
    // texel per pixel on the 64² face) and reads the box at the plain roughness LOD; at 0.6 rad/px its
    // footprint sweeps ~24 texels horizontally and none vertically -- a peg side's long thin ellipse -- so
    // the footprint average must pull the sky beside the box into the centre pixel: the red
    // desaturates towards the sky (blue up several-fold, red/blue ratio collapsing). Isotropic LOD at the
    // roughness floor would read the box nearly as saturated as the slow sweep (the box fills the roughness
    // blur), so this pins the footprint path, not just a blur.
    {
        const std::array capture_draws{box_at({0.0f, 0.0f, 3.0f}, glm::vec3{1.0f}, {0.8f, 0.1f, 0.1f})};
        if (!capture(capture_draws, glm::vec3{0.0f},
                     frame(0.0f, glm::vec3{0.0f}, glm::vec3{0.0f}, glm::vec3{0.0f}, glm::vec4{0.0f}, 0.0f, {}, 3.0f))) {
            return;
        }
        const auto sweep = [&](float radians_per_pixel) {
            const std::array draws{box_at({0.0f, 0.0f, 0.0f}, glm::vec3{0.5f}, glm::vec3{1.0f}, *footprint,
                                          glm::vec4{radians_per_pixel, 0.06f, 0.0f, 0.0f})};
            return centre(frame(kProbeFlagEnabled, glm::vec3{0.0f}, glm::vec3{0.0f}, glm::vec3{0.0f}), draws,
                          probe->input());
        };
        const auto slow = sweep(0.001f);
        const auto fast = sweep(0.6f);
        if (!slow || !fast) {
            return;
        }
        show("probe footprint, slow sweep", *slow);
        show("probe footprint, fast sweep", *fast);
        c.check(slow->r > 1.5f * slow->g && slow->r > 1.5f * slow->b,
                "a magnifying footprint reads the captured box at the roughness LOD");
        c.check(fast->b > 2.0f * slow->b && fast->r < 2.0f * fast->b,
                "a wide anisotropic footprint averages the scene beside the box into the centre pixel");
    }

    // Bottom-exit arbitration: the material hands shade_conductor() an unvalidated red fallback at 0.9
    // confidence (probe_bottom_exit_test.frag). Enabled on a horizontal ray, it must not blend over the
    // probe's blue box; disabled, it fills in over the environment as before the probe; downward, it is the
    // floor below the frame and blends over the probe too (G-044).
    {
        const std::array capture_draws{box_at({0.0f, 0.0f, 3.0f}, glm::vec3{1.0f}, {0.1f, 0.1f, 0.8f})};
        if (!capture(capture_draws, glm::vec3{0.0f},
                     frame(0.0f, glm::vec3{0.0f}, glm::vec3{0.0f}, glm::vec3{0.0f}, glm::vec4{0.0f}, 0.0f, {}, 3.0f))) {
            return;
        }
        const std::array draws{box_at({0.0f, 0.0f, 0.0f}, glm::vec3{0.5f}, glm::vec3{1.0f}, *bottom_exit,
                                      glm::vec4{0.0f, 0.0f, 1.0f, 0.06f})};
        const auto enabled = centre(frame(kProbeFlagEnabled, glm::vec3{0.0f}, glm::vec3{0.0f}, glm::vec3{0.0f}),
                                    draws, probe->input());
        const auto disabled = centre(frame(0.0f, glm::vec3{0.0f}, glm::vec3{0.0f}, glm::vec3{0.0f}), draws,
                                     probe->input());
        if (!enabled || !disabled) {
            return;
        }
        show("bottom exit, probe on", *enabled);
        show("bottom exit, probe off", *disabled);
        c.check(enabled->b > 1.5f * enabled->r,
                "an unvalidated bottom-exit fallback does not blend over the probe image");
        c.check(disabled->r > disabled->g && disabled->r > disabled->b,
                "with the probe disabled the bottom-exit fallback still fills in");
        // Downward, the same fallback is the floor below the frame and does blend over the probe: from the
        // anchor behind a peg that floor is occluded by the peg itself in the capture, which read as a pale
        // band down its camera-facing side (G-044).
        const std::array downward_draws{box_at({0.0f, 0.0f, 0.0f}, glm::vec3{0.5f}, glm::vec3{1.0f},
                                               *bottom_exit, glm::vec4{0.0f, -0.6f, 0.8f, 0.06f})};
        const auto downward = centre(frame(kProbeFlagEnabled, glm::vec3{0.0f}, glm::vec3{0.0f}, glm::vec3{0.0f}),
                                     downward_draws, probe->input());
        if (!downward) {
            return;
        }
        show("bottom exit downward, probe on", *downward);
        c.check(downward->r > downward->g && downward->r > downward->b,
                "a downward bottom-exit fallback blends over the probe image");
        // A floor exit (params longer than 1.5, probe_bottom_exit_test.frag): no radiance, a maple ground
        // proxy below. Downward over the probe's blue box it must read floor-like (r > g > b, nothing like
        // the blue), not the probe's cloud sea (G-045); horizontal, the gate keeps the probe image.
        const std::array floor_draws{box_at({0.0f, 0.0f, 0.0f}, glm::vec3{0.5f}, glm::vec3{1.0f}, *bottom_exit,
                                            glm::vec4{0.0f, -1.2f, 1.6f, 0.06f})};
        const auto floor_down = centre(frame(kProbeFlagEnabled, glm::vec3{0.0f}, glm::vec3{0.0f}, glm::vec3{0.0f}),
                                       floor_draws, probe->input());
        const std::array floor_side_draws{box_at({0.0f, 0.0f, 0.0f}, glm::vec3{0.5f}, glm::vec3{1.0f},
                                                 *bottom_exit, glm::vec4{0.0f, 0.0f, 2.0f, 0.06f})};
        const auto floor_side = centre(frame(kProbeFlagEnabled, glm::vec3{0.0f}, glm::vec3{0.0f}, glm::vec3{0.0f}),
                                       floor_side_draws, probe->input());
        if (!floor_down || !floor_side) {
            return;
        }
        show("floor exit downward, probe on", *floor_down);
        show("floor exit horizontal, probe on", *floor_side);
        // Floor-like, not the probe's blue: blue is the smallest channel and red is many times the probe
        // image's red (the direct sun and ambient keep g close to r, so no r > g ordering is pinned).
        c.check(floor_down->b < floor_down->r && floor_down->b < floor_down->g &&
                    floor_down->r > 5.0f * enabled->r,
                "a downward floor exit over the probe reads the ground proxy, not the probe image");
        c.check(floor_side->b > 1.5f * floor_side->r,
                "a horizontal floor exit does not blend over the probe image");
    }

    // Marble metadata belongs to the cube: a capture recorded stale with the marble at A, then a recapture
    // with the marble moved to B, must leave the probe describing B and fresh -- the renderer writes exactly
    // this metadata into the main view after a capture, so freshness recovers on recapture instead of
    // describing the previous cube forever.
    {
        const glm::vec4 marble_a{0.0f, 0.5f, 0.0f, 0.5f};
        const glm::vec4 marble_b{1.0f, 0.5f, 0.0f, 0.5f};
        const std::array draws{box_at({0.0f, 0.0f, 3.0f}, glm::vec3{1.0f}, {0.1f, 0.1f, 0.8f})};
        if (!capture(draws, glm::vec3{0.0f},
                     frame(kProbeFlagStale, glm::vec3{0.0f}, glm::vec3{0.0f}, glm::vec3{4.0f}, marble_a, 0.05f))) {
            return;
        }
        c.check(probe->capture_marble() == marble_a && probe->capture_travel() == 0.05f && probe->capture_stale(),
                "the probe records the capture's marble metadata, stale included");
        if (!capture(draws, glm::vec3{0.0f},
                     frame(0.0f, glm::vec3{0.0f}, glm::vec3{0.0f}, glm::vec3{4.0f}, marble_b, 0.0f))) {
            return;
        }
        c.check(probe->capture_marble() == marble_b && probe->capture_travel() == 0.0f && !probe->capture_stale(),
                "a recapture switches the marble metadata with the cube, freshness recovered");
    }

    // Freshness inside a capture is recomputed, not replayed: the previous capture was fresh when recorded,
    // but the marble has since moved 0.30 m, so a reflective draw in the next capture whose ray hits the
    // moved marble (inside the recorded disc, so the rim guard passes) must read the contents proxy, not
    // the previous cube's marble image. Stationary, the same draw reads the marble through the previous
    // capture. The steel geometry and ray are the marble block's; the capture anchor sits on +Z of the
    // steel face, so the -Z face centre is the steel centre pixel.
    {
        const glm::vec3 origin{0.0f, 0.0f, 0.5f}; // the steel face's centre
        const glm::vec3 ray{0.8f, 0.0f, -0.6f};
        const glm::vec3 marble = origin + (1.2f * ray);
        const glm::vec3 anchor{0.672f, 0.8f, 1.354f}; // the marble capture's anchor, as above
        const glm::vec3 steel_anchor{0.0f, 0.0f, 2.5f};
        const std::array marble_draws{MeshDraw{.model = glm::scale(glm::translate(glm::mat4{1.0f}, marble),
                                                                    glm::vec3{0.5f}),
                                               .mesh = *sphere,
                                               .color = {0.1f, 0.8f, 0.2f, 1.0f}}};
        const std::array steel_draws{
            box_at({0.0f, 0.0f, 0.0f}, glm::vec3{0.5f}, glm::vec3{1.0f}, *probe_sampling, glm::vec4{ray, 0.06f})};
        const auto occluder = [&](glm::vec3 marble_centre) {
            return std::array{SunOccluder{.centre = marble_centre,
                                          .radius = 0.5f,
                                          .transmittance = {0.9f, 0.9f, 0.9f},
                                          .ior = 1.5f,
                                          .contents = {0.8f, 0.05f, 0.8f}}};
        };
        const auto capture_marble = [&] {
            return capture(marble_draws, anchor,
                           frame(0.0f, anchor, glm::vec3{0.0f}, glm::vec3{4.0f}, glm::vec4{marble, 0.5f}, 0.0f,
                                 {}, 3.0f));
        };
        if (!capture_marble()) {
            return;
        }
        const glm::vec3 moved_marble = marble + glm::vec3{0.0f, 0.3f, 0.0f};
        const auto moved_occluders = occluder(moved_marble);
        const auto moved = capture_face_centre(
            steel_draws, steel_anchor,
            frame(0.0f, steel_anchor, glm::vec3{0.0f}, glm::vec3{4.0f}, glm::vec4{moved_marble, 0.5f}, 0.0f,
                  moved_occluders),
            5); // -Z face
        if (!moved || !capture_marble()) {
            return;
        }
        const auto fresh_occluders = occluder(marble);
        const auto stationary = capture_face_centre(
            steel_draws, steel_anchor,
            frame(0.0f, steel_anchor, glm::vec3{0.0f}, glm::vec3{4.0f}, glm::vec4{marble, 0.5f}, 0.0f,
                  fresh_occluders),
            5);
        if (!stationary) {
            return;
        }
        show("in capture, marble moved", glm::vec3{*moved});
        show("in capture, marble still", glm::vec3{*stationary});
        c.check(moved->r > moved->g && moved->b > moved->g,
                "a marble moved since the previous capture reads the contents proxy inside the next capture");
        c.check(stationary->g > 1.5f * stationary->r && stationary->g > 1.5f * stationary->b,
                "a stationary marble reads through the previous capture inside the next capture");
    }
}

// lit.frag reads the specular mip of its roughness (lod = roughness × (mips − 1)): the lit tests' uniform specular
// cube is cleared to a distinct color per mip, and a smooth-enough metal box (sun behind it: ambient only) must show
// mip 2's color at roughness 0.5 (lod 2) and the even blend of mips 2 and 3 at roughness 0.625 (lod 2.5). Reading
// mip 0 regardless, or mapping roughness to mips differently, fails here; the uniform tests can't see it.
void test_specular_mips(const GpuContext& gpu, Checker& c)
{
    log::info("Self test: specular mip selection by roughness");
    constexpr VkExtent2D kExtent{.width = 33, .height = 33};
    auto resources = create_lit_test_resources(gpu, c, kExtent);
    if (!resources) {
        return;
    }
    LitTestResources& r = *resources;
    const Image& specular = r.environment.specular();
    if (specular.mip_levels() != 5) {
        c.check(false, std::format("lit test specular cube has {} mips, expected 5", specular.mip_levels()));
        return;
    }
    // fp16-exact, and different in every channel from mip to mip.
    const auto mip_color = [](std::uint32_t mip) {
        const auto m = static_cast<float>(mip);
        return glm::vec3{0.125f * (m + 1.0f), 1.0f - (0.125f * m), 0.25f + (0.0625f * m)};
    };
    auto commands = OneShotCommands::begin(gpu);
    if (!c.expect(commands, "one-shot command buffer begun")) {
        return;
    }
    const auto transition = [&](VkImageLayout from, VkImageLayout to, VkPipelineStageFlags2 src_stage,
                                VkAccessFlags2 src_access, VkPipelineStageFlags2 dst_stage, VkAccessFlags2 dst_access) {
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
            .image = specular.handle(),
            .subresourceRange = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                                 .levelCount = specular.mip_levels(),
                                 .layerCount = specular.array_layers()},
        };
        const VkDependencyInfo dependency{.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                                          .imageMemoryBarrierCount = 1,
                                          .pImageMemoryBarriers = &image_barrier};
        vkCmdPipelineBarrier2(commands->cmd(), &dependency);
    };
    transition(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_NONE,
               VK_ACCESS_2_NONE, VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    for (std::uint32_t mip = 0; mip < specular.mip_levels(); ++mip) {
        const glm::vec3 color = mip_color(mip);
        const VkClearColorValue clear{.float32 = {color.r, color.g, color.b, 1.0f}};
        const VkImageSubresourceRange range{.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                                            .baseMipLevel = mip,
                                            .levelCount = 1,
                                            .layerCount = specular.array_layers()};
        vkCmdClearColorImage(commands->cmd(), specular.handle(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clear, 1,
                             &range);
    }
    transition(VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
               VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
               VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    if (!c.expect(commands->submit_and_wait(), "specular mips cleared")) {
        return;
    }

    const Camera camera{.position = {0.0f, 0.0f, 5.0f}};
    const FrameData data = make_frame_data(
        camera, 1.0f, SunLight{.direction = {0.0f, 0.2f, -1.0f}, .color = glm::vec3{3.0f}}, 0.0f); // sun behind
    if (r.frame_data.write(std::as_bytes(std::span{&data, 1})) != VK_SUCCESS) {
        c.check(false, "frame data written");
        return;
    }
    struct Case {
        float roughness;
        glm::vec3 radiance; // what the specular cube returns at lod = roughness × 4
    };
    const std::array cases{Case{.roughness = 0.5f, .radiance = mip_color(2)},
                           Case{.roughness = 0.625f, .radiance = (mip_color(2) + mip_color(3)) * 0.5f}};
    for (const Case& test : cases) {
        const MaterialParams material{.albedo = {0.9f, 0.9f, 0.9f}, .roughness = test.roughness, .metallic = 1.0f};
        const auto pixels =
            render_lit_boxes(gpu, c, r, kExtent, glm::scale(glm::mat4{1.0f}, glm::vec3{0.5f}), material);
        if (!pixels) {
            return;
        }
        const glm::vec3 expected =
            lit_reference(data, material, {0.0f, 0.0f, 0.5f}, {0.0f, 0.0f, 1.0f}, test.radiance);
        const glm::vec3 mip0 = lit_reference(data, material, {0.0f, 0.0f, 0.5f}, {0.0f, 0.0f, 1.0f}, mip_color(0));
        const glm::vec3 actual = (*pixels)[0];
        log::info("         roughness {:.3f}: centre ({:.4f}, {:.4f}, {:.4f}), reference ({:.4f}, {:.4f}, {:.4f}), "
                  "with mip 0 ({:.4f}, {:.4f}, {:.4f})",
                  test.roughness, actual.r, actual.g, actual.b, expected.r, expected.g, expected.b, mip0.r, mip0.g,
                  mip0.b);
        const glm::vec3 error = glm::abs(actual - expected) / glm::max(expected, glm::vec3{0.05f});
        c.check(glm::all(glm::lessThan(error, glm::vec3{2e-3f})),
                std::format("roughness {} reads the specular cube at lod {}", test.roughness, test.roughness * 4.0f));
    }
}

// The sun's shadow map (HANDBOOK A-040), through the production recording paths (record_shadow_pass(),
// record_mesh_draws()):
// - Depths: a box with its top at y = 0.5 under a sun straight overhead, bounds radius 2 around the origin, writes
//   depth 0.5 + 0.5 × 0.5 / 2 = 0.625 (reverse-Z: nearer the sun is greater) where it covers the map, and the
//   clear value 0 elsewhere.
// - PCF: the near box shadows the far box's front face under a sun 45° to the right. Seen from the camera, a pixel
//   in the umbra gets ambient light only (visibility 0), a pixel well outside gets the full sun (1, which also
//   rules out acne on the 45° receiver), and a pixel on the shadow's top edge something in between.
void test_shadows(const GpuContext& gpu, Checker& c)
{
    log::info("Self test: sun shadow map (depths, PCF)");
    constexpr VkExtent2D kExtent{.width = 33, .height = 33};
    auto resources = create_lit_test_resources(gpu, c, kExtent);
    if (!resources) {
        return;
    }
    LitTestResources& r = *resources;
    const Image& map = r.shadow_map.image();
    const std::uint32_t side = map.extent().width;

    // --- Depths -------------------------------------------------------------------------------------------------
    {
        const Camera camera{.position = {0.0f, 0.0f, 5.0f}};
        const FrameData data = make_frame_data(camera, 1.0f, SunLight{.direction = {0.0f, 1.0f, 0.0f}}, 0.0f,
                                               ShadowBounds{.centre = glm::vec3{0.0f}, .radius = 2.0f});
        if (r.frame_data.write(std::as_bytes(std::span{&data, 1})) != VK_SUCCESS) {
            c.check(false, "frame data written");
            return;
        }
        // The second box (clip x 0.45 to 0.75, in the region checked for the clear depth) doesn't cast a shadow.
        const std::array draws{
            MeshDraw{.model = glm::scale(glm::mat4{1.0f}, glm::vec3{0.5f}), .mesh = r.box},
            MeshDraw{.model = glm::scale(glm::translate(glm::mat4{1.0f}, glm::vec3{1.2f, 0.0f, 0.0f}), glm::vec3{0.3f}),
                     .mesh = r.box,
                     .casts_shadow = false},
        };
        const auto transition = [&](VkCommandBuffer cmd, VkImageLayout from, VkImageLayout to,
                                    VkPipelineStageFlags2 src_stage, VkAccessFlags2 src_access,
                                    VkPipelineStageFlags2 dst_stage, VkAccessFlags2 dst_access) {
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
                .image = map.handle(),
                .subresourceRange = {.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT, .levelCount = 1, .layerCount = 1},
            };
            const VkDependencyInfo dependency{.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                                              .imageMemoryBarrierCount = 1,
                                              .pImageMemoryBarriers = &image_barrier};
            vkCmdPipelineBarrier2(cmd, &dependency);
        };
        const auto record = [&](VkCommandBuffer cmd, VkBuffer dst) {
            record_shadow_pass(cmd, r.shadow_map, r.pipelines, r.pool, r.frame_data.device_address(), draws);
            transition(cmd, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                       VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_NONE, VK_PIPELINE_STAGE_2_COPY_BIT,
                       VK_ACCESS_2_TRANSFER_READ_BIT);
            const VkBufferImageCopy region{
                .imageSubresource = {.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT, .layerCount = 1},
                .imageExtent = {.width = side, .height = side, .depth = 1},
            };
            vkCmdCopyImageToBuffer(cmd, map.handle(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst, 1, &region);
            transition(cmd, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                       VK_PIPELINE_STAGE_2_COPY_BIT, VK_ACCESS_2_NONE, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                       VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
        };
        const std::size_t texels = std::size_t{side} * side;
        const std::vector<std::byte> bytes = read_back(gpu, c, texels * sizeof(float), record);
        if (bytes.size() != texels * sizeof(float)) {
            c.check(false, std::format("shadow map read back with {} bytes, expected {}", bytes.size(),
                                       texels * sizeof(float)));
            return;
        }
        std::vector<float> depths(texels);
        std::memcpy(depths.data(), bytes.data(), bytes.size());
        // The box covers clip space ±0.25 on both axes: texel centres strictly inside get its top, those clearly
        // outside the clear value; the one-texel ring on the edge is left out (rasterization rules decide it).
        constexpr float kTop = 0.625f;
        const float inner = 0.375f * static_cast<float>(side);
        const float outer = 0.625f * static_cast<float>(side);
        float worst_top = 0.0f;
        float worst_clear = 0.0f;
        int covered = 0;
        for (std::uint32_t y = 0; y < side; ++y) {
            for (std::uint32_t x = 0; x < side; ++x) {
                const glm::vec2 centre = glm::vec2{x, y} + 0.5f;
                const float depth = depths[(std::size_t{y} * side) + x];
                const bool in_x = centre.x > inner + 1.0f && centre.x < outer - 1.0f;
                const bool in_y = centre.y > inner + 1.0f && centre.y < outer - 1.0f;
                const bool out = centre.x < inner - 1.0f || centre.x > outer + 1.0f || centre.y < inner - 1.0f ||
                                 centre.y > outer + 1.0f;
                if (in_x && in_y) {
                    worst_top = std::isfinite(depth) ? std::max(worst_top, std::abs(depth - kTop))
                                                     : std::numeric_limits<float>::infinity();
                    ++covered;
                } else if (out) {
                    worst_clear = std::isfinite(depth) ? std::max(worst_clear, std::abs(depth))
                                                       : std::numeric_limits<float>::infinity();
                }
            }
        }
        log::info("         depths: {} texels under the box, worst error {:.2e} (top {}), outside {:.2e} (clear 0)",
                  covered, worst_top, kTop, worst_clear);
        c.check(covered > 0 && worst_top < 1e-5f, "shadow map holds the box top's reverse-Z depth under the box");
        c.check(worst_clear == 0.0f, "shadow map keeps the clear depth (0) outside the box, and a draw that doesn't "
                                     "cast a shadow leaves it alone");
    }

    // --- PCF ----------------------------------------------------------------------------------------------------
    const Camera camera{.position = {0.0f, 0.0f, 5.0f}};
    const glm::vec3 sun_direction = glm::normalize(glm::vec3{1.0f, 0.0f, 1.0f});
    const SunLight sun{.direction = sun_direction, .color = glm::vec3{3.0f}};
    const FrameData data =
        make_frame_data(camera, 1.0f, sun, 0.0f, ShadowBounds{.centre = {0.0f, 0.0f, -1.0f}, .radius = 2.5f});
    if (r.frame_data.write(std::as_bytes(std::span{&data, 1})) != VK_SUCCESS) {
        c.check(false, "frame data written");
        return;
    }
    const MaterialParams near_material{.albedo = {0.8f, 0.1f, 0.1f}, .roughness = 0.4f};
    const std::vector<glm::vec4> pixels = render_lit_box_pixels(
        gpu, c, r, kExtent, glm::scale(glm::mat4{1.0f}, glm::vec3{0.5f}), near_material, true);
    if (pixels.size() != std::size_t{kExtent.width} * kExtent.height) {
        c.check(false, "lit pixels read back");
        return;
    }
    // The far box's front face (z = -1.5, 6.5 in front of the camera) behind a pixel centre.
    const float tan_half_fov = std::tan(camera.vertical_fov * 0.5f);
    const auto far_point = [&](std::uint32_t px, std::uint32_t py) {
        const glm::vec2 ndc = ((glm::vec2{px, py} + 0.5f) / static_cast<float>(kExtent.width) * 2.0f) - 1.0f;
        return glm::vec3{ndc.x * 6.5f * tan_half_fov, -ndc.y * 6.5f * tan_half_fov, -1.5f};
    };
    // The near box (x, y, z within ±0.5) shadows x from -1.5 to -0.5, y within ±0.5 on the far face; left of the
    // near box's silhouette (x < -0.72 there) the shadow is visible.
    const MaterialParams far_material{.albedo = {0.1f, 0.8f, 0.1f}};
    FrameData no_sun = data;
    no_sun.sun_color = glm::vec4{0.0f};
    struct Probe {
        std::string_view name;
        std::uint32_t x;
        std::uint32_t y;
    };
    constexpr std::array kProbes{Probe{.name = "umbra", .x = 12, .y = 16}, Probe{.name = "edge", .x = 12, .y = 14},
                                 Probe{.name = "lit", .x = 12, .y = 10}};
    std::array<float, kProbes.size()> visibility{};
    for (std::size_t i = 0; i < kProbes.size(); ++i) {
        const Probe& probe = kProbes[i];
        const glm::vec3 position = far_point(probe.x, probe.y);
        const glm::vec3 full = lit_reference(data, far_material, position, {0.0f, 0.0f, 1.0f});
        const glm::vec3 ambient = lit_reference(no_sun, far_material, position, {0.0f, 0.0f, 1.0f});
        const glm::vec3 actual{pixels[(std::size_t{probe.y} * kExtent.width) + probe.x]};
        // Green carries the most sunlight: visibility = (actual - ambient) / (full - ambient).
        visibility[i] = (actual.g - ambient.g) / (full.g - ambient.g);
        log::info("         {:5} at ({:+.2f}, {:+.2f}): ({:.4f}, {:.4f}, {:.4f}); ambient only {:.4f}, full sun {:.4f}: "
                  "visibility {:.3f}",
                  probe.name, position.x, position.y, actual.r, actual.g, actual.b, ambient.g, full.g, visibility[i]);
    }
    c.check(std::abs(visibility[0]) < 1e-3f, "PCF: a point in the umbra gets no sunlight");
    c.check(visibility[1] > 0.05f && visibility[1] < 0.95f, "PCF: a point on the shadow edge is partly lit");
    c.check(std::abs(visibility[2] - 1.0f) < 1e-3f, "PCF: a point outside the shadow gets all of it (no acne)");
}

// The sun shadow map's near layer (NearShadow), through the production recording paths:
// - Matrices: the near view keeps the bounds' depth range and moves in whole texels; a radius that adds nothing is none.
// - Contact: a block standing on the far box's front face, the sun 45 degrees to its right. 2 cm from the block's foot
//   the near layer (1 cm texels) is dark, where the bounds' layer alone (8 cm texels) still lets sun in.
// - Agreement: the near box shades the far box's face from outside the near view's radius. Wherever the bounds' layer
//   alone says fully lit or fully dark, inside the near view, across its blend and outside, so does the pair.
void test_near_shadow(const GpuContext& gpu, Checker& c)
{
    log::info("Self test: sun shadow map's near layer (snapping, contact, blend)");
    const glm::vec3 sun_direction = glm::normalize(glm::vec3{1.0f, 0.0f, 1.0f});
    const SunLight sun{.direction = sun_direction, .color = glm::vec3{3.0f}};

    // --- Matrices -----------------------------------------------------------------------------------------------
    {
        const glm::vec3 slanted = glm::normalize(glm::vec3{0.4f, 0.8f, 0.3f});
        const ShadowBounds bounds{.centre = {3.0f, 1.0f, -50.0f}, .radius = 70.0f};
        constexpr float kHalfTexels = 1024.0f; // clip units to texels of a 2048 map
        const glm::vec4 still{2.0f, 0.5f, -41.0f, 1.0f};
        const glm::vec4 in_bounds = sun_shadow_matrix(slanted, bounds) * still;
        const auto project = [&](glm::vec3 centre) {
            return sun_near_shadow_matrix(slanted, bounds, {.centre = centre, .radius = 10.0f, .map_size = 2048}) * still;
        };
        const glm::vec4 start = project({0.0f, 0.5f, -40.0f});
        float worst_fraction = 0.0f;
        float worst_depth = 0.0f;
        float moved = 0.0f;
        for (int i = 1; i <= 200; ++i) { // 0.6 m in steps of 3 mm, a third of a texel
            const glm::vec4 now = project(glm::vec3{0.0f, 0.5f, -40.0f} + (0.003f * static_cast<float>(i) *
                                                                           glm::vec3{0.6f, 0.0f, -0.8f}));
            const glm::vec2 texels = glm::vec2{now - start} * kHalfTexels;
            const glm::vec2 fraction = glm::abs(texels - glm::round(texels));
            worst_fraction = std::max({worst_fraction, fraction.x, fraction.y});
            worst_depth = std::max(worst_depth, std::abs(now.z - in_bounds.z));
            moved = std::max({moved, std::abs(texels.x), std::abs(texels.y)});
        }
        log::info("         a still point moved up to {:.0f} texels, at most {:.4f} off a whole one", moved,
                  worst_fraction);
        c.check(moved > 10.0f && worst_fraction < 0.01f, "the near view follows its centre in whole texels");
        c.check(worst_depth == 0.0f, "the near view keeps the shadow bounds' depth range");

        const FrameData none = make_frame_data(Camera{}, 1.0f, sun, 0.0f, bounds);
        const FrameData wider =
            make_frame_data(Camera{}, 1.0f, sun, 0.0f, bounds, {}, {.radius = bounds.radius, .map_size = 2048});
        c.check(none.shadow_near.x == 0.0f && none.sun_near_view_projection == none.sun_view_projection &&
                    wider.shadow_near.x == 0.0f && wider.sun_near_view_projection == wider.sun_view_projection,
                "without a near view, or with one no smaller than the bounds, the bounds' view alone is used");
    }

    constexpr VkExtent2D kExtent{.width = 65, .height = 65};
    auto resources = create_lit_test_resources(gpu, c, kExtent);
    if (!resources) {
        return;
    }
    LitTestResources& r = *resources;
    constexpr float kFaceZ = -1.5f; // the far box's front face, the receiver
    const ShadowBounds bounds{.centre = {0.0f, 0.0f, -1.0f}, .radius = 2.5f};
    // The point of the face behind a pixel's centre, for a camera looking along -Z.
    const auto face_point = [&](const Camera& camera, std::uint32_t px, std::uint32_t py) {
        const float reach = (camera.position.z - kFaceZ) * std::tan(camera.vertical_fov * 0.5f);
        const glm::vec2 ndc = ((glm::vec2{px, py} + 0.5f) / static_cast<float>(kExtent.width) * 2.0f) - 1.0f;
        return glm::vec3{camera.position.x + (ndc.x * reach), camera.position.y - (ndc.y * reach), kFaceZ};
    };
    const std::size_t pixel_count = std::size_t{kExtent.width} * kExtent.height;
    // Share of the sun reaching every pixel, between the same picture without shadows and without the sun; empty on
    // failure.
    const auto visibilities = [&](const Camera& camera, const glm::mat4& block, const NearShadow& near_view) {
        const FrameData shadowed = make_frame_data(camera, 1.0f, sun, 0.0f, bounds, {}, near_view);
        const FrameData full = make_frame_data(camera, 1.0f, sun, 0.0f);
        FrameData ambient = full;
        ambient.sun_color = glm::vec4{0.0f};
        std::array<std::vector<glm::vec4>, 3> images;
        std::vector<float> result;
        for (std::size_t i = 0; const FrameData* data : std::array<const FrameData*, 3>{&shadowed, &full, &ambient}) {
            if (r.frame_data.write(std::as_bytes(std::span{data, 1})) != VK_SUCCESS) {
                return result;
            }
            images[i] = render_lit_box_pixels(gpu, c, r, kExtent, block, {.albedo = {0.8f, 0.1f, 0.1f}}, true);
            if (images[i].size() != pixel_count) {
                return result;
            }
            ++i;
        }
        result.reserve(pixel_count);
        for (std::size_t i = 0; i < pixel_count; ++i) {
            result.push_back((images[0][i].g - images[2][i].g) / (images[1][i].g - images[2][i].g));
        }
        return result;
    };

    // --- Contact ------------------------------------------------------------------------------------------------
    {
        // A 20 cm block on the face, x within 10 cm of 0; its shadow runs from its foot at x = -0.1 to x = -0.3.
        const glm::mat4 block =
            glm::scale(glm::translate(glm::mat4{1.0f}, glm::vec3{0.0f, 0.0f, kFaceZ + 0.1f}), glm::vec3{0.1f});
        const Camera camera{.position = {-0.25f, 0.0f, kFaceZ + 0.4f}};
        const std::vector<float> fine =
            visibilities(camera, block, {.centre = {0.0f, 0.0f, kFaceZ}, .radius = 0.32f, .map_size = kLitShadowMapSize});
        const std::vector<float> coarse = visibilities(camera, block, {});
        if (fine.size() != pixel_count || coarse.size() != pixel_count) {
            c.check(false, "contact shadow pixels read back");
            return;
        }
        const std::uint32_t row = kExtent.height / 2;
        std::uint32_t foot = 0; // the last pixel at least 1 cm clear of the block
        while (foot + 1 < kExtent.width && face_point(camera, foot + 1, row).x < -0.11f) {
            ++foot;
        }
        const std::size_t index = (std::size_t{row} * kExtent.width) + foot;
        const float gap = -0.1f - face_point(camera, foot, row).x;
        log::info("         {:.1f} cm from the block's foot: visibility {:.3f}, with the bounds' layer alone {:.3f}",
                  gap * 100.0f, fine[index], coarse[index]);
        c.check(gap < 0.02f && fine[index] < 0.1f, "a block's shadow starts within 2 cm of its foot");
        c.check(coarse[index] > fine[index] + 0.2f, "which the bounds' layer alone can't show");
    }

    // --- Agreement ----------------------------------------------------------------------------------------------
    {
        const glm::mat4 block = glm::scale(glm::mat4{1.0f}, glm::vec3{0.5f}); // 1.9 m from the near view's centre
        const Camera camera{.position = {0.0f, 0.0f, 5.0f}};
        const NearShadow near_view{.centre = {-1.0f, 0.5f, kFaceZ}, .radius = 0.6f, .map_size = kLitShadowMapSize};
        const std::vector<float> pair = visibilities(camera, block, near_view);
        const std::vector<float> alone = visibilities(camera, block, {});
        if (pair.size() != pixel_count || alone.size() != pixel_count) {
            c.check(false, "near layer pixels read back");
            return;
        }
        const glm::mat4 view = sun_near_shadow_matrix(sun_direction, bounds, near_view);
        std::array<int, 2> inside{}; // pixels compared well inside the near view: dark, lit
        int blended = 0;
        float worst = 0.0f;
        for (std::size_t i = 0; i < pixel_count; ++i) {
            const glm::vec3 position = face_point(camera, static_cast<std::uint32_t>(i % kExtent.width),
                                                  static_cast<std::uint32_t>(i / kExtent.width));
            const bool dark = std::abs(alone[i]) < 1e-3f;
            // The face's own pixels: within it, and left of the near box as the camera sees it.
            if (position.x < -1.45f || position.x > -0.75f || std::abs(position.y) > 1.45f ||
                (!dark && std::abs(alone[i] - 1.0f) > 1e-3f)) {
                continue;
            }
            worst = std::isfinite(pair[i]) ? std::max(worst, std::abs(pair[i] - alone[i]))
                                           : std::numeric_limits<float>::infinity();
            const glm::vec2 across = glm::abs(glm::vec2{view * glm::vec4{position, 1.0f}});
            const float edge = std::max(across.x, across.y);
            if (edge < 0.75f) {
                ++inside[dark ? 0 : 1];
            } else if (edge < 0.87f) { // lighting.glsl blends from 1 - 8/64 - 0.1 to 1 - 8/64
                ++blended;
            }
        }
        log::info("         {} dark and {} lit pixels inside the near view, {} in its blend: worst difference {:.2e}",
                  inside[0], inside[1], blended, worst);
        c.check(inside[0] > 0 && inside[1] > 0 && blended > 0 && worst < 2e-3f,
                "the near layer agrees with the bounds' layer inside, across the blend and outside, also for the shadow "
                "of a caster outside its radius");
    }
}

// Sun occluders (HANDBOOK A-044): a glass sphere between the overhead sun and a horizontal receiver face (the top of
// a box at y = -1.5, camera above looking down), with no shadow casters. The receiver is a floor because that is what
// the model is exact for: since A-066 the effect fades out on vertical receivers, which the last case checks. Every
// pixel of the face matches sun_occlusion_reference() through lit_reference(); with IOR 1 the shadow is the tint
// alone; with IOR 1.5 the sphere focuses the sun: a bright core, a dark ring around it. With a sun transmittance shader
// tinting the sphere's -X side, the light carries that tint to the other side (the face lies past the crossing).
void test_sun_occluders(const GpuContext& gpu, Checker& c)
{
    log::info("Self test: sun occluders (glass sphere shadows)");
    constexpr VkExtent2D kExtent{.width = 65, .height = 65}; // odd: the centre pixel looks along the view axis
    auto resources = create_lit_test_resources(gpu, c, kExtent);
    if (!resources) {
        return;
    }
    LitTestResources& r = *resources;
    const Camera camera{.position = {0.0f, 5.0f, 0.0f},
                        .orientation = yaw_pitch_orientation(0.0f, -0.5f * std::numbers::pi_v<float>)}; // looking down
    const glm::vec3 l{0.0f, 1.0f, 0.0f}; // the sun overhead, behind the camera: the face is lit square on
    const SunLight sun{.direction = l, .color = glm::vec3{3.0f}};
    const MaterialParams receiver_material{.albedo = {0.1f, 0.8f, 0.1f}};
    // The receiver: a box whose top face (y = -1.5, x and z within +-1.5) is the floor the sphere shades. The
    // harness's far box sits off to -Z and never covers the checked pixels.
    const glm::mat4 receiver_model =
        glm::scale(glm::translate(glm::mat4{1.0f}, glm::vec3{0.0f, -3.0f, 0.0f}), glm::vec3{1.5f});
    constexpr float kRadius = 1.0f;
    constexpr float kDistance = 2.25f; // from the sphere's centre to the face, along the sun
    const glm::vec3 centre{0.0f, -1.5f + kDistance, 0.0f};
    const float tan_half_fov = std::tan(camera.vertical_fov * 0.5f);
    const auto face_point = [&](std::uint32_t px, std::uint32_t py) { // the face (y = -1.5) behind a pixel centre
        const glm::vec2 ndc = ((glm::vec2{px, py} + 0.5f) / static_cast<float>(kExtent.width) * 2.0f) - 1.0f;
        return glm::vec3{ndc.x * 6.5f * tan_half_fov, -1.5f, ndc.y * 6.5f * tan_half_fov};
    };
    const FrameData unoccluded = make_frame_data(camera, 1.0f, sun, 0.0f);
    // Whether any of the rings lighting `position` entered within two transmittance texels of the pattern's edge
    // (x = centre - 0.1 R), following sun_occlusion_reference()'s rings.
    const auto near_pattern_edge = [&](const FrameData& data, glm::vec3 position, const TransmittancePattern& pattern) {
        constexpr float kTexel = 2.0f * 2.5f / static_cast<float>(kLitTransmittanceSize); // bounds radius 2.5
        const glm::vec3 to_centre = pattern.centre - position;
        const float d = glm::dot(to_centre, l);
        const glm::vec3 lateral = (d * l) - to_centre;
        const float rho = glm::length(lateral);
        const glm::vec3 outward = rho > 1e-6f ? lateral / rho : fallback_outward(l);
        const float blur = 0.5f * kSunSinRadius * d / kRadius; // the rings' Gaussian width
        float previous = 0.0f;
        bool has_previous = true;
        for (int k = 0; k < kLensSamples; ++k) {
            const float b = (static_cast<float>(k) + 0.5f) / static_cast<float>(kLensSamples);
            const float landing = sphere_landing_reference(b, data.occluder_glass[0].a, d / kRadius);
            if (landing > 1e5f) {
                has_previous = false;
                continue;
            }
            const float width = std::max(blur, has_previous ? 0.75f * std::abs(landing - previous) : 0.0f);
            previous = landing;
            has_previous = true;
            const float ring = std::abs(landing);
            if (std::abs((rho / kRadius) - ring) > 4.0f * width) {
                continue;
            }
            // Every map lookup of ring_transmittance_reference() that carries weight.
            const glm::vec3 toward = outward * (landing < 0.0f ? -1.0f : 1.0f);
            const glm::vec3 across = glm::cross(l, toward);
            const float spread = (rho / kRadius) * ring / (width * width);
            for (int j = 0; j < 8; ++j) {
                const float phi = static_cast<float>(j) * (std::numbers::pi_v<float> / 4.0f);
                if (j > 0 && (spread >= 32.0f || std::exp(spread * (std::cos(phi) - 1.0f)) < 1e-3f)) {
                    continue;
                }
                const float entry_x = ((std::cos(phi) * toward.x) + (std::sin(phi) * across.x)) * b * kRadius;
                if (std::abs(entry_x + (0.1f * pattern.radius)) < 2.0f * kTexel) {
                    return true;
                }
            }
        }
        return false;
    };
    FrameData no_sun = unoccluded;
    no_sun.sun_color = glm::vec4{0.0f};

    struct Result {
        float worst_error = 0.0f;  // GPU vs CPU, relative to the pixel's value
        glm::vec3 centre{0.0f};    // sun visibility at the sphere's axis
        float ring = 0.0f;         // brightest visibility 0.6..0.85 R off the axis
        float outside = 0.0f;      // worst darkening (1 - visibility) beyond 1.15 R
        float worst_unchanged = 0.0f; // worst |visibility - 1| anywhere on the face
        glm::vec3 left{0.0f};      // sun visibility two pixels left and right of the axis
        glm::vec3 right{0.0f};
    };
    // With `pattern`: shadow bounds (the transmittance map's view) around the sphere, and the pattern drawn into it.
    const auto run = [&](const SunOccluder& occluder,
                         const TransmittancePattern* pattern = nullptr) -> std::optional<Result> {
        const ShadowBounds bounds =
            pattern != nullptr ? ShadowBounds{.centre = glm::vec3{0.0f}, .radius = 2.5f} : ShadowBounds{};
        const FrameData data = make_frame_data(camera, 1.0f, sun, 0.0f, bounds, std::span{&occluder, 1});
        if (r.frame_data.write(std::as_bytes(std::span{&data, 1})) != VK_SUCCESS) {
            c.check(false, "frame data written");
            return std::nullopt;
        }
        std::vector<MeshDraw> extra;
        if (pattern != nullptr) {
            extra.push_back(MeshDraw{
                .model = glm::scale(glm::translate(glm::mat4{1.0f}, occluder.centre), glm::vec3{occluder.radius}),
                .mesh = r.box,
                .material = r.pattern_material,
                .params = glm::vec4{pattern->radius, pattern->tint},
                .casts_shadow = false});
        }
        const std::vector<glm::vec4> pixels =
            render_lit_box_pixels(gpu, c, r, kExtent, receiver_model, receiver_material, pattern != nullptr, extra);
        if (pixels.size() != std::size_t{kExtent.width} * kExtent.height) {
            c.check(false, "occluder pixels read back");
            return std::nullopt;
        }
        Result result;
        for (std::uint32_t y = 0; y < kExtent.height; ++y) {
            for (std::uint32_t x = 0; x < kExtent.width; ++x) {
                const glm::vec3 position = face_point(x, y);
                if (std::abs(position.x) > 1.4f || std::abs(position.z) > 1.4f) {
                    continue; // off the face, or too close to its edge
                }
                if (pattern != nullptr && position.z < -1.05f) {
                    // The pattern case alone draws the shadow pass, and the harness's far box (top y = 1.5,
                    // z <= -1.5) shadows the receiver's -Z strip: its PCF edge reaches ~5 shadow texels
                    // (5 * 2 * 2.5 / 64 = 0.39 m) past z = -1.5. lit_reference() has no shadow map, so those
                    // pixels can't match it; the pattern assertions live around the axis, well clear of here.
                    continue;
                }
                const glm::vec3 normal{0.0f, 1.0f, 0.0f};
                const glm::vec3 actual{pixels[(std::size_t{y} * kExtent.width) + x]};
                const glm::vec3 expected =
                    lit_reference(data, receiver_material, position, normal, kLitAmbient, pattern);
                const glm::vec3 ambient = lit_reference(no_sun, receiver_material, position, normal);
                const glm::vec3 full = lit_reference(unoccluded, receiver_material, position, normal);
                const float error = glm::length(actual - expected) / glm::length(expected);
                // Not compared where the map filters the pattern's edge (the CPU's pattern is sharp).
                if (pattern == nullptr || !near_pattern_edge(data, position, *pattern)) {
                    result.worst_error = std::isfinite(error) ? std::max(result.worst_error, error)
                                                              : std::numeric_limits<float>::infinity();
                }
                const glm::vec3 visibility = (actual - ambient) / (full - ambient);
                const float rho = glm::length(glm::vec2{position.x, position.z});
                if (y == kExtent.height / 2 && x == (kExtent.width / 2) - 2) {
                    result.left = visibility;
                } else if (y == kExtent.height / 2 && x == (kExtent.width / 2) + 2) {
                    result.right = visibility;
                }
                if (x == kExtent.width / 2 && y == kExtent.height / 2) {
                    result.centre = visibility;
                } else if (rho > 0.6f * kRadius && rho < 0.85f * kRadius) {
                    result.ring = std::max(result.ring, max_component(visibility));
                } else if (rho > 1.15f * kRadius) {
                    result.outside = std::max(result.outside, max_component(1.0f - visibility));
                }
                result.worst_unchanged = std::max(result.worst_unchanged, max_component(glm::abs(visibility - 1.0f)));
            }
        }
        return result;
    };

    // The focused core is steep and bright: there, the GPU's interpolated positions and the CPU's pixel centres differ
    // by enough rounding to move values ~0.5%.
    constexpr float kFocusedTolerance = 1e-2f;
    {
        const glm::vec3 tint{0.5f, 0.8f, 0.9f};
        const auto result = run(SunOccluder{.centre = centre, .radius = kRadius, .transmittance = tint, .ior = 1.0f});
        if (!result) {
            return;
        }
        log::info("         IOR 1: worst GPU/CPU difference {:.2e}; centre visibility ({:.4f}, {:.4f}, {:.4f}), tint "
                  "expected; outside darkening {:.2e}",
                  result->worst_error, result->centre.r, result->centre.g, result->centre.b, result->outside);
        c.check(result->worst_error < 2e-3f, "IOR 1 occluder: lit pixels match sun_occlusion_reference()");
        c.check(glm::all(glm::lessThan(glm::abs(result->centre - tint), glm::vec3{1e-2f})),
                "IOR 1 occluder: the sun behind its centre is its tint (light passes straight)");
        c.check(result->outside < 1e-3f, "IOR 1 occluder: full sun outside its disc");
    }
    {
        // Clear glass of the surrounding medium's index, with soft edges: the light passes unchanged everywhere,
        // the rim included (direct and transmitted light blur alike).
        const auto result =
            run(SunOccluder{.centre = centre, .radius = kRadius, .ior = 1.0f, .softness = 0.25f});
        if (!result) {
            return;
        }
        log::info("         IOR 1, clear, soft: worst GPU/CPU difference {:.2e}; worst |visibility - 1| {:.2e}",
                  result->worst_error, result->worst_unchanged);
        c.check(result->worst_error < 2e-3f, "IOR 1 soft occluder: lit pixels match sun_occlusion_reference()");
        c.check(result->worst_unchanged < 1e-2f, "IOR 1 soft occluder: clear glass passes all the sun, rim included");
        // Beside the ball (the receiver's plane cuts it before the rim rings exit), with the widest softness.
        const SunOccluder beside{.centre = centre, .radius = kRadius, .ior = 1.0f, .softness = 1.0f};
        const FrameData data = make_frame_data(camera, 1.0f, sun, 0.0f, ShadowBounds{}, std::span{&beside, 1});
        const glm::vec3 receiver = centre - (0.1f * kRadius * l) + glm::vec3{1.01f * kRadius, 0.0f, 0.0f};
        const glm::vec3 visibility = sun_occlusion_reference(data, receiver, glm::vec3{0.0f, 1.0f, 0.0f}, l);
        log::info("         IOR 1, clear, beside the ball: visibility {:.4f}", visibility.g);
        c.check(std::abs(visibility.g - 1.0f) < 1e-2f, "IOR 1 soft occluder: clear glass passes all the sun beside it");
    }
    {
        // Beside a real glass ball the receiver's plane crosses each ring's exit: rings still inside the glass there
        // must move on continuously into their landings. Placing them unbent made the light jump at that plane, a
        // straight edge across the shadow beside the ball (seen on the floor next to the marble).
        const SunOccluder glass_ball{.centre = centre, .radius = kRadius, .ior = 1.5f};
        const FrameData data = make_frame_data(camera, 1.0f, sun, 0.0f, ShadowBounds{}, std::span{&glass_ball, 1});
        constexpr int kSteps = 400;
        float worst_jump = 0.0f;
        float previous = -1.0f;
        for (int i = 0; i <= kSteps; ++i) {
            // 0.8 R off the axis, from just outside the ball (0.65 R behind its centre) to 1.3 R behind it.
            const float behind = (0.65f + (0.65f * static_cast<float>(i) / kSteps)) * kRadius;
            const glm::vec3 receiver = centre - (behind * l) + glm::vec3{0.8f * kRadius, 0.0f, 0.0f};
            const float visibility = sun_occlusion_reference(data, receiver, glm::vec3{0.0f, 1.0f, 0.0f}, l).g;
            if (previous >= 0.0f) {
                worst_jump = std::max(worst_jump, std::abs(visibility - previous));
            }
            previous = visibility;
        }
        log::info("         IOR 1.5, beside the ball: largest change between receivers 1.6 mm apart {:.4f}", worst_jump);
        c.check(worst_jump < 0.02f, "IOR 1.5 occluder: the light beside the ball changes smoothly (no edge at the "
                                    "rings' exit planes)");
    }
    {
        const auto result = run(SunOccluder{.centre = centre, .radius = kRadius, .ior = 1.5f});
        if (!result) {
            return;
        }
        log::info("         IOR 1.5: worst GPU/CPU difference {:.2e}; centre visibility {:.4f}; ring brightest "
                  "{:.4f}; outside darkening {:.2e}",
                  result->worst_error, result->centre.g, result->ring, result->outside);
        c.check(result->worst_error < kFocusedTolerance,
                "IOR 1.5 occluder: lit pixels match sun_occlusion_reference()");
        c.check(result->centre.g > 2.0f, "IOR 1.5 occluder: the sphere focuses the sun into a bright core");
        // Rim rays, deviated most, land in a halo: the ring is shadowed but not black.
        c.check(result->ring < 1.0f && result->ring < result->centre.g / 3.0f,
                "IOR 1.5 occluder: a dimmer ring around the core (shadowed, lit only by the halo)");
        c.check(result->outside < 1e-3f, "IOR 1.5 occluder: no shadow outside its disc");
    }
    {
        // The face 0.8 R behind the centre cuts the ball: beside it, rings are still inside the glass at the face's
        // plane (sphere_landing()'s in-glass branch), so the GPU shader's branch is compared with the CPU's here.
        // Pixels inside the ball's cross-section (0.6 R) are skipped by both.
        const glm::vec3 near_face = glm::vec3{0.0f, -1.5f, 0.0f} + (0.8f * kRadius * l);
        const auto result = run(SunOccluder{.centre = near_face, .radius = kRadius, .ior = 1.5f});
        if (!result) {
            return;
        }
        log::info("         IOR 1.5, face cutting the ball: worst GPU/CPU difference {:.2e}", result->worst_error);
        c.check(result->worst_error < kFocusedTolerance,
                "IOR 1.5 occluder cutting the face: lit pixels beside the ball match sun_occlusion_reference()");
    }
    {
        // The pattern's disc covers the whole sphere, so its only edge is the -X side's.
        const TransmittancePattern pattern{.centre = centre, .radius = 1.1f * kRadius, .tint = {1.0f, 0.25f, 0.25f}};
        const auto result = run(SunOccluder{.centre = centre, .radius = kRadius, .ior = 1.5f}, &pattern);
        if (!result) {
            return;
        }
        const float right_ratio = result->right.g / result->right.r;
        const float left_ratio = result->left.g / result->left.r;
        log::info("         pattern: worst GPU/CPU difference {:.2e}; green / red of the visibility right of the axis "
                  "{:.3f}, left {:.3f}",
                  result->worst_error, right_ratio, left_ratio);
        // The map stores the tint in 8 bits: within ~1% of the focused light.
        c.check(result->worst_error < 2e-2f, "pattern: lit pixels match sun_occlusion_reference() with the pattern");
        // The model's limit on the axis, from either side (pixels lie too far out: the projected pattern's edge is
        // near the axis there, a real step).
        const SunOccluder occluder{.centre = centre, .radius = kRadius, .ior = 1.5f};
        const ShadowBounds bounds{.centre = glm::vec3{0.0f}, .radius = 2.5f};
        const FrameData data = make_frame_data(camera, 1.0f, sun, 0.0f, bounds, std::span{&occluder, 1});
        const glm::vec3 axis_point = centre - (kDistance * l);
        const glm::vec3 nudge{1e-4f * kRadius, 0.0f, 0.0f};
        const glm::vec3 from_right =
            sun_occlusion_reference(data, axis_point + nudge, glm::vec3{0.0f, 1.0f, 0.0f}, l, &pattern);
        const glm::vec3 from_left =
            sun_occlusion_reference(data, axis_point - nudge, glm::vec3{0.0f, 1.0f, 0.0f}, l, &pattern);
        log::info("         pattern: on the axis from the right, green / red {:.4f}; from the left {:.4f}",
                  from_right.g / from_right.r, from_left.g / from_left.r);
        c.check(std::abs((from_right.g / from_right.r) - (from_left.g / from_left.r)) < 1e-2f,
                "pattern: the tint is continuous across the axis (rings there mix all their directions)");
        c.check(right_ratio < left_ratio - 0.1f,
                "pattern: right of the axis gets more light through the tinted -X side (past the crossing)");
    }
    {
        // A vertical receiver (the harness far box's front face, normal +Z) with the tinted IOR 1 sphere squarely
        // between it and the sun: since A-066 the planar rings fade out there, so the centre pixel keeps the full
        // sun instead of the tint a floor would get -- the peg-side blob of G-037, locked out.
        const Camera vertical_camera{.position = {0.0f, 0.0f, 5.0f}};
        const glm::vec3 vertical_l{0.0f, 0.0f, 1.0f};
        const SunLight vertical_sun{.direction = vertical_l, .color = glm::vec3{3.0f}};
        const SunOccluder occluder{.centre = {0.0f, 0.0f, -1.5f + kDistance},
                                   .radius = kRadius,
                                   .transmittance = {0.5f, 0.8f, 0.9f},
                                   .ior = 1.0f};
        const FrameData data =
            make_frame_data(vertical_camera, 1.0f, vertical_sun, 0.0f, ShadowBounds{}, std::span{&occluder, 1});
        if (r.frame_data.write(std::as_bytes(std::span{&data, 1})) != VK_SUCCESS) {
            c.check(false, "frame data written");
            return;
        }
        const glm::mat4 hidden = glm::scale(glm::mat4{1.0f}, glm::vec3{0.0f}); // the near box: collapsed, not drawn
        const std::vector<glm::vec4> pixels =
            render_lit_box_pixels(gpu, c, r, kExtent, hidden, receiver_material, false);
        if (pixels.size() != std::size_t{kExtent.width} * kExtent.height) {
            c.check(false, "vertical receiver pixels read back");
            return;
        }
        const glm::vec3 position{0.0f, 0.0f, -1.5f};
        const glm::vec3 normal{0.0f, 0.0f, 1.0f};
        const glm::vec3 actual{pixels[pixels.size() / 2]};
        const FrameData unoccluded_vertical = make_frame_data(vertical_camera, 1.0f, vertical_sun, 0.0f);
        FrameData no_sun_vertical = unoccluded_vertical;
        no_sun_vertical.sun_color = glm::vec4{0.0f};
        const glm::vec3 ambient = lit_reference(no_sun_vertical, receiver_material, position, normal);
        const glm::vec3 full = lit_reference(unoccluded_vertical, receiver_material, position, normal);
        const glm::vec3 visibility = (actual - ambient) / (full - ambient);
        log::info("         vertical receiver: centre visibility ({:.4f}, {:.4f}, {:.4f}), full sun expected",
                  visibility.r, visibility.g, visibility.b);
        c.check(glm::all(glm::lessThan(glm::abs(visibility - 1.0f), glm::vec3{1e-2f})),
                "vertical receiver: no occluder dimming (the rings fade out, A-066)");
    }
}

// MotionHistory (scene_draws.hpp): the previous model is the current one on the first frame and after a reset, the
// last committed frame's after a move, and a frame that was never committed (not submitted) changes nothing.
void test_motion_history(Checker& c)
{
    log::info("Self test: motion history (previous models for TAA motion vectors)");
    Scene scene{4};
    const Entity a = scene.create(Transform{.position = {0.0f, 0.0f, 0.0f}});
    const Entity b = scene.create(Transform{.position = {5.0f, 0.0f, 0.0f}});
    scene.set_mesh_renderer(a, MeshRenderer{.dynamic = true});
    scene.set_mesh_renderer(b, MeshRenderer{});
    MotionHistory history;
    history.resize(scene.mesh_renderers().size());
    std::pmr::monotonic_buffer_resource arena;
    const auto frame = [&](glm::vec3 position, bool commit) {
        scene.begin_tick();
        scene.transform(a).position = position;
        std::pmr::vector<MeshDraw> draws{&arena};
        append_mesh_draws(scene, 1.0f, draws, &history);
        if (commit) {
            history.commit();
        }
        return draws;
    };
    const auto at = [](glm::vec3 position) { return glm::translate(glm::mat4{1.0f}, position); };
    const auto first = frame({1.0f, 0.0f, 0.0f}, true);
    c.check(first.size() == 2 && first[0].previous_model == first[0].model && first[0].dynamic && !first[1].dynamic &&
                first[0].renderer_index == 0 && first[1].renderer_index == 1,
            "the first frame's previous model is its current one, with each draw's renderer index and dynamic flag");
    const auto moved = frame({2.0f, 0.0f, 0.0f}, true);
    c.check(moved[0].previous_model == at({1.0f, 0.0f, 0.0f}) && moved[0].model == at({2.0f, 0.0f, 0.0f}) &&
                moved[1].previous_model == moved[1].model,
            "after a move the previous model is the last committed frame's");
    (void)frame({3.0f, 0.0f, 0.0f}, false); // never submitted
    const auto after_failed = frame({4.0f, 0.0f, 0.0f}, true);
    c.check(after_failed[0].previous_model == at({2.0f, 0.0f, 0.0f}),
            "an uncommitted frame leaves the previous models unchanged");
    history.reset();
    const auto after_reset = frame({9.0f, 0.0f, 0.0f}, true);
    c.check(after_reset[0].previous_model == after_reset[0].model, "after reset() the previous model is the current one");
    MotionHistory small;
    small.resize(1);
    std::pmr::vector<MeshDraw> draws{&arena};
    append_mesh_draws(scene, 1.0f, draws, &small);
    small.commit();
    draws.clear();
    scene.transform(b).position = {6.0f, 0.0f, 0.0f};
    scene.begin_tick();
    append_mesh_draws(scene, 1.0f, draws, &small);
    c.check(draws[1].previous_model == draws[1].model, "a renderer beyond the history's capacity gets no motion");
}

// FrameArena: memory is reused after reset(), and allocations beyond the buffer are counted. Scene mesh renderers:
// set_mesh_renderer() adds once per entity and replaces afterwards.
void test_frame_arena_and_scene(Checker& c)
{
    log::info("Self test: frame arena, scene mesh renderers");
    FrameArena arena{1024};
    void* first = arena.resource()->allocate(256, 16);
    arena.reset();
    void* again = arena.resource()->allocate(256, 16);
    c.check(first == again, "the arena reuses its buffer after reset()");
    {
        std::pmr::vector<std::byte> big{arena.resource()};
        big.resize(4096); // larger than the buffer: comes from the heap through the counting upstream
        c.check(arena.overflow_bytes() >= 4096, "allocations beyond the buffer are counted as overflow");
    }
    arena.reset(); // logs the overflow warning once
    c.check(arena.overflow_bytes() == 0, "reset() clears the overflow count");

    Scene scene;
    const Entity a = scene.create();
    const Entity b = scene.create();
    scene.set_mesh_renderer(b, MeshRenderer{.mesh = {.index_count = 3}});
    scene.set_mesh_renderer(b, MeshRenderer{.mesh = {.index_count = 6}});
    c.check(scene.mesh_renderers().size() == 1 && scene.mesh_renderer_entities()[0] == b &&
                scene.mesh_renderers()[0].mesh.index_count == 6 && a != b,
            "set_mesh_renderer adds a component once and then replaces it");
    scene.clear();
    const Entity recreated = scene.create();
    c.check(scene.size() == 1 && scene.mesh_renderers().empty() && recreated.index == 0,
            "clear() forgets every entity and renderer (course switching, PLAN 10.3d)");
}

// Where test_heap_tracking() stores its pointers so the allocations can't be omitted.
std::vector<int>* volatile g_escaped_vector = nullptr;
int* volatile g_escaped_storage = nullptr;

// The tracker must see allocations, or "zero allocations per frame" would be meaningless.
void test_heap_tracking(Checker& c)
{
    log::info("Self test: heap allocation tracking ({})", heap_tracking_enabled() ? "on" : "off in this build");
    if (!heap_tracking_enabled()) {
        return;
    }
    // The pointers are stored through volatiles, which makes the allocations observable: compilers may omit the
    // allocation of a new-expression whose memory never escapes (C++14, [expr.new]; GCC did here, HANDBOOK F-030).
    const std::uint64_t before = heap_allocation_count();
    {
        auto values = std::make_unique<std::vector<int>>(1000); // two allocations: the vector and its storage
        g_escaped_vector = values.get();
        g_escaped_storage = values->data();
        c.check(values->size() == 1000, "test allocation succeeded");
    }
    g_escaped_vector = nullptr;
    g_escaped_storage = nullptr;
    c.check(heap_allocation_count() - before >= 2, "operator new calls are counted");
}

} // namespace

bool run_render_self_test(const GpuContext& gpu)
{
    Checker checker;
    test_heap_tracking(checker);
    test_frame_arena_and_scene(checker);
    test_png(checker);
    test_gpu_memory(gpu, checker);
    test_upload(gpu, checker);
    test_pipelines(gpu, checker);
    test_tonemap(gpu, checker);
    test_box(checker);
    test_icosphere(checker);
    test_rounded_prism(checker);
    test_mesh_merge(checker);
    test_mesh_pool(gpu, checker);
    test_lit_meshes(gpu, checker);
    test_ambient_occlusion(gpu, checker);
    test_motion_vectors(gpu, checker);
    test_brdf(gpu, checker);
    test_clear_coat(gpu, checker);
    test_conductor(gpu, checker);
    test_scene_color_capture(gpu, checker);
    test_screen_reflection(gpu, checker);
    test_screen_reflection_environment(gpu, checker);
    test_reflective_capture(gpu, checker);
    test_reflection_probe_capture(gpu, checker);
    test_reflection_probe_sampling(gpu, checker);
    test_specular_mips(gpu, checker);
    test_shadows(gpu, checker);
    test_near_shadow(gpu, checker);
    test_sun_occluders(gpu, checker);
    test_camera(checker);
    test_temporal_jitter(checker);
    test_temporal_resolve(gpu, checker);
    test_temporal_resolve_motion(gpu, checker);
    test_motion_history(checker);
    test_fly_camera(checker);
    test_follow_camera(checker);
    test_sky(gpu, checker);
    test_environment_sampling(gpu, checker);
    test_environment(gpu, checker);
    test_ibl(gpu, checker);
    // All test resources are destroyed by now; the allocation count should be back to where it started.
    gpu.log_memory_usage();

    if (checker.failures() == 0) {
        log::info("Self test: all checks passed");
        return true;
    }
    log::error("Self test: {} check(s) failed", checker.failures());
    return false;
}

} // namespace kiln
