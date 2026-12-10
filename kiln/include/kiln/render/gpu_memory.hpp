#pragma once

// GPU buffers and images backed by the Vulkan Memory Allocator (VMA). Move-only RAII types; destroying one
// frees its memory immediately, so the caller must make sure the GPU no longer uses it.
//
// Memory intent, not memory types, is chosen by the caller:
//   GpuOnly   device-local; filled by uploads or GPU writes (meshes, render targets)
//   Upload    host-visible, mapped, written sequentially by the CPU (staging buffers)
//   Dynamic   host-visible, mapped, preferably device-local (ReBAR/UMA); per-frame data the GPU reads directly
//   Readback  host-visible, mapped, cached for CPU reads (GPU → CPU results)

#include "kiln/render/vulkan.hpp"

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>

namespace kiln {

class GpuContext;

enum class MemoryUsage : std::uint8_t { GpuOnly, Upload, Dynamic, Readback };

struct BufferDesc {
    VkDeviceSize size = 0;
    VkBufferUsageFlags usage = 0; // add VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT to get device_address()
    MemoryUsage memory = MemoryUsage::GpuOnly;
    std::string_view debug_name;
};

class Buffer {
public:
    [[nodiscard]] static std::expected<Buffer, std::string> create(const GpuContext& gpu, const BufferDesc& desc);

    Buffer() = default;
    Buffer(Buffer&& other) noexcept;
    Buffer& operator=(Buffer&& other) noexcept;
    Buffer(const Buffer&) = delete;
    Buffer& operator=(const Buffer&) = delete;
    ~Buffer();

    [[nodiscard]] VkBuffer handle() const noexcept { return buffer_; }
    [[nodiscard]] VkDeviceSize size() const noexcept { return size_; }
    [[nodiscard]] explicit operator bool() const noexcept { return buffer_ != VK_NULL_HANDLE; }

    // CPU view of the memory for Upload / Dynamic / Readback buffers; empty for GpuOnly.
    [[nodiscard]] std::span<std::byte> mapped() const noexcept { return mapped_; }

    // GPU address for buffers created with VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT; 0 otherwise.
    [[nodiscard]] VkDeviceAddress device_address() const noexcept { return address_; }

    // Copies into the mapped memory and flushes it (a no-op on coherent memory). Writing outside the buffer or
    // into an unmapped buffer is a programmer error (asserts; returns VK_ERROR_UNKNOWN without writing).
    // An empty write is a no-op; the source may overlap this buffer's mapped memory.
    [[nodiscard]] VkResult write(std::span<const std::byte> data, VkDeviceSize offset = 0) noexcept;
    // Makes GPU writes visible before reading mapped memory (a no-op on coherent memory).
    [[nodiscard]] VkResult invalidate() noexcept;

private:
    void destroy() noexcept;

    VmaAllocator allocator_ = nullptr;
    VmaAllocation allocation_ = nullptr;
    VkBuffer buffer_ = VK_NULL_HANDLE;
    VkDeviceSize size_ = 0;
    std::span<std::byte> mapped_;
    VkDeviceAddress address_ = 0;
};

struct ImageDesc {
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkExtent2D extent{};
    VkImageUsageFlags usage = 0;
    std::uint32_t mip_levels = 1;
    std::uint32_t array_layers = 1;
    bool cube = false; // cube-compatible; needs 6 layers and a square extent (the default view is then a cube)
    VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT; // for the default view
    std::string_view debug_name;
};

// Full mip chain length for a square or rectangular extent: floor(log2(max side)) + 1.
[[nodiscard]] std::uint32_t full_mip_count(VkExtent2D extent) noexcept;

// A device-local 2D image (or array, or cube) with a default view covering all mip levels and layers: 2D for one
// layer, 2D array for several, cube for cube images.
class Image {
public:
    [[nodiscard]] static std::expected<Image, std::string> create(const GpuContext& gpu, const ImageDesc& desc);

    Image() = default;
    Image(Image&& other) noexcept;
    Image& operator=(Image&& other) noexcept;
    Image(const Image&) = delete;
    Image& operator=(const Image&) = delete;
    ~Image();

    [[nodiscard]] VkImage handle() const noexcept { return image_; }
    [[nodiscard]] VkImageView view() const noexcept { return view_; }
    [[nodiscard]] VkFormat format() const noexcept { return format_; }
    [[nodiscard]] VkExtent2D extent() const noexcept { return extent_; }
    [[nodiscard]] std::uint32_t mip_levels() const noexcept { return mip_levels_; }
    [[nodiscard]] std::uint32_t array_layers() const noexcept { return array_layers_; }
    [[nodiscard]] bool cube() const noexcept { return cube_; }
    [[nodiscard]] VkImageAspectFlags aspect() const noexcept { return aspect_; }
    [[nodiscard]] VkImageUsageFlags usage() const noexcept { return usage_; }
    [[nodiscard]] explicit operator bool() const noexcept { return image_ != VK_NULL_HANDLE; }

private:
    void destroy() noexcept;

    VmaAllocator allocator_ = nullptr;
    VmaAllocation allocation_ = nullptr;
    VkDevice device_ = VK_NULL_HANDLE;
    VkImage image_ = VK_NULL_HANDLE;
    VkImageView view_ = VK_NULL_HANDLE;
    VkFormat format_ = VK_FORMAT_UNDEFINED;
    VkExtent2D extent_{};
    std::uint32_t mip_levels_ = 1;
    std::uint32_t array_layers_ = 1;
    bool cube_ = false;
    VkImageAspectFlags aspect_ = VK_IMAGE_ASPECT_COLOR_BIT;
    VkImageUsageFlags usage_ = 0;
};

struct ImageViewDesc {
    VkImageViewType type = VK_IMAGE_VIEW_TYPE_2D;
    std::uint32_t base_mip = 0;
    std::uint32_t mip_count = 1;
    std::uint32_t base_layer = 0;
    std::uint32_t layer_count = 1;
    std::string_view debug_name;
};

// An extra view of part of an image (e.g. one mip level of a cube as a 2D array, for storage writes). Must not
// outlive the image.
class ImageView {
public:
    [[nodiscard]] static std::expected<ImageView, std::string> create(const GpuContext& gpu, const Image& image,
                                                                      const ImageViewDesc& desc);

    ImageView() = default;
    ImageView(ImageView&& other) noexcept;
    ImageView& operator=(ImageView&& other) noexcept;
    ImageView(const ImageView&) = delete;
    ImageView& operator=(const ImageView&) = delete;
    ~ImageView();

    [[nodiscard]] VkImageView handle() const noexcept { return view_; }

private:
    void destroy() noexcept;

    VkDevice device_ = VK_NULL_HANDLE;
    VkImageView view_ = VK_NULL_HANDLE;
};

} // namespace kiln
