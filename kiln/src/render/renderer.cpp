#include "kiln/render/renderer.hpp"

#include "kiln/core/assert.hpp"
#include "kiln/core/log.hpp"
#include "kiln/core/profile.hpp"
#include "kiln/render/gpu_context.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <limits>
#include <span>
#include <utility>

namespace kiln {
namespace {

// Timestamps: frame start, after the scene pass, after the tonemap pass.
constexpr std::uint32_t kTimestampCount = 3;

struct Transition {
    VkImage image = VK_NULL_HANDLE;
    VkImageLayout from = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImageLayout to = VK_IMAGE_LAYOUT_UNDEFINED;
    VkPipelineStageFlags2 src_stage = VK_PIPELINE_STAGE_2_NONE;
    VkAccessFlags2 src_access = VK_ACCESS_2_NONE;
    VkPipelineStageFlags2 dst_stage = VK_PIPELINE_STAGE_2_NONE;
    VkAccessFlags2 dst_access = VK_ACCESS_2_NONE;
    VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT;
};

constexpr VkImageMemoryBarrier2 to_barrier(const Transition& t) noexcept
{
    return {
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
        .srcStageMask = t.src_stage,
        .srcAccessMask = t.src_access,
        .dstStageMask = t.dst_stage,
        .dstAccessMask = t.dst_access,
        .oldLayout = t.from,
        .newLayout = t.to,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = t.image,
        .subresourceRange = {.aspectMask = t.aspect, .levelCount = 1, .layerCount = 1},
    };
}

// Records all transitions in one barrier command.
template <std::size_t N>
void transition_images(VkCommandBuffer cmd, const std::array<Transition, N>& transitions) noexcept
{
    std::array<VkImageMemoryBarrier2, N> barriers{};
    std::ranges::transform(transitions, barriers.begin(), to_barrier);
    const VkDependencyInfo dependency{
        .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .imageMemoryBarrierCount = static_cast<std::uint32_t>(N),
        .pImageMemoryBarriers = barriers.data(),
    };
    vkCmdPipelineBarrier2(cmd, &dependency);
}

// Per-draw push constants of the lit pipeline; mirrors kiln/shaders/mesh_push.glsl (std430).
struct MeshPushConstants {
    glm::mat4 model;
    glm::vec4 color;
    VkDeviceAddress frame_data;
};
static_assert(sizeof(MeshPushConstants) == 88, "MeshPushConstants must match mesh_push.glsl");

} // namespace

std::expected<std::unique_ptr<Renderer>, std::string> Renderer::create(GpuContext& gpu, Window& window,
                                                                       const RendererDesc& desc)
{
    auto swapchain = Swapchain::create(gpu, window.pixel_size(), desc.present_mode);
    if (!swapchain) {
        return std::unexpected(std::move(swapchain.error()));
    }

    auto cache = PipelineCache::create(gpu, desc.pipeline_cache_path);
    if (!cache) {
        return std::unexpected(std::move(cache.error()));
    }

    std::unique_ptr<Renderer> renderer{new Renderer(gpu, window, std::move(*swapchain))};
    renderer->pipeline_cache_ = std::move(*cache);
    if (auto slots = renderer->create_frame_slots(); !slots) {
        return std::unexpected(std::move(slots.error()));
    }
    if (auto pipelines = renderer->create_pipelines(); !pipelines) {
        return std::unexpected(std::move(pipelines.error()));
    }
    if (auto targets = renderer->create_targets(); !targets) {
        return std::unexpected(std::move(targets.error()));
    }
    auto meshes = MeshPool::create(gpu, desc.mesh_pool);
    if (!meshes) {
        return std::unexpected(std::move(meshes.error()));
    }
    renderer->meshes_ = std::move(*meshes);
    if (auto semaphores = renderer->create_present_semaphores(); !semaphores) {
        return std::unexpected(std::move(semaphores.error()));
    }
    return renderer;
}

Renderer::Renderer(GpuContext& gpu, Window& window, Swapchain swapchain) noexcept
    : gpu_{gpu}, window_{window}, swapchain_{std::move(swapchain)},
      timestamp_period_ns_{static_cast<double>(gpu.timestamp_period())}
{
    const std::uint32_t bits = gpu.timestamp_valid_bits();
    timestamp_mask_ = bits >= 64 ? ~0ull : (bits == 0 ? 0ull : (1ull << bits) - 1ull);
}

Renderer::~Renderer()
{
    const VkDevice device = gpu_.device();
    vkDeviceWaitIdle(device);
    if (auto saved = pipeline_cache_.save(); !saved) {
        log::warn("Pipeline cache not saved: {}", saved.error());
    }
    destroy_present_semaphores();
    for (FrameSlot& slot : slots_) {
        vkDestroyQueryPool(device, slot.timestamps, nullptr);
        vkDestroySemaphore(device, slot.image_acquired, nullptr);
        vkDestroyFence(device, slot.in_flight, nullptr);
        vkDestroyCommandPool(device, slot.pool, nullptr);
    }
}

std::expected<void, std::string> Renderer::create_frame_slots()
{
    const VkDevice device = gpu_.device();
    for (FrameSlot& slot : slots_) {
        const VkCommandPoolCreateInfo pool_info{
            .sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
            .flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT,
            .queueFamilyIndex = gpu_.graphics_family(),
        };
        if (const VkResult r = vkCreateCommandPool(device, &pool_info, nullptr, &slot.pool); r != VK_SUCCESS) {
            return std::unexpected(vk_error("vkCreateCommandPool", r));
        }

        const VkCommandBufferAllocateInfo alloc_info{
            .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
            .commandPool = slot.pool,
            .level = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
            .commandBufferCount = 1,
        };
        if (const VkResult r = vkAllocateCommandBuffers(device, &alloc_info, &slot.cmd); r != VK_SUCCESS) {
            return std::unexpected(vk_error("vkAllocateCommandBuffers", r));
        }

        const VkFenceCreateInfo fence_info{.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO,
                                           .flags = VK_FENCE_CREATE_SIGNALED_BIT};
        if (const VkResult r = vkCreateFence(device, &fence_info, nullptr, &slot.in_flight); r != VK_SUCCESS) {
            return std::unexpected(vk_error("vkCreateFence", r));
        }

        const VkSemaphoreCreateInfo semaphore_info{.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        if (const VkResult r = vkCreateSemaphore(device, &semaphore_info, nullptr, &slot.image_acquired);
            r != VK_SUCCESS) {
            return std::unexpected(vk_error("vkCreateSemaphore", r));
        }

        auto frame_data = Buffer::create(gpu_, {.size = sizeof(FrameData),
                                                .usage = VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                                .memory = MemoryUsage::Dynamic,
                                                .debug_name = "frame data"});
        if (!frame_data) {
            return std::unexpected(std::move(frame_data.error()));
        }
        slot.frame_data = std::move(*frame_data);

        if (timestamp_mask_ != 0) {
            const VkQueryPoolCreateInfo query_info{
                .sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
                .queryType = VK_QUERY_TYPE_TIMESTAMP,
                .queryCount = kTimestampCount,
            };
            if (const VkResult r = vkCreateQueryPool(device, &query_info, nullptr, &slot.timestamps);
                r != VK_SUCCESS) {
                return std::unexpected(vk_error("vkCreateQueryPool", r));
            }
        }
    }
    return {};
}

std::expected<void, std::string> Renderer::create_pipelines()
{
    KILN_PROFILE_ZONE();
    auto vertex = ShaderModule::load(gpu_, "fullscreen.vert");
    if (!vertex) {
        return std::unexpected(std::move(vertex.error()));
    }
    auto fragment = ShaderModule::load(gpu_, "tonemap.frag");
    if (!fragment) {
        return std::unexpected(std::move(fragment.error()));
    }
    if (tonemap_inputs_.handle() == VK_NULL_HANDLE) {
        const VkDescriptorSetLayoutBinding hdr_binding{
            .binding = 0,
            .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
            .descriptorCount = 1,
            .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
        };
        auto inputs = DescriptorSetLayout::create_push(gpu_, std::span{&hdr_binding, 1}, "tonemap inputs");
        if (!inputs) {
            return std::unexpected(std::move(inputs.error()));
        }
        tonemap_inputs_ = std::move(*inputs);
    }
    const VkFormat format = swapchain_.format();
    const VkDescriptorSetLayout set_layout = tonemap_inputs_.handle();
    auto tonemap = GraphicsPipeline::create(gpu_, pipeline_cache_,
                                            {.vertex = vertex->handle(),
                                             .fragment = fragment->handle(),
                                             .cull_mode = VK_CULL_MODE_NONE,
                                             .color_formats = std::span{&format, 1},
                                             .push_constant_size = sizeof(float), // exposure
                                             .set_layouts = std::span{&set_layout, 1},
                                             .debug_name = "tonemap"});
    if (!tonemap) {
        return std::unexpected(std::move(tonemap.error()));
    }
    tonemap_ = std::move(*tonemap);
    tonemap_format_ = format;
    return create_sky_pipeline(*vertex);
}

std::expected<void, std::string> Renderer::create_sky_pipeline(const ShaderModule& vertex)
{
    if (sky_) {
        return {}; // renders into the HDR target, whose format never changes
    }
    auto fragment = ShaderModule::load(gpu_, "sky.frag");
    if (!fragment) {
        return std::unexpected(std::move(fragment.error()));
    }
    // Background: drawn first, covers every pixel and leaves depth at the cleared far value.
    auto sky = GraphicsPipeline::create(gpu_, pipeline_cache_,
                                        {.vertex = vertex.handle(),
                                         .fragment = fragment->handle(),
                                         .cull_mode = VK_CULL_MODE_NONE,
                                         .depth_format = kDepthFormat,
                                         .depth_test = false,
                                         .depth_write = false,
                                         .color_formats = std::span{&kHdrFormat, 1},
                                         .push_constant_size = sizeof(VkDeviceAddress), // frame data
                                         .debug_name = "sky"});
    if (!sky) {
        return std::unexpected(std::move(sky.error()));
    }
    sky_ = std::move(*sky);
    return create_lit_pipeline();
}

std::expected<void, std::string> Renderer::create_lit_pipeline()
{
    if (lit_) {
        return {}; // renders into the HDR and depth targets, whose formats never change
    }
    auto vertex = ShaderModule::load(gpu_, "mesh.vert");
    if (!vertex) {
        return std::unexpected(std::move(vertex.error()));
    }
    auto fragment = ShaderModule::load(gpu_, "lit.frag");
    if (!fragment) {
        return std::unexpected(std::move(fragment.error()));
    }
    // Defaults: reverse-Z depth test and write (GREATER), back faces culled, counter-clockwise front faces
    // (procgen winding; the projection's Y flip keeps it, see HANDBOOK A-035).
    auto lit = GraphicsPipeline::create(gpu_, pipeline_cache_,
                                        {.vertex = vertex->handle(),
                                         .fragment = fragment->handle(),
                                         .vertex_layout = kVertexLayout,
                                         .depth_format = kDepthFormat,
                                         .color_formats = std::span{&kHdrFormat, 1},
                                         .push_constant_size = sizeof(MeshPushConstants),
                                         .debug_name = "lit"});
    if (!lit) {
        return std::unexpected(std::move(lit.error()));
    }
    lit_ = std::move(*lit);
    return {};
}

std::expected<void, std::string> Renderer::create_targets()
{
    // Called at startup and from recreate_swapchain(), which has already released the old pair.
    const VkExtent2D extent = swapchain_.extent();
    auto hdr = Image::create(gpu_, {.format = kHdrFormat,
                                    .extent = extent,
                                    .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                                    .debug_name = "HDR color"});
    if (!hdr) {
        return std::unexpected(std::move(hdr.error()));
    }
    auto depth = Image::create(gpu_, {.format = kDepthFormat,
                                      .extent = extent,
                                      .usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
                                      .aspect = VK_IMAGE_ASPECT_DEPTH_BIT,
                                      .debug_name = "depth"});
    if (!depth) {
        return std::unexpected(std::move(depth.error()));
    }
    hdr_ = std::move(*hdr);
    depth_ = std::move(*depth);
    log::debug("Render targets: {}x{} HDR RGBA16F + D32", extent.width, extent.height);
    return {};
}

std::expected<void, std::string> Renderer::create_present_semaphores()
{
    // All or nothing: a partially filled list would hand null semaphores to submit/present.
    const VkSemaphoreCreateInfo info{.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    render_finished_.resize(swapchain_.image_count(), VK_NULL_HANDLE);
    for (VkSemaphore& semaphore : render_finished_) {
        if (const VkResult r = vkCreateSemaphore(gpu_.device(), &info, nullptr, &semaphore); r != VK_SUCCESS) {
            destroy_present_semaphores();
            return std::unexpected(vk_error("vkCreateSemaphore", r));
        }
    }
    return {};
}

void Renderer::destroy_present_semaphores() noexcept
{
    for (VkSemaphore semaphore : render_finished_) {
        vkDestroySemaphore(gpu_.device(), semaphore, nullptr);
    }
    render_finished_.clear();
}

bool Renderer::recreate_swapchain()
{
    KILN_PROFILE_ZONE();
    const Extent2D size = window_.pixel_size();
    if (size.width == 0 || size.height == 0) {
        return false; // minimized; try again later
    }

    // Pending until every resource is rebuilt: any failure below leaves it set, so the next frame retries.
    swapchain_dirty_ = true;

    // Resizes are rare: a full wait keeps this simple and guarantees no image or semaphore is in use.
    vkDeviceWaitIdle(gpu_.device());
    // The targets have the old size and are idle: free them before the swapchain, so its allocation can use
    // their memory. Until create_targets() succeeds the swapchain stays dirty and no frame is rendered.
    hdr_ = {};
    depth_ = {};
    if (auto rebuilt = swapchain_.recreate(size); !rebuilt) {
        log::error("{}", rebuilt.error());
        return false;
    }
    destroy_present_semaphores();
    if (auto semaphores = create_present_semaphores(); !semaphores) {
        log::error("{}", semaphores.error());
        return false;
    }
    if (swapchain_.format() != tonemap_format_) { // rare: the surface now offers a different sRGB format
        if (auto pipelines = create_pipelines(); !pipelines) {
            // Retrying wouldn't help (missing shader, out of memory): stop, so the game exits with an error (A-018).
            log::error("{}", pipelines.error());
            fail("Recreating pipelines for the new swapchain format", VK_ERROR_INITIALIZATION_FAILED);
            return false;
        }
    }
    if (auto targets = create_targets(); !targets) {
        log::error("{}", targets.error());
        return false;
    }
    swapchain_dirty_ = false;
    return true;
}

void Renderer::fail(std::string_view what, VkResult result) noexcept
{
    if (!failed_) {
        // Same text as vk_error(), without building a std::string (which could throw in this noexcept function).
        log::error("Renderer stopped: {} failed: {}", what, to_string(result));
    }
    failed_ = true;
}

void Renderer::read_timestamps(FrameSlot& slot) noexcept
{
    if (!slot.timestamps_written) {
        return;
    }
    // The slot's fence has signalled, so results are available without waiting.
    std::array<std::uint64_t, kTimestampCount> ticks{};
    const VkResult result =
        vkGetQueryPoolResults(gpu_.device(), slot.timestamps, 0, kTimestampCount, sizeof(ticks), ticks.data(),
                              sizeof(std::uint64_t), VK_QUERY_RESULT_64_BIT);
    if (result == VK_SUCCESS) {
        const auto seconds = [&](std::size_t from, std::size_t to) {
            const std::uint64_t elapsed =
                ((ticks[to] & timestamp_mask_) - (ticks[from] & timestamp_mask_)) & timestamp_mask_;
            return static_cast<double>(elapsed) * timestamp_period_ns_ * 1e-9;
        };
        last_gpu_times_ = GpuFrameTimes{.total = seconds(0, 2), .passes = {seconds(0, 1), seconds(1, 2)}};
    }
    slot.timestamps_written = false;
}

void Renderer::write_timestamp(VkCommandBuffer cmd, std::uint32_t query) noexcept
{
    const VkQueryPool pool = slots_[slot_index_].timestamps;
    if (pool != VK_NULL_HANDLE) {
        vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, pool, query);
    }
}

std::optional<Frame> Renderer::begin_frame()
{
    KILN_PROFILE_ZONE();
    const Extent2D window_size = window_.pixel_size();
    if (failed_ || window_.minimized() || window_size.width == 0 || window_size.height == 0) {
        return std::nullopt;
    }
    const VkExtent2D extent = swapchain_.extent();
    const bool size_changed = window_size.width != extent.width || window_size.height != extent.height;
    if ((swapchain_dirty_ || size_changed) && !recreate_swapchain()) {
        return std::nullopt;
    }

    FrameSlot& slot = slots_[slot_index_];
    const VkDevice device = gpu_.device();
    {
        KILN_PROFILE_ZONE_N("Wait for frame slot");
        const VkResult waited =
            vkWaitForFences(device, 1, &slot.in_flight, VK_TRUE, std::numeric_limits<std::uint64_t>::max());
        if (waited != VK_SUCCESS) {
            fail("vkWaitForFences", waited);
            return std::nullopt;
        }
    }
    read_timestamps(slot);

    std::uint32_t image_index = 0;
    const VkResult acquired = vkAcquireNextImageKHR(device, swapchain_.handle(),
                                                    std::numeric_limits<std::uint64_t>::max(), slot.image_acquired,
                                                    VK_NULL_HANDLE, &image_index);
    if (acquired == VK_ERROR_OUT_OF_DATE_KHR) {
        swapchain_dirty_ = true;
        return std::nullopt;
    }
    if (acquired != VK_SUCCESS && acquired != VK_SUBOPTIMAL_KHR) {
        fail("vkAcquireNextImageKHR", acquired);
        return std::nullopt;
    }
    if (acquired == VK_SUBOPTIMAL_KHR) {
        swapchain_dirty_ = true; // still usable this frame; rebuild next frame
    }

    // Only reset the fence once work is guaranteed to be submitted for this slot.
    vkResetFences(device, 1, &slot.in_flight);
    vkResetCommandPool(device, slot.pool, 0);

    const VkCommandBufferBeginInfo begin_info{
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT,
    };
    vkBeginCommandBuffer(slot.cmd, &begin_info);

    if (slot.timestamps != VK_NULL_HANDLE) {
        vkCmdResetQueryPool(slot.cmd, slot.timestamps, 0, kTimestampCount);
        write_timestamp(slot.cmd, 0);
        slot.timestamps_written = true;
    }

    // The HDR and depth targets are shared by all frames in flight. These barriers wait for the previous frame's
    // use of them on the queue (scene writes, tonemap reads), then discard the old contents (UNDEFINED).
    transition_images(slot.cmd, std::array{
        Transition{.image = hdr_.handle(),
                   .from = VK_IMAGE_LAYOUT_UNDEFINED,
                   .to = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                   .src_stage = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT |
                                VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                   .src_access = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                   .dst_stage = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                   .dst_access = VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT},
        Transition{.image = depth_.handle(),
                   .from = VK_IMAGE_LAYOUT_UNDEFINED,
                   .to = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                   .src_stage = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
                                VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                   .src_access = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                   .dst_stage = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
                                VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                   .dst_access = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                                 VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                   .aspect = VK_IMAGE_ASPECT_DEPTH_BIT},
    });

    scene_recorded_ = false;
    frame_data_written_ = false;
    return Frame{.cmd = slot.cmd,
                 .extent = swapchain_.extent(),
                 .image_index = image_index,
                 .frame_data = slot.frame_data.device_address()};
}

void Renderer::begin_scene(const Frame& frame, const glm::vec4& clear_color) noexcept
{
    KILN_ASSERT(!in_scene_ && !scene_recorded_, "begin_scene called twice in one frame");
    const VkRenderingAttachmentInfo color{
        .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
        .imageView = hdr_.view(),
        .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
        .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
        .clearValue = {.color = {.float32 = {clear_color.r, clear_color.g, clear_color.b, clear_color.a}}},
    };
    const VkRenderingAttachmentInfo depth{
        .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
        .imageView = depth_.view(),
        .imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
        .loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR,
        .storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE, // depth isn't read after the scene pass
        .clearValue = {.depthStencil = {.depth = 0.0f}}, // reverse-Z: 0 is the far plane
    };
    const VkRenderingInfo rendering{
        .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
        .renderArea = {.extent = frame.extent},
        .layerCount = 1,
        .colorAttachmentCount = 1,
        .pColorAttachments = &color,
        .pDepthAttachment = &depth,
    };
    vkCmdBeginRendering(frame.cmd, &rendering);
    const VkViewport viewport{.width = static_cast<float>(frame.extent.width),
                              .height = static_cast<float>(frame.extent.height),
                              .maxDepth = 1.0f};
    const VkRect2D scissor{.extent = frame.extent};
    vkCmdSetViewport(frame.cmd, 0, 1, &viewport);
    vkCmdSetScissor(frame.cmd, 0, 1, &scissor);
    in_scene_ = true;
}

void Renderer::end_scene(const Frame& frame) noexcept
{
    KILN_ASSERT(in_scene_, "end_scene without begin_scene");
    vkCmdEndRendering(frame.cmd);
    write_timestamp(frame.cmd, 1);
    in_scene_ = false;
    scene_recorded_ = true;
}

void Renderer::set_frame_data([[maybe_unused]] const Frame& frame, const FrameData& data) noexcept
{
    FrameSlot& slot = slots_[slot_index_];
    KILN_ASSERT(frame.cmd == slot.cmd, "set_frame_data with a frame that isn't the current one");
    // begin_frame() waited for this slot's fence, so the GPU no longer reads the buffer; the submit in
    // end_frame() makes the host write visible to the GPU.
    if (const VkResult r = slot.frame_data.write(std::as_bytes(std::span{&data, 1})); r != VK_SUCCESS) {
        fail("frame data write", r);
        return;
    }
    frame_data_written_ = true;
}

void Renderer::draw_sky(const Frame& frame) noexcept
{
    KILN_ASSERT(in_scene_, "draw_sky outside begin_scene/end_scene");
    KILN_ASSERT(frame_data_written_ || failed_, "draw_sky before set_frame_data");
    if (!frame_data_written_) {
        return; // the write failed: the renderer has stopped, and the shader would read stale data
    }
    vkCmdBindPipeline(frame.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, sky_.handle());
    vkCmdPushConstants(frame.cmd, sky_.layout(), VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                       sizeof(VkDeviceAddress), &frame.frame_data);
    vkCmdDraw(frame.cmd, 3, 1, 0, 0);
}

void Renderer::draw_meshes(const Frame& frame, std::span<const MeshDraw> draws) noexcept
{
    KILN_ASSERT(in_scene_, "draw_meshes outside begin_scene/end_scene");
    KILN_ASSERT(frame_data_written_ || failed_, "draw_meshes before set_frame_data");
    if (draws.empty() || !frame_data_written_) {
        return;
    }
    vkCmdBindPipeline(frame.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, lit_.handle());
    meshes_.bind(frame.cmd);
    for (const MeshDraw& draw : draws) {
        const MeshPushConstants push{.model = draw.model, .color = draw.color, .frame_data = frame.frame_data};
        vkCmdPushConstants(frame.cmd, lit_.layout(), VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                           sizeof(push), &push);
        vkCmdDrawIndexed(frame.cmd, draw.mesh.index_count, 1, draw.mesh.first_index, draw.mesh.vertex_offset, 0);
    }
}

void Renderer::record_tonemap(const Frame& frame) noexcept
{
    const VkImage image = swapchain_.images()[frame.image_index];
    // HDR: scene writes → fragment shader reads. Swapchain image: the acquire semaphore is waited on at
    // COLOR_ATTACHMENT_OUTPUT, so its layout change chains after it.
    transition_images(frame.cmd, std::array{
        Transition{.image = hdr_.handle(),
                   .from = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                   .to = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                   .src_stage = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                   .src_access = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                   .dst_stage = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                   .dst_access = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT},
        Transition{.image = image,
                   .from = VK_IMAGE_LAYOUT_UNDEFINED,
                   .to = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                   .src_stage = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                   .src_access = VK_ACCESS_2_NONE,
                   .dst_stage = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                   .dst_access = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT},
    });

    const VkRenderingAttachmentInfo attachment{
        .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
        .imageView = swapchain_.image_views()[frame.image_index],
        .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        .loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, // the fullscreen triangle covers every pixel
        .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
    };
    const VkRenderingInfo rendering{
        .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
        .renderArea = {.extent = frame.extent},
        .layerCount = 1,
        .colorAttachmentCount = 1,
        .pColorAttachments = &attachment,
    };
    vkCmdBeginRendering(frame.cmd, &rendering);
    const VkViewport viewport{.width = static_cast<float>(frame.extent.width),
                              .height = static_cast<float>(frame.extent.height),
                              .maxDepth = 1.0f};
    const VkRect2D scissor{.extent = frame.extent};
    vkCmdSetViewport(frame.cmd, 0, 1, &viewport);
    vkCmdSetScissor(frame.cmd, 0, 1, &scissor);
    vkCmdBindPipeline(frame.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, tonemap_.handle());

    const VkDescriptorImageInfo hdr_info{.imageView = hdr_.view(),
                                         .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    const VkWriteDescriptorSet write{
        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
        .dstBinding = 0,
        .descriptorCount = 1,
        .descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE,
        .pImageInfo = &hdr_info,
    };
    vkCmdPushDescriptorSetKHR(frame.cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, tonemap_.layout(), 0, 1, &write);
    vkCmdPushConstants(frame.cmd, tonemap_.layout(), VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                       sizeof(exposure_), &exposure_);
    vkCmdDraw(frame.cmd, 3, 1, 0, 0);
    vkCmdEndRendering(frame.cmd);
    write_timestamp(frame.cmd, 2);
}

void Renderer::end_frame(const Frame& frame)
{
    KILN_PROFILE_ZONE();
    FrameSlot& slot = slots_[slot_index_];

    KILN_ASSERT(scene_recorded_ && !in_scene_, "end_frame needs a complete begin_scene/end_scene pass");
    record_tonemap(frame);
    transition_images(frame.cmd, std::array{
        Transition{.image = swapchain_.images()[frame.image_index],
                   .from = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                   .to = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                   .src_stage = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                   .src_access = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                   .dst_stage = VK_PIPELINE_STAGE_2_NONE,
                   .dst_access = VK_ACCESS_2_NONE},
    });
    vkEndCommandBuffer(frame.cmd);

    const VkSemaphore render_finished = render_finished_[frame.image_index];
    const VkSemaphoreSubmitInfo wait_info{
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
        .semaphore = slot.image_acquired,
        .stageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
    };
    const VkSemaphoreSubmitInfo signal_info{
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
        .semaphore = render_finished,
        .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
    };
    const VkCommandBufferSubmitInfo cmd_info{
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO,
        .commandBuffer = frame.cmd,
    };
    const VkSubmitInfo2 submit{
        .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
        .waitSemaphoreInfoCount = 1,
        .pWaitSemaphoreInfos = &wait_info,
        .commandBufferInfoCount = 1,
        .pCommandBufferInfos = &cmd_info,
        .signalSemaphoreInfoCount = 1,
        .pSignalSemaphoreInfos = &signal_info,
    };
    if (const VkResult r = vkQueueSubmit2(gpu_.graphics_queue(), 1, &submit, slot.in_flight); r != VK_SUCCESS) {
        // Nothing will signal render_finished or the slot fence: presenting or reusing the slot would hang or
        // misuse the semaphores. Submit only fails on device loss or out-of-memory, so stop rendering.
        fail("vkQueueSubmit2", r);
        return;
    }

    const VkSwapchainKHR swapchain = swapchain_.handle();
    const VkPresentInfoKHR present{
        .sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
        .waitSemaphoreCount = 1,
        .pWaitSemaphores = &render_finished,
        .swapchainCount = 1,
        .pSwapchains = &swapchain,
        .pImageIndices = &frame.image_index,
    };
    const VkResult presented = vkQueuePresentKHR(gpu_.present_queue(), &present);
    if (presented == VK_ERROR_OUT_OF_DATE_KHR || presented == VK_SUBOPTIMAL_KHR) {
        swapchain_dirty_ = true;
    } else if (presented != VK_SUCCESS) {
        fail("vkQueuePresentKHR", presented);
    }

    slot_index_ = (slot_index_ + 1) % kFramesInFlight;
}

} // namespace kiln
