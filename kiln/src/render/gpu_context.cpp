#include "kiln/render/gpu_context.hpp"

#include "kiln/core/log.hpp"
#include "kiln/platform/window.hpp"
#include "vma.hpp"

#include <SDL3/SDL_vulkan.h>
#include <VkBootstrap.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <format>
#include <optional>
#include <string>

namespace kiln {
namespace {

std::atomic<std::uint32_t> g_validation_errors{0};
std::atomic<std::uint32_t> g_validation_warnings{0};

VKAPI_ATTR VkBool32 VKAPI_CALL debug_callback(VkDebugUtilsMessageSeverityFlagBitsEXT severity,
                                              VkDebugUtilsMessageTypeFlagsEXT /*types*/,
                                              const VkDebugUtilsMessengerCallbackDataEXT* data, void* /*user*/)
{
    const char* message = data != nullptr && data->pMessage != nullptr ? data->pMessage : "(no message)";
    if ((severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT) != 0) {
        g_validation_errors.fetch_add(1, std::memory_order_relaxed);
        log::error("Vulkan: {}", message);
    } else if ((severity & VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT) != 0) {
        g_validation_warnings.fetch_add(1, std::memory_order_relaxed);
        log::warn("Vulkan: {}", message);
    } else {
        log::debug("Vulkan: {}", message);
    }
    return VK_FALSE;
}

template <class T>
std::string vkb_error(std::string_view what, const vkb::Result<T>& result)
{
    std::string text = std::format("{} failed: {}", what, result.error().message());
    if (result.vk_result() != VK_SUCCESS) {
        text += std::format(" ({})", to_string(result.vk_result()));
    }
    for (const std::string& reason : result.detailed_failure_reasons()) {
        text += std::format("\n  - {}", reason);
    }
    return text;
}

std::string_view device_type_name(VkPhysicalDeviceType type) noexcept
{
    switch (type) {
    case VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU: return "discrete";
    case VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU: return "integrated";
    case VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU: return "virtual";
    case VK_PHYSICAL_DEVICE_TYPE_CPU: return "cpu";
    default: return "other";
    }
}

} // namespace

std::expected<std::unique_ptr<GpuContext>, std::string> GpuContext::create(const Window& window,
                                                                           const GpuContextDesc& desc)
{
    if (const VkResult result = volkInitialize(); result != VK_SUCCESS) {
        return std::unexpected(vk_error("Loading the Vulkan loader (volkInitialize)", result));
    }

    // The context owns everything from here on, so early returns clean up through its destructor.
    std::unique_ptr<GpuContext> context{new GpuContext()};

    // --- Instance ------------------------------------------------------------------------------
    Uint32 sdl_extension_count = 0;
    const char* const* sdl_extensions = SDL_Vulkan_GetInstanceExtensions(&sdl_extension_count);
    if (sdl_extensions == nullptr) {
        return std::unexpected(std::format("SDL_Vulkan_GetInstanceExtensions failed: {}", SDL_GetError()));
    }

    vkb::InstanceBuilder instance_builder{vkGetInstanceProcAddr};
    instance_builder.set_app_name(std::string{desc.app_name})
        .set_engine_name("Kiln")
        .require_api_version(1, 3, 0)
        .enable_extensions(sdl_extension_count, sdl_extensions)
        .request_validation_layers(desc.validation);
    if (desc.validation) {
        instance_builder.set_debug_callback(debug_callback)
            .set_debug_messenger_severity(VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT |
                                          VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT)
            .set_debug_messenger_type(VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT |
                                      VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT |
                                      VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT)
            .add_validation_feature_enable(VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT);
    }

    auto instance = instance_builder.build();
    if (!instance) {
        return std::unexpected(vkb_error("Creating the Vulkan instance", instance));
    }
    context->instance_ = instance->instance;
    context->debug_messenger_ = instance->debug_messenger;
    context->debug_utils_ = desc.validation; // vk-bootstrap enables VK_EXT_debug_utils with validation
    volkLoadInstanceOnly(context->instance_);

    // --- Surface ---------------------------------------------------------------------------------
    if (!SDL_Vulkan_CreateSurface(window.native(), context->instance_, nullptr, &context->surface_)) {
        return std::unexpected(std::format("SDL_Vulkan_CreateSurface failed: {}", SDL_GetError()));
    }

    // --- Physical device ------------------------------------------------------------------------
    VkPhysicalDeviceVulkan13Features features13{.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    features13.synchronization2 = VK_TRUE;
    features13.dynamicRendering = VK_TRUE;
    // glslc targets Vulkan 1.3 and compiles `discard` to OpDemoteToHelperInvocation; required by 1.3, so always there.
    features13.shaderDemoteToHelperInvocation = VK_TRUE;
    VkPhysicalDeviceVulkan12Features features12{.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    features12.bufferDeviceAddress = VK_TRUE;
    // The sun's shadow map draws both of its layers in one pass (shadow.hpp); required by 1.1, so always there.
    VkPhysicalDeviceVulkan11Features features11{.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES};
    features11.multiview = VK_TRUE;
    // Anisotropic filtering for the reflection probe's footprint sampling (G-047): a peg's side minifies the
    // probe image around its circumference while magnifying it along its height, and isotropic mip selection
    // streaks that. Universally supported on desktop parts and lavapipe.
    VkPhysicalDeviceFeatures features{};
    features.samplerAnisotropy = VK_TRUE;

    auto candidates = vkb::PhysicalDeviceSelector{*instance}
                        .set_surface(context->surface_)
                        .set_minimum_version(1, 3)
                        .set_required_features(features)
                        .set_required_features_13(features13)
                        .set_required_features_12(features12)
                        .set_required_features_11(features11)
                        // Textures are bound per pass with push descriptors: no descriptor pools (core in 1.4).
                        .add_required_extension(VK_KHR_PUSH_DESCRIPTOR_EXTENSION_NAME)
                        .prefer_gpu_device_type(vkb::PreferredDeviceType::discrete)
                        .select_devices(); // in order of preference
    if (!candidates) {
        return std::unexpected(vkb_error("Selecting a Vulkan 1.3 GPU", candidates));
    }
    // The graphics queue also records compute work (environment generation, A-038). Vulkan only guarantees a family
    // with both on some device of the implementation, so it is a selection criterion: the most preferred device
    // that has one.
    constexpr VkQueueFlags kGraphicsCompute = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT;
    const auto has_graphics_compute = [](const vkb::PhysicalDevice& candidate) {
        return std::ranges::any_of(candidate.get_queue_families(), [](const VkQueueFamilyProperties& family) {
            return (family.queueFlags & kGraphicsCompute) == kGraphicsCompute;
        });
    };
    const auto physical = std::ranges::find_if(*candidates, has_graphics_compute);
    if (physical == candidates->end()) {
        return std::unexpected(std::string{"No Vulkan 1.3 GPU with a graphics + compute queue family"});
    }
    context->physical_device_ = physical->physical_device;

    // --- Logical device and queues ----------------------------------------------------------------
    auto device = vkb::DeviceBuilder{*physical}.build();
    if (!device) {
        return std::unexpected(vkb_error("Creating the Vulkan device", device));
    }
    context->device_ = device->device;
    volkLoadDevice(context->device_);

    // vk-bootstrap's graphics queue is just the first family with the graphics bit, which needn't support compute:
    // use the first family with both (the device was selected for having one). The DeviceBuilder creates one queue
    // in every family by default.
    std::optional<std::uint32_t> graphics_family;
    for (std::uint32_t family = 0; family < device->queue_families.size(); ++family) {
        if ((device->queue_families[family].queueFlags & kGraphicsCompute) == kGraphicsCompute) {
            graphics_family = family;
            break;
        }
    }
    auto present_queue = device->get_queue(vkb::QueueType::present);
    auto present_family = device->get_queue_index(vkb::QueueType::present);
    if (!graphics_family || !present_queue || !present_family) {
        return std::unexpected(std::string{"The selected GPU has no graphics + compute or present queue"});
    }
    vkGetDeviceQueue(context->device_, *graphics_family, 0, &context->graphics_queue_);
    context->graphics_family_ = *graphics_family;
    context->present_queue_ = *present_queue;
    context->present_family_ = *present_family;

    // --- Memory allocator ----------------------------------------------------------------------------
    VmaAllocatorCreateInfo allocator_info{
        .flags = VMA_ALLOCATOR_CREATE_BUFFER_DEVICE_ADDRESS_BIT,
        .physicalDevice = context->physical_device_,
        .device = context->device_,
        .instance = context->instance_,
        .vulkanApiVersion = VK_API_VERSION_1_3,
    };
    VmaVulkanFunctions vma_functions{};
    if (const VkResult r = vmaImportVulkanFunctionsFromVolk(&allocator_info, &vma_functions); r != VK_SUCCESS) {
        return std::unexpected(vk_error("vmaImportVulkanFunctionsFromVolk", r));
    }
    allocator_info.pVulkanFunctions = &vma_functions;
    if (const VkResult r = vmaCreateAllocator(&allocator_info, &context->allocator_); r != VK_SUCCESS) {
        return std::unexpected(vk_error("vmaCreateAllocator", r));
    }

    const VkPhysicalDeviceProperties& props = physical->properties;
    context->max_sampler_anisotropy_ = props.limits.maxSamplerAnisotropy;
    context->timestamp_period_ = props.limits.timestampPeriod;
    context->timestamp_valid_bits_ = device->queue_families[context->graphics_family_].timestampValidBits;

    log::info("GPU: {} ({}, Vulkan {}.{}.{}, driver {:#x})", props.deviceName, device_type_name(props.deviceType),
              VK_API_VERSION_MAJOR(props.apiVersion), VK_API_VERSION_MINOR(props.apiVersion),
              VK_API_VERSION_PATCH(props.apiVersion), props.driverVersion);
    log::info("GPU: graphics queue family {}, present queue family {}, validation {}", context->graphics_family_,
              context->present_family_, desc.validation ? "on (with synchronization validation)" : "off");
    return context;
}

GpuContext::~GpuContext()
{
    if (device_ != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(device_);
    }
    if (allocator_ != nullptr) {
        VmaTotalStatistics stats{};
        vmaCalculateStatistics(allocator_, &stats);
        if (stats.total.statistics.allocationCount > 0) {
            log::error("GPU memory: {} allocations ({} bytes) still alive at shutdown",
                       stats.total.statistics.allocationCount, stats.total.statistics.allocationBytes);
        } else {
            log::info("GPU memory: no leaked allocations");
        }
        vmaDestroyAllocator(allocator_);
    }
    if (device_ != VK_NULL_HANDLE) {
        vkDestroyDevice(device_, nullptr);
    }
    if (surface_ != VK_NULL_HANDLE) {
        vkDestroySurfaceKHR(instance_, surface_, nullptr);
    }
    if (debug_messenger_ != VK_NULL_HANDLE) {
        vkDestroyDebugUtilsMessengerEXT(instance_, debug_messenger_, nullptr);
        const std::uint32_t errors = g_validation_errors.load();
        const std::uint32_t warnings = g_validation_warnings.load();
        if (errors > 0 || warnings > 0) {
            log::warn("Vulkan validation: {} errors, {} warnings this run", errors, warnings);
        } else {
            log::info("Vulkan validation: no errors or warnings this run");
        }
    }
    if (instance_ != VK_NULL_HANDLE) {
        vkDestroyInstance(instance_, nullptr);
    }
}

void GpuContext::set_debug_name(VkObjectType type, std::uint64_t handle, std::string_view name) const
{
    if (!debug_utils_ || vkSetDebugUtilsObjectNameEXT == nullptr) {
        return;
    }
    const std::string text{name};
    const VkDebugUtilsObjectNameInfoEXT info{
        .sType = VK_STRUCTURE_TYPE_DEBUG_UTILS_OBJECT_NAME_INFO_EXT,
        .objectType = type,
        .objectHandle = handle,
        .pObjectName = text.c_str(),
    };
    // Naming is a debugging aid: report a failure, but never fail resource creation over it.
    if (const VkResult r = vkSetDebugUtilsObjectNameEXT(device_, &info); r != VK_SUCCESS) {
        log::warn("{}", vk_error(std::format("Naming Vulkan object '{}'", name), r));
    }
}

void GpuContext::log_memory_usage() const
{
    const VkPhysicalDeviceMemoryProperties* memory = nullptr;
    vmaGetMemoryProperties(allocator_, &memory);
    std::array<VmaBudget, VK_MAX_MEMORY_HEAPS> budgets{};
    vmaGetHeapBudgets(allocator_, budgets.data());

    constexpr double kMiB = 1024.0 * 1024.0;
    for (std::uint32_t heap = 0; heap < memory->memoryHeapCount; ++heap) {
        const VmaBudget& b = budgets[heap];
        const bool device_local = (memory->memoryHeaps[heap].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) != 0;
        log::info("GPU memory heap {} ({}): {} allocations, {:.1f} MiB allocated, {:.1f} MiB used of {:.0f} MiB budget",
                  heap, device_local ? "device-local" : "host", b.statistics.allocationCount,
                  static_cast<double>(b.statistics.allocationBytes) / kMiB, static_cast<double>(b.usage) / kMiB,
                  static_cast<double>(b.budget) / kMiB);
    }
}

} // namespace kiln
