#pragma once

#include <string_view>

namespace kiln {

// Version and build configuration of the engine, fixed at compile time.
struct BuildInfo {
    std::string_view version;
    std::string_view build_type;
    std::string_view compiler;
    bool profiling;
};

[[nodiscard]] const BuildInfo& build_info() noexcept;

// Logs engine build info and the versions of linked third-party libraries,
// including the Vulkan loader found on this system.
void log_build_info();

} // namespace kiln
