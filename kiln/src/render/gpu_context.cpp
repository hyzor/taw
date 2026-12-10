#include "kiln/render/gpu_context.hpp"

#include "kiln/core/log.hpp"
#include "kiln/platform/window.hpp"

#include <SDL3/SDL_vulkan.h>
#include <VkBootstrap.h>

#include <atomic>
#include <format>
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
    volkLoadInstanceOnly(context->instance_);

    // --- Surface ---------------------------------------------------------------------------------
    if (!SDL_Vulkan_CreateSurface(window.native(), context->instance_, nullptr, &context->surface_)) {
        return std::unexpected(std::format("SDL_Vulkan_CreateSurface failed: {}", SDL_GetError()));
    }

    // --- Physical device ------------------------------------------------------------------------
    VkPhysicalDeviceVulkan13Features features13{.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
    features13.synchronization2 = VK_TRUE;
    features13.dynamicRendering = VK_TRUE;
    VkPhysicalDeviceVulkan12Features features12{.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    features12.bufferDeviceAddress = VK_TRUE;

    auto physical = vkb::PhysicalDeviceSelector{*instance}
                        .set_surface(context->surface_)
                        .set_minimum_version(1, 3)
                        .set_required_features_13(features13)
                        .set_required_features_12(features12)
                        .prefer_gpu_device_type(vkb::PreferredDeviceType::discrete)
                        .select();
    if (!physical) {
        return std::unexpected(vkb_error("Selecting a Vulkan 1.3 GPU", physical));
    }
    context->physical_device_ = physical->physical_device;

    // --- Logical device and queues ----------------------------------------------------------------
    auto device = vkb::DeviceBuilder{*physical}.build();
    if (!device) {
        return std::unexpected(vkb_error("Creating the Vulkan device", device));
    }
    context->device_ = device->device;
    volkLoadDevice(context->device_);

    auto graphics_queue = device->get_queue(vkb::QueueType::graphics);
    auto graphics_family = device->get_queue_index(vkb::QueueType::graphics);
    auto present_queue = device->get_queue(vkb::QueueType::present);
    auto present_family = device->get_queue_index(vkb::QueueType::present);
    if (!graphics_queue || !graphics_family || !present_queue || !present_family) {
        return std::unexpected(std::string{"The selected GPU has no graphics or present queue"});
    }
    context->graphics_queue_ = *graphics_queue;
    context->graphics_family_ = *graphics_family;
    context->present_queue_ = *present_queue;
    context->present_family_ = *present_family;

    const VkPhysicalDeviceProperties& props = physical->properties;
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

} // namespace kiln
