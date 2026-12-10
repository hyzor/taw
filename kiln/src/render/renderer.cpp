#include "kiln/render/renderer.hpp"

#include "kiln/core/log.hpp"
#include "kiln/core/profile.hpp"
#include "kiln/render/gpu_context.hpp"

#include <limits>
#include <span>
#include <utility>

namespace kiln {
namespace {

void transition_image(VkCommandBuffer cmd, VkImage image, VkImageLayout from, VkImageLayout to,
                      VkPipelineStageFlags2 src_stage, VkAccessFlags2 src_access, VkPipelineStageFlags2 dst_stage,
                      VkAccessFlags2 dst_access) noexcept
{
    const VkImageMemoryBarrier2 barrier{
        .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
        .srcStageMask = src_stage,
        .srcAccessMask = src_access,
        .dstStageMask = dst_stage,
        .dstAccessMask = dst_access,
        .oldLayout = from,
        .newLayout = to,
        .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
        .image = image,
        .subresourceRange = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT, .levelCount = 1, .layerCount = 1},
    };
    const VkDependencyInfo dependency{
        .sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
        .imageMemoryBarrierCount = 1,
        .pImageMemoryBarriers = &barrier,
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
    if (auto slots = renderer->create_frame_slots(); !slots) {
        return std::unexpected(std::move(slots.error()));
    }
    if (auto pipelines = renderer->create_pipelines(); !pipelines) {
        return std::unexpected(std::move(pipelines.error()));
    }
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

        if (timestamp_mask_ != 0) {
            const VkQueryPoolCreateInfo query_info{
                .sType = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
                .queryType = VK_QUERY_TYPE_TIMESTAMP,
                .queryCount = 2,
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
    const VkFormat format = swapchain_.format();
    auto tonemap = GraphicsPipeline::create(gpu_, pipeline_cache_,
                                            {.vertex = vertex->handle(),
                                             .fragment = fragment->handle(),
                                             .cull_mode = VK_CULL_MODE_NONE,
                                             .color_formats = std::span{&format, 1},
                                             .push_constant_size = sizeof(glm::vec4),
                                             .debug_name = "tonemap"});
    if (!tonemap) {
        return std::unexpected(std::move(tonemap.error()));
    }
    tonemap_ = std::move(*tonemap);
    tonemap_format_ = format;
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
    std::array<std::uint64_t, 2> ticks{};
    const VkResult result = vkGetQueryPoolResults(gpu_.device(), slot.timestamps, 0, 2, sizeof(ticks), ticks.data(),
                                                  sizeof(std::uint64_t), VK_QUERY_RESULT_64_BIT);
    if (result == VK_SUCCESS) {
        const std::uint64_t elapsed = ((ticks[1] & timestamp_mask_) - (ticks[0] & timestamp_mask_)) & timestamp_mask_;
        last_gpu_time_ = static_cast<double>(elapsed) * timestamp_period_ns_ * 1e-9;
    }
    slot.timestamps_written = false;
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
        vkCmdResetQueryPool(slot.cmd, slot.timestamps, 0, 2);
        vkCmdWriteTimestamp2(slot.cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, slot.timestamps, 0);
    }

    const VkImage image = swapchain_.images()[image_index];
    // The acquire semaphore is waited on at COLOR_ATTACHMENT_OUTPUT, so the layout change chains after it.
    transition_image(slot.cmd, image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                     VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_NONE,
                     VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);

    return Frame{
        .cmd = slot.cmd,
        .image = image,
        .image_view = swapchain_.image_views()[image_index],
        .extent = swapchain_.extent(),
        .image_index = image_index,
    };
}

void Renderer::clear(const Frame& frame, const glm::vec4& color) const noexcept
{
    const VkRenderingAttachmentInfo attachment{
        .sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
        .imageView = frame.image_view,
        .imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        .loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE, // the fullscreen triangle covers every pixel
        .storeOp = VK_ATTACHMENT_STORE_OP_STORE,
    };
    const VkRenderingInfo rendering{
        .sType = VK_STRUCTURE_TYPE_RENDERING_INFO,
        .renderArea = {.offset = {.x = 0, .y = 0}, .extent = frame.extent},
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
    vkCmdPushConstants(frame.cmd, tonemap_.layout(), VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                       sizeof(color), &color);
    vkCmdDraw(frame.cmd, 3, 1, 0, 0);
    vkCmdEndRendering(frame.cmd);
}

void Renderer::end_frame(const Frame& frame)
{
    KILN_PROFILE_ZONE();
    FrameSlot& slot = slots_[slot_index_];

    transition_image(frame.cmd, frame.image, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                     VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                     VK_PIPELINE_STAGE_2_NONE, VK_ACCESS_2_NONE);
    if (slot.timestamps != VK_NULL_HANDLE) {
        vkCmdWriteTimestamp2(frame.cmd, VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT, slot.timestamps, 1);
        slot.timestamps_written = true;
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
