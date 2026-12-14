#pragma once

// The Vulkan instance, window surface, physical device, logical device and queues.
//
// Requires Vulkan 1.3 with dynamic rendering and synchronization2, sampler anisotropy, buffer device address and
// VK_KHR_push_descriptor. The graphics queue supports compute too.
// Validation layers (including synchronization validation) are enabled on request, normally in debug builds;
// validation messages go to kiln::log and are counted, with a summary logged at shutdown.
// Heap-allocated (std::unique_ptr) because swapchains and renderers keep a reference to it.

#include "kiln/render/vulkan.hpp"

#include <cstdint>
#include <expected>
#include <memory>
#include <string>
#include <string_view>

namespace kiln {

class Window;

struct GpuContextDesc {
    std::string_view app_name = "Kiln";
#if defined(NDEBUG)
    bool validation = false;
#else
    bool validation = true;
#endif
};

class GpuContext {
public:
    [[nodiscard]] static std::expected<std::unique_ptr<GpuContext>, std::string> create(const Window& window,
                                                                                     const GpuContextDesc& desc);

    GpuContext(const GpuContext&) = delete;
    GpuContext& operator=(const GpuContext&) = delete;
    ~GpuContext();

    [[nodiscard]] VkInstance instance() const noexcept { return instance_; }
    [[nodiscard]] VkSurfaceKHR surface() const noexcept { return surface_; }
    [[nodiscard]] VkPhysicalDevice physical_device() const noexcept { return physical_device_; }
    [[nodiscard]] VkDevice device() const noexcept { return device_; }
    [[nodiscard]] VmaAllocator allocator() const noexcept { return allocator_; }

    [[nodiscard]] VkQueue graphics_queue() const noexcept { return graphics_queue_; }
    [[nodiscard]] std::uint32_t graphics_family() const noexcept { return graphics_family_; }
    [[nodiscard]] VkQueue present_queue() const noexcept { return present_queue_; }
    [[nodiscard]] std::uint32_t present_family() const noexcept { return present_family_; }

    // The device's anisotropic-filtering limit (samplerAnisotropy is a required feature, for the reflection
    // probe's footprint sampling, HANDBOOK G-047).
    [[nodiscard]] float max_sampler_anisotropy() const noexcept { return max_sampler_anisotropy_; }

    // Nanoseconds per timestamp tick, and the number of valid bits in graphics-queue timestamps (0 = none).
    [[nodiscard]] float timestamp_period() const noexcept { return timestamp_period_; }
    [[nodiscard]] std::uint32_t timestamp_valid_bits() const noexcept { return timestamp_valid_bits_; }

    // Names a Vulkan object for validation messages and tools like RenderDoc. No-op without debug utils.
    void set_debug_name(VkObjectType type, std::uint64_t handle, std::string_view name) const;

    // Logs GPU memory usage and budget per memory heap, plus the number of live allocations.
    void log_memory_usage() const;

private:
    GpuContext() = default;

    VkInstance instance_ = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT debug_messenger_ = VK_NULL_HANDLE;
    VkSurfaceKHR surface_ = VK_NULL_HANDLE;
    VkPhysicalDevice physical_device_ = VK_NULL_HANDLE;
    VkDevice device_ = VK_NULL_HANDLE;
    VmaAllocator allocator_ = nullptr;
    bool debug_utils_ = false;
    VkQueue graphics_queue_ = VK_NULL_HANDLE;
    VkQueue present_queue_ = VK_NULL_HANDLE;
    std::uint32_t graphics_family_ = 0;
    std::uint32_t present_family_ = 0;
    float max_sampler_anisotropy_ = 1.0f;
    float timestamp_period_ = 0.0f;
    std::uint32_t timestamp_valid_bits_ = 0;
};

} // namespace kiln
