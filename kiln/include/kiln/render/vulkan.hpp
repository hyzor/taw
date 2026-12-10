#pragma once

// Vulkan access for Kiln: all Vulkan calls go through volk (device-level functions are loaded per device,
// bypassing the loader's dispatch). Include this instead of <vulkan/vulkan.h>.

#include <volk.h>

#include <format>
#include <string>
#include <string_view>

namespace kiln {

[[nodiscard]] std::string_view to_string(VkResult result) noexcept;

// Formats "<what> failed: <VkResult>" for std::expected error paths.
[[nodiscard]] inline std::string vk_error(std::string_view what, VkResult result)
{
    return std::format("{} failed: {}", what, to_string(result));
}

} // namespace kiln
