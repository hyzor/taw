#pragma once

// PNG files for screenshots (kiln::Renderer::request_capture()) and their checks: 8-bit sRGB pixels, written and
// read through SDL (no image library of our own).

#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace kiln {

// 8-bit pixels, 4 bytes each (B, G, R, A when `bgra`, else R, G, B, A), rows top to bottom without padding.
struct PixelsView {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    bool bgra = false;
    std::span<const std::byte> pixels; // width * height * 4 bytes
};

// Writes `image` as an opaque PNG (RGB, the alpha channel dropped: swapchain alpha means nothing on screen),
// creating missing parent directories. An existing `path` that is a link or not a regular file is refused, so an
// output never writes through a link; the file is replaced atomically (kiln::write_file_atomic), not truncated.
[[nodiscard]] std::expected<void, std::string> save_png(const std::filesystem::path& path, const PixelsView& image);

// Reads a PNG as R, G, B, A bytes (for checks such as the self test's round trip).
struct LoadedImage {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::byte> rgba;
};
[[nodiscard]] std::expected<LoadedImage, std::string> load_png(const std::filesystem::path& path);

// The middle of `image` in the shape of `width` x `height`, scaled to that size and opaque: each pixel the average, in
// linear light, of those it covers, in part or whole (repeated ones when it enlarges). Empty if a size is 0 or the pixels don't match theirs.
[[nodiscard]] LoadedImage scaled_to_cover(const PixelsView& image, std::uint32_t width, std::uint32_t height);

} // namespace kiln
