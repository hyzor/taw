#include "kiln/platform/image.hpp"

#include "kiln/platform/platform.hpp"

#include <SDL3/SDL_error.h>
#include <SDL3/SDL_surface.h>

#include <cstring>
#include <format>
#include <memory>
#include <system_error>

namespace kiln {
namespace {

using SurfacePtr = std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)>;

} // namespace

std::expected<void, std::string> save_png(const std::filesystem::path& path, const PixelsView& image)
{
    const std::size_t row_bytes = std::size_t{image.width} * 4;
    if (image.width == 0 || image.height == 0 || image.pixels.size() != row_bytes * image.height) {
        return std::unexpected(std::format("'{}': {}x{} pixels need {} bytes, got {}", to_utf8(path), image.width,
                                           image.height, row_bytes * image.height, image.pixels.size()));
    }
    if (const std::filesystem::path parent = path.parent_path(); !parent.empty()) {
        std::error_code error;
        std::filesystem::create_directories(parent, error);
        if (error) {
            return std::unexpected(std::format("Creating '{}' failed: {}", to_utf8(parent), error.message()));
        }
    }
    // SDL only reads the pixels here (the surface wraps them, then is converted into a copy).
    const SurfacePtr wrapped{
        SDL_CreateSurfaceFrom(static_cast<int>(image.width), static_cast<int>(image.height),
                              image.bgra ? SDL_PIXELFORMAT_BGRA32 : SDL_PIXELFORMAT_RGBA32,
                              const_cast<std::byte*>(image.pixels.data()), // NOLINT(cppcoreguidelines-pro-type-const-cast)
                              static_cast<int>(row_bytes)),
        &SDL_DestroySurface};
    if (!wrapped) {
        return std::unexpected(std::format("Wrapping the pixels failed: {}", SDL_GetError()));
    }
    const SurfacePtr rgb{SDL_ConvertSurface(wrapped.get(), SDL_PIXELFORMAT_RGB24), &SDL_DestroySurface};
    if (!rgb) {
        return std::unexpected(std::format("Converting the pixels failed: {}", SDL_GetError()));
    }
    if (!SDL_SavePNG(rgb.get(), to_utf8(path).c_str())) {
        return std::unexpected(std::format("Writing '{}' failed: {}", to_utf8(path), SDL_GetError()));
    }
    return {};
}

std::expected<LoadedImage, std::string> load_png(const std::filesystem::path& path)
{
    const SurfacePtr loaded{SDL_LoadPNG(to_utf8(path).c_str()), &SDL_DestroySurface};
    if (!loaded) {
        return std::unexpected(std::format("Reading '{}' failed: {}", to_utf8(path), SDL_GetError()));
    }
    const SurfacePtr rgba{SDL_ConvertSurface(loaded.get(), SDL_PIXELFORMAT_RGBA32), &SDL_DestroySurface};
    if (!rgba) {
        return std::unexpected(std::format("Converting '{}' failed: {}", to_utf8(path), SDL_GetError()));
    }
    LoadedImage image{.width = static_cast<std::uint32_t>(rgba->w), .height = static_cast<std::uint32_t>(rgba->h)};
    const std::size_t row_bytes = std::size_t{image.width} * 4;
    image.rgba.resize(row_bytes * image.height);
    const auto* source = static_cast<const std::byte*>(rgba->pixels);
    for (std::size_t y = 0; y < image.height; ++y) {
        std::memcpy(image.rgba.data() + y * row_bytes, source + y * static_cast<std::size_t>(rgba->pitch), row_bytes);
    }
    return image;
}

} // namespace kiln
