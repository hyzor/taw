#include "kiln/platform/image.hpp"

#include "kiln/core/file.hpp"
#include "kiln/platform/platform.hpp"

#include <SDL3/SDL_error.h>
#include <SDL3/SDL_iostream.h>
#include <SDL3/SDL_properties.h>
#include <SDL3/SDL_surface.h>

#include <cstring>
#include <format>
#include <memory>
#include <system_error>

namespace kiln {
namespace {

using SurfacePtr = std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)>;
using IoPtr = std::unique_ptr<SDL_IOStream, decltype(&SDL_CloseIO)>;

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
    // Never write through a link (or into anything that isn't a regular file): truncating the output would
    // truncate its target instead. A missing path and an existing regular file are both fine.
    std::error_code entry_error;
    const std::filesystem::file_status entry = std::filesystem::symlink_status(path, entry_error);
    if (std::filesystem::exists(entry) && !std::filesystem::is_regular_file(entry)) {
        return std::unexpected(
            std::format("'{}' is not a regular file (a link or something else); move it away", to_utf8(path)));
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
    // Encoded in memory, then written with a checked stream: SDL's file writer doesn't report a short write (a full
    // disk), so SDL_SavePNG() could succeed on a truncated file.
    const IoPtr memory{SDL_IOFromDynamicMem(), &SDL_CloseIO};
    if (!memory || !SDL_SavePNG_IO(rgb.get(), memory.get(), false)) {
        return std::unexpected(std::format("Encoding '{}' failed: {}", to_utf8(path), SDL_GetError()));
    }
    const Sint64 size = SDL_TellIO(memory.get());
    const auto* bytes = static_cast<const char*>(
        SDL_GetPointerProperty(SDL_GetIOProperties(memory.get()), SDL_PROP_IOSTREAM_DYNAMIC_MEMORY_POINTER, nullptr));
    if (size <= 0 || bytes == nullptr) {
        return std::unexpected(std::format("Encoding '{}' produced no data", to_utf8(path)));
    }
    // Published with the shared atomic writer (its own exclusively created temporary neighbour, renamed over
    // `path`): a failed write leaves any existing file untouched, and replacing the entry (rather than truncating
    // in place) leaves a hard-linked other name alone.
    return write_file_atomic(path, {reinterpret_cast<const std::byte*>(bytes), static_cast<std::size_t>(size)});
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
