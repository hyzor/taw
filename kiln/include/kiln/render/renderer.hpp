#pragma once

// Frame orchestration: frames in flight, swapchain image acquisition and presentation, resize handling,
// and GPU frame timing.
//
//   if (auto frame = renderer.begin_frame()) {
//       renderer.clear(*frame, color);   // or record other passes into frame->cmd
//       renderer.end_frame(*frame);
//   }
//
// begin_frame() waits for the frame-in-flight slot as late as possible (right before recording), and returns
// nothing when there is nothing to draw into (minimized window, swapchain being recreated).
// Pipelines are created at startup through a pipeline cache that is saved to disk at shutdown.

#include "kiln/platform/window.hpp"
#include "kiln/render/pipeline.hpp"
#include "kiln/render/swapchain.hpp"
#include "kiln/render/vulkan.hpp"

#include <glm/vec4.hpp>

#include <array>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace kiln {

class GpuContext;

struct RendererDesc {
    PresentMode present_mode = PresentMode::Mailbox;
    std::filesystem::path pipeline_cache_path; // empty: the pipeline cache isn't loaded or saved
};

struct Frame {
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkImage image = VK_NULL_HANDLE;      // swapchain image, in COLOR_ATTACHMENT_OPTIMAL layout
    VkImageView image_view = VK_NULL_HANDLE;
    VkExtent2D extent{};
    std::uint32_t image_index = 0;
};

class Renderer {
public:
    static constexpr std::uint32_t kFramesInFlight = 2;

    [[nodiscard]] static std::expected<std::unique_ptr<Renderer>, std::string> create(GpuContext& gpu, Window& window,
                                                                                      const RendererDesc& desc);

    Renderer(const Renderer&) = delete;
    Renderer& operator=(const Renderer&) = delete;
    ~Renderer();

    [[nodiscard]] std::optional<Frame> begin_frame();
    void end_frame(const Frame& frame);

    // Fills the frame's swapchain image with `color` (placeholder tonemap pipeline: a fullscreen triangle).
    void clear(const Frame& frame, const glm::vec4& color) const noexcept;

    // GPU time of the most recently completed frame, in seconds (from timestamp queries). Each measurement is
    // returned once; empty if there is no new one since the last call.
    [[nodiscard]] std::optional<double> take_gpu_time() noexcept { return std::exchange(last_gpu_time_, std::nullopt); }

    // True after an unrecoverable Vulkan error (device lost, out of memory); no further frames are rendered.
    [[nodiscard]] bool failed() const noexcept { return failed_; }

    [[nodiscard]] const Swapchain& swapchain() const noexcept { return swapchain_; }

private:
    struct FrameSlot {
        VkCommandPool pool = VK_NULL_HANDLE;
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        VkFence in_flight = VK_NULL_HANDLE;           // signalled when the GPU finished this slot's last submit
        VkSemaphore image_acquired = VK_NULL_HANDLE;  // signalled when the acquired image is ready
        VkQueryPool timestamps = VK_NULL_HANDLE;      // 2 queries: frame start and end
        bool timestamps_written = false;
    };

    Renderer(GpuContext& gpu, Window& window, Swapchain swapchain) noexcept;

    [[nodiscard]] std::expected<void, std::string> create_frame_slots();
    [[nodiscard]] std::expected<void, std::string> create_pipelines();
    [[nodiscard]] std::expected<void, std::string> create_present_semaphores();
    void destroy_present_semaphores() noexcept;
    void read_timestamps(FrameSlot& slot) noexcept;
    void fail(std::string_view what, VkResult result) noexcept;
    bool recreate_swapchain();

    GpuContext& gpu_;
    Window& window_;
    Swapchain swapchain_;
    PipelineCache pipeline_cache_;
    GraphicsPipeline tonemap_;        // created for tonemap_format_
    VkFormat tonemap_format_ = VK_FORMAT_UNDEFINED;
    std::array<FrameSlot, kFramesInFlight> slots_{};
    // One per swapchain image: presentation may still be reading a semaphore after its frame slot is reused.
    std::vector<VkSemaphore> render_finished_;
    std::uint32_t slot_index_ = 0;
    bool swapchain_dirty_ = false;
    bool failed_ = false;
    std::optional<double> last_gpu_time_;
    double timestamp_period_ns_ = 0.0;
    std::uint64_t timestamp_mask_ = 0;
};

} // namespace kiln
