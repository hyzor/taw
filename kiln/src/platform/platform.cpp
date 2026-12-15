#include "kiln/platform/platform.hpp"

#include "kiln/core/log.hpp"

#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_stdinc.h>
#include <SDL3/SDL_video.h>

#include <format>
#include <memory>
#include <string_view>
#include <utility>

namespace kiln {
namespace {

// SDL returns UTF-8; a narrow-string path would be read in the ANSI code page on Windows.
std::filesystem::path utf8_path(const char* text)
{
    const std::string_view view{text};
    return std::filesystem::path{std::u8string{view.begin(), view.end()}};
}

} // namespace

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

std::expected<std::filesystem::path, std::string> base_path()
{
    const char* path = SDL_GetBasePath(); // owned and cached by SDL
    if (path == nullptr) {
        return std::unexpected(std::format("SDL_GetBasePath failed: {}", SDL_GetError()));
    }
    return utf8_path(path);
}

std::string to_utf8(const std::filesystem::path& path)
{
    const std::u8string text = path.u8string();
    return {text.begin(), text.end()};
}

std::expected<std::filesystem::path, std::string> pref_path(std::string_view app_name)
{
    const std::string app{app_name};
    // An empty organization is omitted from the path. The result is ours to free.
    const std::unique_ptr<char, decltype(&SDL_free)> path{SDL_GetPrefPath("", app.c_str()), &SDL_free};
    if (!path) {
        return std::unexpected(std::format("SDL_GetPrefPath failed: {}", SDL_GetError()));
    }
    return utf8_path(path.get());
}

} // namespace kiln
