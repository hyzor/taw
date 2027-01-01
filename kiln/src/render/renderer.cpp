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

// Timestamps: frame start, after the shadow pass, after the probe capture, after the ambient occlusion, after
// the scene (opaque) pass, after the transparent pass, after the temporal resolve, after the particles, after the
// tonemap pass, after the overlays.
constexpr std::uint32_t kTimestampCount = 10;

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
    renderer->taa_samples_ = std::clamp(desc.taa_samples, 1u, kMaxTemporalSamples);
    if (auto slots = renderer->create_frame_slots(); !slots) {
        return std::unexpected(std::move(slots.error()));
    }
    if (auto pipelines = renderer->create_pipelines(); !pipelines) {
        return std::unexpected(std::move(pipelines.error()));
    }
    if (renderer->taa_samples_ > 1) {
        auto temporal = TemporalResolve::create(gpu, renderer->pipeline_cache_, kHdrFormat);
        if (!temporal) {
            return std::unexpected(std::move(temporal.error()));
        }
        renderer->temporal_ = std::move(*temporal);
        auto motion = MotionVectorPipelines::create(gpu, renderer->pipeline_cache_, kDepthFormat);
        if (!motion) {
            return std::unexpected(std::move(motion.error()));
        }
        renderer->motion_ = std::move(*motion);
        log::info("Temporal anti-aliasing: {} samples", renderer->taa_samples_);
    } else {
        log::info("Temporal anti-aliasing: off");
    }
    auto scene_samplers = SceneSamplers::create(gpu);
    if (!scene_samplers) {
        return std::unexpected(std::move(scene_samplers.error()));
    }
    renderer->scene_samplers_ = std::move(*scene_samplers);
    auto occlusion = AmbientOcclusion::create(gpu, renderer->pipeline_cache_, kDepthFormat);
    if (!occlusion) {
        return std::unexpected(std::move(occlusion.error()));
    }
    renderer->occlusion_ = std::move(*occlusion);
    if (auto targets = renderer->create_targets(); !targets) {
        return std::unexpected(std::move(targets.error()));
    }
    auto meshes = MeshPool::create(gpu, desc.mesh_pool);
    if (!meshes) {
        return std::unexpected(std::move(meshes.error()));
    }
    renderer->meshes_ = std::move(*meshes);
    auto environment = Environment::create(gpu, renderer->pipeline_cache_, desc.environment);
    if (!environment) {
        return std::unexpected(std::move(environment.error()));
    }
    renderer->environment_ = std::move(*environment);
    auto shadow_map = ShadowMap::create(gpu, renderer->pipeline_cache_, desc.shadow_map);
    if (!shadow_map) {
        return std::unexpected(std::move(shadow_map.error()));
    }
    renderer->shadow_map_ = std::move(*shadow_map);
    auto reflection_probe = ReflectionProbe::create(gpu, desc.reflection_probe);
    if (!reflection_probe) {
        return std::unexpected(std::move(reflection_probe.error()));
    }
    renderer->reflection_probe_ = std::move(*reflection_probe);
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
    drop_held_images();
    vkDeviceWaitIdle(device);
    // The cache save is best-effort persistence: contain its failures (including allocation failure in
    // PipelineCache::save) so cleanup below still runs and nothing throws out of this destructor.
    try {
        if (auto saved = pipeline_cache_.save(); !saved) {
            log::warn("Pipeline cache not saved: {}", saved.error());
        }
    } catch (...) {
        log::warn("Pipeline cache not saved: out of memory");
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
        auto particles = Buffer::create(gpu_, {.size = VkDeviceSize{kMaxParticleSprites} * sizeof(ParticleSprite),
                                               .usage = VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                               .memory = MemoryUsage::Dynamic,
                                               .debug_name = "particles"});
        if (!particles) {
            return std::unexpected(std::move(particles.error()));
        }
        slot.particles = std::move(*particles);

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
    return create_sky_pipeline();
}

std::expected<void, std::string> Renderer::create_sky_pipeline()
{
    if (sky_.pipeline) {
        return {}; // renders into the HDR target, whose format never changes
    }
    auto sky = kiln::create_sky_pipeline(gpu_, pipeline_cache_, kHdrFormat, kDepthFormat, "sky");
    if (!sky) {
        return std::unexpected(std::move(sky.error()));
    }
    sky_ = std::move(*sky);
    return create_lit_pipeline();
}

std::expected<void, std::string> Renderer::create_lit_pipeline()
{
    if (!lit_.materials.empty()) {
        return {}; // renders into the HDR and depth targets, whose formats never change
    }
    auto lit = create_lit_pipelines(gpu_, pipeline_cache_, kHdrFormat, kDepthFormat, "lit");
    if (!lit) {
        return std::unexpected(std::move(lit.error()));
    }
    lit_ = std::move(*lit);
    auto particles = create_particle_pipeline(gpu_, pipeline_cache_, kHdrFormat, kDepthFormat, "particles");
    if (!particles) {
        return std::unexpected(std::move(particles.error()));
    }
    particles_ = std::move(*particles);
    return {};
}

std::expected<void, std::string> Renderer::create_targets()
{
    // Called at startup and from recreate_swapchain(), which has already released the old ones.
    const VkExtent2D extent = swapchain_.extent();
    auto hdr = Image::create(gpu_, {.format = kHdrFormat,
                                    .extent = extent,
                                    .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                                             kSceneColorTargetUsage |
                                             VK_IMAGE_USAGE_TRANSFER_DST_BIT, // record_particle_pass()
                                    .debug_name = "HDR color"});
    if (!hdr) {
        return std::unexpected(std::move(hdr.error()));
    }
    auto depth = Image::create(gpu_, {.format = kDepthFormat,
                                      .extent = extent,
                                      .usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | kSceneDepthTargetUsage |
                                               kTemporalDepthUsage | kAmbientOcclusionDepthUsage,
                                      .aspect = VK_IMAGE_ASPECT_DEPTH_BIT,
                                      .debug_name = "depth"});
    if (!depth) {
        return std::unexpected(std::move(depth.error()));
    }
    auto scene_color = Image::create(gpu_, {.format = kHdrFormat,
                                            .extent = extent,
                                            .usage = kSceneColorCopyUsage,
                                            .debug_name = "scene color copy"});
    if (!scene_color) {
        return std::unexpected(std::move(scene_color.error()));
    }
    auto scene_depth = Image::create(gpu_, {.format = kDepthFormat,
                                            .extent = extent,
                                            .usage = kSceneDepthCopyUsage,
                                            .aspect = VK_IMAGE_ASPECT_DEPTH_BIT,
                                            .debug_name = "scene depth copy"});
    if (!scene_depth) {
        return std::unexpected(std::move(scene_depth.error()));
    }
    auto occlusion_images = AmbientOcclusionImages::create(gpu_, extent);
    if (!occlusion_images) {
        return std::unexpected(std::move(occlusion_images.error()));
    }
    std::array<Image, 2> history;
    std::array<Image, 2> motion;
    if (taa_samples_ > 1) {
        for (std::size_t i = 0; i < history.size(); ++i) {
            auto image = Image::create(gpu_, {.format = kHdrFormat,
                                              .extent = extent,
                                              .usage = kTemporalHistoryUsage,
                                              .debug_name = i == 0 ? "TAA history 0" : "TAA history 1"});
            if (!image) {
                return std::unexpected(std::move(image.error()));
            }
            history[i] = std::move(*image);
            auto motion_image = Image::create(gpu_, {.format = kMotionVectorFormat,
                                                     .extent = extent,
                                                     .usage = kMotionVectorUsage,
                                                     .debug_name = i == 0 ? "TAA motion 0" : "TAA motion 1"});
            if (!motion_image) {
                return std::unexpected(std::move(motion_image.error()));
            }
            motion[i] = std::move(*motion_image);
        }
    }
    hdr_ = std::move(*hdr);
    depth_ = std::move(*depth);
    scene_color_ = std::move(*scene_color);
    scene_depth_ = std::move(*scene_depth);
    occlusion_images_ = std::move(*occlusion_images);
    history_ = std::move(history);
    motion_images_ = std::move(motion);
    // New images hold nothing: the first resolve writes one without reading the other.
    history_write_ = 0;
    history_valid_ = false;
    previous_motion_drawn_ = false;
    log::debug("Render targets: {}x{} HDR RGBA16F + D32 + scene color and depth copies", extent.width, extent.height);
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
    drop_held_images();
    if (failed_) {
        return false; // a held image's semaphore is still signalled: acquiring on it again would be invalid
    }
    vkDeviceWaitIdle(gpu_.device());
    // The targets have the old size and are idle: free them before the swapchain, so its allocation can use
    // their memory. Until create_targets() succeeds the swapchain stays dirty and no frame is rendered.
    hdr_ = {};
    depth_ = {};
    scene_color_ = {};
    scene_depth_ = {};
    occlusion_images_ = {};
    history_ = {};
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

void Renderer::drop_held_images() noexcept
{
    for (FrameSlot& slot : slots_) {
        if (!slot.image_held) {
            continue;
        }
        const VkSemaphoreSubmitInfo wait_info{
            .sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO,
            .semaphore = slot.image_acquired,
            .stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT,
        };
        const VkSubmitInfo2 submit{
            .sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
            .waitSemaphoreInfoCount = 1,
            .pWaitSemaphoreInfos = &wait_info,
        };
        // Only fails on device loss or out-of-memory, which end rendering anyway; the image itself goes back when the
        // swapchain is rebuilt or destroyed.
        if (const VkResult r = vkQueueSubmit2(gpu_.graphics_queue(), 1, &submit, VK_NULL_HANDLE); r != VK_SUCCESS) {
            // The image stays held (its semaphore still signalled), so a rebuild stops on failed_ and nothing
            // acquires on it again; at destruction only the device-idle wait and the semaphore's destroy remain.
            fail("vkQueueSubmit2 (dropping an early-acquired image)", r);
            continue;
        }
        slot.image_held = false;
    }
}

bool Renderer::frame_ready() noexcept
{
    if (swapchain_.present_mode() != PresentMode::Fifo || failed_ || swapchain_dirty_ || window_.minimized()) {
        return true;
    }
    const Extent2D window_size = window_.pixel_size();
    const VkExtent2D extent = swapchain_.extent();
    if (window_size.width != extent.width || window_size.height != extent.height) {
        return true; // begin_frame() rebuilds first (or skips a zero-sized window)
    }
    FrameSlot& slot = slots_[slot_index_];
    if (slot.image_held) {
        return true;
    }
    const VkDevice device = gpu_.device();
    // The fence first: once it has signalled, the slot's last submit (the one that waited on image_acquired) is done,
    // so the semaphore can be handed to a new acquire.
    const VkResult fence = vkGetFenceStatus(device, slot.in_flight);
    if (fence == VK_NOT_READY) {
        return false;
    }
    if (fence != VK_SUCCESS) {
        return true; // device lost: begin_frame()'s wait reports it
    }
    std::uint32_t image_index = 0;
    const VkResult acquired =
        vkAcquireNextImageKHR(device, swapchain_.handle(), 0, slot.image_acquired, VK_NULL_HANDLE, &image_index);
    if (acquired == VK_NOT_READY || acquired == VK_TIMEOUT) {
        return false;
    }
    if (acquired == VK_SUCCESS || acquired == VK_SUBOPTIMAL_KHR) {
        slot.image_held = true;
        slot.held_suboptimal = acquired == VK_SUBOPTIMAL_KHR;
        slot.held_image = image_index;
        return true;
    }
    if (acquired == VK_ERROR_OUT_OF_DATE_KHR) {
        swapchain_dirty_ = true; // nothing was acquired; begin_frame() rebuilds
        return true;
    }
    // Any other result is fatal, as in begin_frame() (A-018): failing here keeps a later retry from hiding it.
    fail("vkAcquireNextImageKHR", acquired);
    return true; // begin_frame() sees failed() and draws nothing
}

void Renderer::wait_idle() noexcept
{
    if (const VkResult r = vkDeviceWaitIdle(gpu_.device()); r != VK_SUCCESS) {
        fail("vkDeviceWaitIdle", r);
    }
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
        last_gpu_times_ = GpuFrameTimes{.total = seconds(0, 9),
                                        .passes = {seconds(0, 1), seconds(1, 2), seconds(2, 3), seconds(3, 4),
                                                   seconds(4, 5), seconds(6, 7), seconds(5, 6) + seconds(7, 8),
                                                   seconds(8, 9)},
                                        .tag = slot.tag};
    }
    slot.timestamps_written = false;
}

void Renderer::read_capture(FrameSlot& slot)
{
    if (!slot.capture) {
        return;
    }
    // The slot's fence has signalled: the copy is complete (end_frame()'s host barrier made it available).
    capture_work_ = true; // the pixel copy below allocates
    Buffer buffer = std::move(slot.capture); // freed at the end of this function, whatever happens
    if (const VkResult r = buffer.invalidate(); r != VK_SUCCESS) {
        log::warn("Screenshot: reading the capture failed: {}", to_string(r));
        return;
    }
    const std::span<const std::byte> mapped = buffer.mapped();
    capture_ = CapturedImage{.width = slot.capture_extent.width,
                             .height = slot.capture_extent.height,
                             .bgra = slot.capture_bgra,
                             .tag = slot.tag,
                             .pixels = {mapped.begin(), mapped.end()}};
}

bool Renderer::request_capture(CaptureStage stage) noexcept
{
    if (!swapchain_.readable()) {
        return false;
    }
    capture_requested_ = true;
    capture_stage_ = stage;
    return true;
}

bool Renderer::create_capture_buffer(const Frame& frame, FrameSlot& slot)
{
    if (!std::exchange(capture_requested_, false) || !swapchain_.readable()) {
        return false;
    }
    capture_work_ = true; // creating the readback buffer allocates
    const VkDeviceSize size = VkDeviceSize{frame.extent.width} * frame.extent.height * 4;
    auto buffer = Buffer::create(gpu_, {.size = size,
                                        .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                        .memory = MemoryUsage::Readback,
                                        .debug_name = "screenshot readback"});
    if (!buffer) {
        log::warn("Screenshot: {}", buffer.error());
        return false;
    }
    slot.capture = std::move(*buffer);
    slot.capture_extent = frame.extent;
    slot.capture_bgra = swapchain_.format() == VK_FORMAT_B8G8R8A8_SRGB;
    return true;
}

void Renderer::record_capture(const Frame& frame, const FrameSlot& slot, CaptureStage stage) noexcept
{
    const VkImage image = swapchain_.images()[frame.image_index];
    transition_images(frame.cmd, std::array{
        Transition{.image = image,
                   .from = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                   .to = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                   .src_stage = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                   .src_access = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                   .dst_stage = VK_PIPELINE_STAGE_2_COPY_BIT,
                   .dst_access = VK_ACCESS_2_TRANSFER_READ_BIT},
    });
    const VkBufferImageCopy region{
        .imageSubresource = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .layerCount = 1},
        .imageExtent = {.width = frame.extent.width, .height = frame.extent.height, .depth = 1},
    };
    vkCmdCopyImageToBuffer(frame.cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, slot.capture.handle(), 1, &region);
    // The image goes on to the overlays or to presentation; the copy's writes are made visible to the host for
    // read_capture().
    const bool overlays_next = stage == CaptureStage::BeforeOverlays;
    const VkImageMemoryBarrier2 onwards = to_barrier(Transition{
        .image = image,
        .from = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
        .to = overlays_next ? VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
        .src_stage = VK_PIPELINE_STAGE_2_COPY_BIT,
        .src_access = VK_ACCESS_2_NONE,
        .dst_stage = overlays_next ? VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT : VK_PIPELINE_STAGE_2_NONE,
        .dst_access = overlays_next ? VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT
                                    : VK_ACCESS_2_NONE});
    const VkMemoryBarrier2 to_host{
        .sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
        .srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
        .srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
        .dstStageMask = VK_PIPELINE_STAGE_2_HOST_BIT,
        .dstAccessMask = VK_ACCESS_2_HOST_READ_BIT,
    };
    const VkDependencyInfo dependency{
        .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .memoryBarrierCount = 1,
        .pMemoryBarriers = &to_host,
        .imageMemoryBarrierCount = 1,
        .pImageMemoryBarriers = &onwards,
    };
    vkCmdPipelineBarrier2(frame.cmd, &dependency);
}

void Renderer::write_timestamp(VkCommandBuffer cmd, std::uint32_t query) noexcept
{
    const VkQueryPool pool = slots_[slot_index_].timestamps;
    if (pool != VK_NULL_HANDLE) {
        vkCmdWriteTimestamp2(cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, pool, query);
    }
}

std::optional<Frame> Renderer::begin_frame(std::uint64_t tag)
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
    read_capture(slot);

    std::uint32_t image_index = 0;
    VkResult acquired = VK_SUCCESS;
    if (slot.image_held) { // frame_ready() acquired it without blocking
        slot.image_held = false;
        image_index = slot.held_image;
        acquired = slot.held_suboptimal ? VK_SUBOPTIMAL_KHR : VK_SUCCESS;
    } else {
        acquired = vkAcquireNextImageKHR(device, swapchain_.handle(), std::numeric_limits<std::uint64_t>::max(),
                                         slot.image_acquired, VK_NULL_HANDLE, &image_index);
    }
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

    slot.tag = tag;
    if (slot.timestamps != VK_NULL_HANDLE) {
        vkCmdResetQueryPool(slot.cmd, slot.timestamps, 0, kTimestampCount);
        write_timestamp(slot.cmd, 0);
        slot.timestamps_written = true;
    }

    // The HDR and depth targets are shared by all frames in flight. These barriers wait for the previous frame's
    // use of them on the queue (scene writes, tonemap reads, transparent materials sampling depth), then discard the
    // old contents (UNDEFINED). The scene color copy waits for its previous readers in record_scene_color_capture().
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
                                VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                   .src_access = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                   .dst_stage = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
                                VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                   .dst_access = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                                 VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                   .aspect = VK_IMAGE_ASPECT_DEPTH_BIT},
    });

    scene_recorded_ = false;
    scene_pass_ = MaterialPass::Opaque;
    shadows_recorded_ = false;
    probe_recorded_ = false;
    occlusion_recorded_ = false;
    frame_data_written_ = false;
    motion_drawn_ = false;
    motion_recorded_ = false;
    particle_count_ = 0;
    return Frame{.cmd = slot.cmd,
                 .extent = swapchain_.extent(),
                 .image_index = image_index,
                 .frame_data = slot.frame_data.device_address()};
}

void Renderer::draw_shadows(const Frame& frame, std::span<const MeshDraw> draws) noexcept
{
    KILN_ASSERT(!in_scene_ && !scene_recorded_ && !shadows_recorded_, "draw_shadows must come once, before begin_scene");
    KILN_ASSERT(frame_data_written_ || failed_, "draw_shadows before set_frame_data");
    if (!frame_data_written_) {
        return; // the write failed: the renderer has stopped, and the shader would read stale data
    }
    record_shadow_pass(frame.cmd, shadow_map_, lit_, meshes_, frame.frame_data, draws);
    write_timestamp(frame.cmd, 1);
    shadows_recorded_ = true;
}

bool Renderer::capture_reflection_probe(const Frame& frame, std::span<const MeshDraw> draws,
                                        glm::vec3 position) noexcept
{
    KILN_ASSERT(!in_scene_ && !scene_recorded_ && !probe_recorded_,
                "capture_reflection_probe must come once, before begin_scene");
    KILN_ASSERT(frame_data_written_ || failed_, "capture_reflection_probe before set_frame_data");
    if (!frame_data_written_ || in_scene_ || scene_recorded_ || probe_recorded_) {
        return false;
    }
    if (!shadows_recorded_) {
        write_timestamp(frame.cmd, 1); // no shadow pass this frame: it takes no time
        shadows_recorded_ = true;
    }
    if (!record_reflection_probe_capture(frame.cmd, reflection_probe_, lit_, meshes_, environment_, shadow_map_,
                                         sky_, frame_data_, position, draws, slot_index_)) {
        return false; // skipped: begin_scene() writes the probe timestamp, and the capture may be retried
    }
    // The main view samples the capture just recorded (draw_meshes binds it), so its frame data must carry this
    // capture's anchor with enabled set, whatever the caller set for the previous cube. Capturing is not set here:
    // the main view has scene copies. The slot's fence was waited in begin_frame(), so rewriting the mapped buffer
    // before submission is safe, as in set_frame_data().
    frame_data_.probe_position = glm::vec4{position, kProbeFlagEnabled};
    if (const VkResult r = slots_[slot_index_].frame_data.write(std::as_bytes(std::span{&frame_data_, 1}));
        r != VK_SUCCESS) {
        // Publication failed: the renderer has stopped (fail()), and reporting success would let the caller
        // clear its forced-recapture state for a capture the main view never sampled from its anchor.
        // Report failure like a skipped capture; begin_scene() writes the probe timestamp.
        fail("frame data write", r);
        return false;
    }
    write_timestamp(frame.cmd, 2);
    probe_recorded_ = true;
    return true;
}

void Renderer::draw_ambient_occlusion(const Frame& frame, std::span<const MeshDraw> draws) noexcept
{
    KILN_ASSERT(!in_scene_ && !scene_recorded_ && !occlusion_recorded_,
                "draw_ambient_occlusion must come once, before begin_scene");
    KILN_ASSERT(frame_data_written_ || failed_, "draw_ambient_occlusion before set_frame_data");
    if (!frame_data_written_ || in_scene_ || scene_recorded_ || occlusion_recorded_) {
        return;
    }
    if (!shadows_recorded_) {
        write_timestamp(frame.cmd, 1); // no shadow pass this frame: it takes no time
        shadows_recorded_ = true;
    }
    if (!probe_recorded_) {
        write_timestamp(frame.cmd, 2); // no probe capture this frame: it takes no time
        probe_recorded_ = true;
    }
    record_ambient_occlusion(frame.cmd, occlusion_, occlusion_images_, depth_, lit_, meshes_, frame.frame_data, draws);
    write_timestamp(frame.cmd, 3);
    occlusion_recorded_ = true;
    // Tells the scene's shaders to read it. Rewriting the mapped buffer before submission is safe, as in
    // capture_reflection_probe(), whose own views have copies of the frame data without the flag.
    frame_data_.shadow.z = 1.0f;
    if (const VkResult r = slots_[slot_index_].frame_data.write(std::as_bytes(std::span{&frame_data_, 1}));
        r != VK_SUCCESS) {
        fail("frame data write", r);
    }
}

void Renderer::begin_scene(const Frame& frame, const glm::vec4& clear_color) noexcept
{
    KILN_ASSERT(!in_scene_ && !scene_recorded_, "begin_scene called twice in one frame");
    if (!shadows_recorded_) {
        write_timestamp(frame.cmd, 1); // no shadow pass this frame: it takes no time
    }
    if (!probe_recorded_) {
        write_timestamp(frame.cmd, 2); // no probe capture this frame: it takes no time
    }
    if (!occlusion_recorded_) {
        write_timestamp(frame.cmd, 3); // no ambient occlusion this frame: it takes no time
    }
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
        // Stored: a capture_scene_color() ends this pass and resumes with depth loaded (negligible on desktop GPUs).
        .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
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
    if (scene_pass_ == MaterialPass::Opaque) {
        write_timestamp(frame.cmd, 4); // no capture this frame: the transparent pass takes no time
    }
    write_timestamp(frame.cmd, 5);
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
    frame_data_ = data;
    frame_data_written_ = true;
}

void Renderer::draw_sky(const Frame& frame) noexcept
{
    KILN_ASSERT(in_scene_, "draw_sky outside begin_scene/end_scene");
    KILN_ASSERT(frame_data_written_ || failed_, "draw_sky before set_frame_data");
    if (!frame_data_written_) {
        return; // the write failed: the renderer has stopped, and the shader would read stale data
    }
    record_sky(frame.cmd, sky_, frame.frame_data);
}

void Renderer::draw_meshes(const Frame& frame, std::span<const MeshDraw> draws) noexcept
{
    KILN_ASSERT(in_scene_, "draw_meshes outside begin_scene/end_scene");
    KILN_ASSERT(frame_data_written_ || failed_, "draw_meshes before set_frame_data");
    if (draws.empty() || !frame_data_written_) {
        return;
    }
    // Binding 7: the latest probe capture, or the environment specular cube before the first one. Whether
    // shaders sample it as a probe is the frame data's enabled flag, which the game sets with the anchor.
    const ProbeInput probe = reflection_probe_.input();
    const AmbientOcclusionInput occlusion =
        occlusion_recorded_ ? AmbientOcclusionInput{.visibility = occlusion_images_.visibility.view(),
                                                    .sampler = scene_samplers_.depth.handle()}
                            : AmbientOcclusionInput{};
    if (scene_pass_ == MaterialPass::Opaque) {
        record_mesh_draws(frame.cmd, lit_, meshes_, environment_, shadow_map_, frame.frame_data, draws,
                          MaterialPass::Opaque, {}, false, probe, occlusion);
        return;
    }
    record_mesh_draws(frame.cmd, lit_, meshes_, environment_, shadow_map_, frame.frame_data, draws, scene_pass_,
                      scene_samplers_.inputs(scene_color_, scene_depth_), false, probe, occlusion);
}

void Renderer::capture_scene_color(const Frame& frame) noexcept
{
    KILN_ASSERT(in_scene_ && scene_pass_ == MaterialPass::Opaque,
                "capture_scene_color: at most once per frame, between begin_scene/end_scene");
    if (!in_scene_ || scene_pass_ != MaterialPass::Opaque) {
        return;
    }
    write_timestamp(frame.cmd, 4); // inside the rendering pass: the opaque scene ends here
    record_scene_color_capture(frame.cmd, hdr_, depth_, scene_color_, scene_depth_);
    scene_pass_ = MaterialPass::Transparent;
}

void Renderer::draw_motion_vectors(const Frame& frame, std::span<const MeshDraw> draws) noexcept
{
    KILN_ASSERT(scene_recorded_ && !in_scene_ && !motion_recorded_,
                "draw_motion_vectors: once per frame, between end_scene and end_frame");
    if (!scene_recorded_ || in_scene_ || motion_recorded_) {
        return;
    }
    motion_recorded_ = true;
    if (taa_samples_ <= 1 || !frame_data_written_) {
        return; // no resolve to use it, or no frame data to project with (the renderer has stopped)
    }
    motion_drawn_ = record_motion_vectors(frame.cmd, motion_, meshes_, motion_images_[history_write_], depth_,
                                          frame.frame_data, draws);
}

void Renderer::draw_particles([[maybe_unused]] const Frame& frame, std::span<const ParticleSprite> sprites) noexcept
{
    KILN_ASSERT(scene_recorded_ && !in_scene_, "draw_particles: between end_scene and end_frame");
    const std::size_t count = std::min<std::size_t>(sprites.size(), kMaxParticleSprites - particle_count_);
    if (count == 0 || !frame_data_written_) {
        return;
    }
    // begin_frame() waited for this slot's fence, so the GPU no longer reads the buffer.
    if (const VkResult r = slots_[slot_index_].particles.write(std::as_bytes(sprites.first(count)),
                                                              VkDeviceSize{particle_count_} * sizeof(ParticleSprite));
        r != VK_SUCCESS) {
        fail("particle write", r);
        return;
    }
    particle_count_ += static_cast<std::uint32_t>(count);
}

const Image& Renderer::record_particle_pass(const Frame& frame, const Image* resolved) noexcept
{
    if (particle_count_ == 0) {
        return resolved != nullptr ? *resolved : hdr_;
    }
    if (resolved != nullptr) {
        // The resolve has read the HDR target, so its contents can go.
        transition_images(frame.cmd, std::array{
            Transition{.image = resolved->handle(),
                       .from = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                       .to = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                       .src_stage = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                       .src_access = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                       .dst_stage = VK_PIPELINE_STAGE_2_COPY_BIT,
                       .dst_access = VK_ACCESS_2_TRANSFER_READ_BIT},
            Transition{.image = hdr_.handle(),
                       .from = VK_IMAGE_LAYOUT_UNDEFINED,
                       .to = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                       .src_stage = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                       .dst_stage = VK_PIPELINE_STAGE_2_COPY_BIT,
                       .dst_access = VK_ACCESS_2_TRANSFER_WRITE_BIT},
        });
        const VkImageSubresourceLayers layers{.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .layerCount = 1};
        const VkImageCopy region{
            .srcSubresource = layers,
            .dstSubresource = layers,
            .extent = {.width = frame.extent.width, .height = frame.extent.height, .depth = 1},
        };
        vkCmdCopyImage(frame.cmd, resolved->handle(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, hdr_.handle(),
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
        // The history is left as the tonemap leaves it, for the next resolve to read.
        transition_images(frame.cmd, std::array{
            Transition{.image = resolved->handle(),
                       .from = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                       .to = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                       .src_stage = VK_PIPELINE_STAGE_2_COPY_BIT,
                       .dst_stage = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                       .dst_access = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT},
        });
    }
    // The scene's colour or its copy → blending; its depth, written by the scene and maybe read by the resolve → testing.
    transition_images(frame.cmd, std::array{
        Transition{.image = hdr_.handle(),
                   .from = resolved != nullptr ? VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL
                                               : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                   .to = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                   .src_stage = VK_PIPELINE_STAGE_2_COPY_BIT | VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                   .src_access = VK_ACCESS_2_TRANSFER_WRITE_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                   .dst_stage = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                   .dst_access = VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT},
        Transition{.image = depth_.handle(),
                   .from = resolved != nullptr ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
                                               : VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL,
                   .to = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
                   .src_stage = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
                                VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
                   .src_access = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                   .dst_stage = VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT |
                                VK_PIPELINE_STAGE_2_LATE_FRAGMENT_TESTS_BIT,
                   .dst_access = VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_READ_BIT,
                   .aspect = VK_IMAGE_ASPECT_DEPTH_BIT},
    });
    const VkRenderingAttachmentInfo color{
        .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
        .imageView = hdr_.view(),
        .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD,
        .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
    };
    const VkRenderingAttachmentInfo depth{
        .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
        .imageView = depth_.view(),
        .imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL,
        .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD,
        .storeOp = VK_ATTACHMENT_STORE_OP_NONE, // only tested: STORE would count as a write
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
    record_particles(frame.cmd, particles_, frame.frame_data, slots_[slot_index_].particles.device_address(),
                     particle_count_, frame.extent.height);
    vkCmdEndRendering(frame.cmd);
    return hdr_;
}

void Renderer::record_tonemap(const Frame& frame, const Image& source) noexcept
{
    const VkImage image = swapchain_.images()[frame.image_index];
    // Source (HDR or the resolved history): attachment writes → fragment shader reads. Swapchain image: the acquire
    // semaphore is waited on at COLOR_ATTACHMENT_OUTPUT, so its layout change chains after it.
    transition_images(frame.cmd, std::array{
        Transition{.image = source.handle(),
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

    const VkDescriptorImageInfo hdr_info{.imageView = source.view(),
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
    write_timestamp(frame.cmd, 8);
}

void Renderer::record_overlays(const Frame& frame, std::span<const OverlayDraw> overlays) noexcept
{
    if (overlays.empty()) {
        write_timestamp(frame.cmd, 9); // no overlay this frame: it takes no time
        return;
    }
    // The tonemap's writes to the swapchain image come before the overlays blend over them.
    const VkImage image = swapchain_.images()[frame.image_index];
    transition_images(frame.cmd, std::array{
        Transition{.image = image,
                   .from = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                   .to = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                   .src_stage = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                   .src_access = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                   .dst_stage = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                   .dst_access = VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT},
    });
    const VkRenderingAttachmentInfo attachment{
        .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
        .imageView = swapchain_.image_views()[frame.image_index],
        .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD,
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
    for (const OverlayDraw& overlay : overlays) {
        if (overlay.record != nullptr) {
            vkCmdSetViewport(frame.cmd, 0, 1, &viewport); // each overlay starts from the documented state
            vkCmdSetScissor(frame.cmd, 0, 1, &scissor);
            overlay.record(overlay.user, frame.cmd);
        }
    }
    vkCmdEndRendering(frame.cmd);
    write_timestamp(frame.cmd, 9);
}

void Renderer::end_frame(const Frame& frame, std::span<const OverlayDraw> overlays)
{
    KILN_PROFILE_ZONE();
    FrameSlot& slot = slots_[slot_index_];

    KILN_ASSERT(scene_recorded_ && !in_scene_, "end_frame needs a complete begin_scene/end_scene pass");
    if (taa_samples_ > 1) {
        // Timed with the tonemap pass (the delta to --samples 1 is the resolve).
        const Image& output = history_[history_write_];
        const Image& history = history_[history_write_ ^ 1u];
        // Without this frame's data (its write failed: the renderer has stopped) the reprojection would be stale.
        const bool reproject = history_valid_ && frame_data_written_;
        record_temporal_resolve(frame.cmd, temporal_, hdr_, depth_, history, output, frame.frame_data,
                                reproject ? temporal_history_weight(taa_samples_) : 0.0f,
                                motion_drawn_ ? &motion_images_[history_write_] : nullptr,
                                previous_motion_drawn_ ? &motion_images_[history_write_ ^ 1u] : nullptr);
        write_timestamp(frame.cmd, 6);
        const Image& image = record_particle_pass(frame, &output);
        write_timestamp(frame.cmd, 7);
        record_tonemap(frame, image);
        history_write_ ^= 1u;
        history_valid_ = true;
        previous_motion_drawn_ = motion_drawn_;
    } else {
        write_timestamp(frame.cmd, 6); // no resolve: it takes no time
        const Image& image = record_particle_pass(frame, nullptr);
        write_timestamp(frame.cmd, 7);
        record_tonemap(frame, image);
    }
    const bool capture = create_capture_buffer(frame, slot);
    if (capture && capture_stage_ == CaptureStage::BeforeOverlays) {
        record_capture(frame, slot, CaptureStage::BeforeOverlays);
    }
    record_overlays(frame, overlays);
    if (capture && capture_stage_ == CaptureStage::Final) {
        record_capture(frame, slot, CaptureStage::Final);
    } else {
        transition_images(frame.cmd, std::array{
            Transition{.image = swapchain_.images()[frame.image_index],
                       .from = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                       .to = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                       .src_stage = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT,
                       .src_access = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                       .dst_stage = VK_PIPELINE_STAGE_2_NONE,
                       .dst_access = VK_ACCESS_2_NONE},
        });
    }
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
