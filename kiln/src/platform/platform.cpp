#include "kiln/platform/platform.hpp"

#include "kiln/core/log.hpp"

#include <SDL3/SDL_init.h>
#include <SDL3/SDL_video.h>

#include <format>
#include <utility>

namespace kiln {

std::expected<Platform, std::string> Platform::init(const AppInfo& app)
{
    // SDL copies these strings, but needs them null-terminated.
    const std::string name{app.name};
    const std::string version{app.version};
    const std::string identifier{app.identifier};
    SDL_SetAppMetadata(name.c_str(), version.c_str(), identifier.c_str());

    if (!SDL_Init(SDL_INIT_VIDEO)) {
        return std::unexpected(std::format("SDL_Init failed: {}", SDL_GetError()));
    }

    Platform platform;
    platform.active_ = true;
    log::info("Platform: SDL video driver '{}'", platform.video_driver());
    return platform;
}

Platform::Platform(Platform&& other) noexcept : active_{std::exchange(other.active_, false)} {}

Platform& Platform::operator=(Platform&& other) noexcept
{
    if (this != &other) {
        if (active_) {
            shutdown();
        }
        active_ = std::exchange(other.active_, false);
    }
    return *this;
}

Platform::~Platform()
{
    if (active_) {
        shutdown();
    }
}

void Platform::shutdown() noexcept
{
    SDL_Quit();
    active_ = false;
}

std::string_view Platform::video_driver() const noexcept
{
    const char* driver = SDL_GetCurrentVideoDriver();
    return driver != nullptr ? driver : "none";
}

} // namespace kiln
