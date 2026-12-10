#include "kiln/core/build_info.hpp"

#include "kiln/core/log.hpp"
#include "kiln_config.hpp"

#include <Jolt/Core/Core.h>
#include <SDL3/SDL_version.h>
#include <glm/detail/setup.hpp>
#include <volk.h>

namespace kiln {
namespace {

#define KILN_STRINGIFY_IMPL(x) #x
#define KILN_STRINGIFY(x) KILN_STRINGIFY_IMPL(x)

#if defined(__clang__)
#define KILN_COMPILER \
    "clang " KILN_STRINGIFY(__clang_major__) "." KILN_STRINGIFY(__clang_minor__) "." KILN_STRINGIFY(__clang_patchlevel__)
#elif defined(__GNUC__)
#define KILN_COMPILER "gcc " KILN_STRINGIFY(__GNUC__) "." KILN_STRINGIFY(__GNUC_MINOR__) "." KILN_STRINGIFY(__GNUC_PATCHLEVEL__)
#elif defined(_MSC_VER)
#define KILN_COMPILER "msvc " KILN_STRINGIFY(_MSC_VER)
#else
#define KILN_COMPILER "unknown"
#endif

constexpr BuildInfo kBuildInfo{
    .version = KILN_VERSION,
    .build_type = KILN_BUILD_TYPE,
    .compiler = KILN_COMPILER,
#if defined(TRACY_ENABLE)
    .profiling = true,
#else
    .profiling = false,
#endif
};

} // namespace

const BuildInfo& build_info() noexcept
{
    return kBuildInfo;
}

void log_build_info()
{
    const BuildInfo& info = build_info();
    log::info("Kiln {} ({} build, {}{})", info.version, info.build_type, info.compiler,
              info.profiling ? ", profiling" : "");

    const int sdl = SDL_GetVersion();
    log::info("  SDL {}.{}.{}", SDL_VERSIONNUM_MAJOR(sdl), SDL_VERSIONNUM_MINOR(sdl), SDL_VERSIONNUM_MICRO(sdl));
    log::info("  Jolt {}.{}.{}", JPH_VERSION_MAJOR, JPH_VERSION_MINOR, JPH_VERSION_PATCH);
    log::info("  GLM {}.{}.{}", GLM_VERSION_MAJOR, GLM_VERSION_MINOR, GLM_VERSION_PATCH);
    log::info("  Vulkan headers {}.{}.{}", VK_API_VERSION_MAJOR(VK_HEADER_VERSION_COMPLETE),
              VK_API_VERSION_MINOR(VK_HEADER_VERSION_COMPLETE), VK_API_VERSION_PATCH(VK_HEADER_VERSION_COMPLETE));

    if (volkInitialize() == VK_SUCCESS) {
        const std::uint32_t loader = volkGetInstanceVersion();
        log::info("  Vulkan loader {}.{}.{}", VK_API_VERSION_MAJOR(loader), VK_API_VERSION_MINOR(loader),
                  VK_API_VERSION_PATCH(loader));
        volkFinalize();
    } else {
        log::warn("  Vulkan loader not found");
    }
}

} // namespace kiln
