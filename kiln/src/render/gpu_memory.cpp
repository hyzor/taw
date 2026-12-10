#include "kiln/render/gpu_memory.hpp"

#include "kiln/core/assert.hpp"
#include "kiln/render/gpu_context.hpp"
#include "vma.hpp"

#include <algorithm>
#include <bit>
#include <cstring>
#include <format>
#include <utility>

namespace kiln {
namespace {

VmaAllocationCreateInfo allocation_info(MemoryUsage usage) noexcept
{
    VmaAllocationCreateInfo info{};
    switch (usage) {
    case MemoryUsage::GpuOnly:
        info.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        break;
    case MemoryUsage::Upload:
        info.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST;
        info.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
        break;
    case MemoryUsage::Dynamic:
        info.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
        info.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
        break;
    case MemoryUsage::Readback:
        info.usage = VMA_MEMORY_USAGE_AUTO_PREFER_HOST;
        info.flags = VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT | VMA_ALLOCATION_CREATE_MAPPED_BIT;
        break;
    }
    return info;
}

} // namespace

// --- Buffer ------------------------------------------------------------------------------------------------

std::expected<Buffer, std::string> Buffer::create(const GpuContext& gpu, const BufferDesc& desc)
{
    const VkBufferCreateInfo buffer_info{
        .sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,
        .size = desc.size,
        .usage = desc.usage,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
    };
    const VmaAllocationCreateInfo alloc_info = allocation_info(desc.memory);

    Buffer buffer;
    buffer.allocator_ = gpu.allocator();
    VmaAllocationInfo result_info{};
    if (const VkResult r = vmaCreateBuffer(buffer.allocator_, &buffer_info, &alloc_info, &buffer.buffer_,
                                           &buffer.allocation_, &result_info);
        r != VK_SUCCESS) {
        return std::unexpected(vk_error(std::format("Creating buffer '{}' ({} bytes)", desc.debug_name, desc.size), r));
    }
    buffer.size_ = desc.size;
    if (result_info.pMappedData != nullptr) {
        buffer.mapped_ = {static_cast<std::byte*>(result_info.pMappedData), static_cast<std::size_t>(desc.size)};
    }
    if ((desc.usage & VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT) != 0) {
        const VkBufferDeviceAddressInfo address_info{.sType = VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO,
                                                     .buffer = buffer.buffer_};
        buffer.address_ = vkGetBufferDeviceAddress(gpu.device(), &address_info);
    }
    if (!desc.debug_name.empty()) {
        const std::string name{desc.debug_name};
        vmaSetAllocationName(buffer.allocator_, buffer.allocation_, name.c_str());
        gpu.set_debug_name(VK_OBJECT_TYPE_BUFFER, reinterpret_cast<std::uint64_t>(buffer.buffer_), name);
    }
    return buffer;
}

Buffer::Buffer(Buffer&& other) noexcept
    : allocator_{std::exchange(other.allocator_, nullptr)},
      allocation_{std::exchange(other.allocation_, nullptr)},
      buffer_{std::exchange(other.buffer_, VK_NULL_HANDLE)},
      size_{std::exchange(other.size_, 0)},
      mapped_{std::exchange(other.mapped_, {})},
      address_{std::exchange(other.address_, 0)}
{
}

Buffer& Buffer::operator=(Buffer&& other) noexcept
{
    if (this != &other) {
        destroy();
        allocator_ = std::exchange(other.allocator_, nullptr);
        allocation_ = std::exchange(other.allocation_, nullptr);
        buffer_ = std::exchange(other.buffer_, VK_NULL_HANDLE);
        size_ = std::exchange(other.size_, 0);
        mapped_ = std::exchange(other.mapped_, {});
        address_ = std::exchange(other.address_, 0);
    }
    return *this;
}

Buffer::~Buffer()
{
    destroy();
}

void Buffer::destroy() noexcept
{
    if (buffer_ != VK_NULL_HANDLE) {
        vmaDestroyBuffer(allocator_, buffer_, allocation_);
        buffer_ = VK_NULL_HANDLE;
        allocation_ = nullptr;
    }
}

VkResult Buffer::write(std::span<const std::byte> data, VkDeviceSize offset) noexcept
{
    // Overflow-safe bounds check: never compute offset + size, which can wrap around.
    const bool in_bounds = !mapped_.empty() && offset <= mapped_.size() && data.size() <= mapped_.size() - offset;
    KILN_ASSERT(in_bounds, "Buffer::write outside the mapped range");
    if (!in_bounds) {
        return VK_ERROR_UNKNOWN;
    }
    if (data.empty()) {
        return VK_SUCCESS; // nothing to copy or flush; data.data() may be null
    }
    // memmove: the source may be a span of this buffer's own mapped memory (overlap is allowed).
    std::memmove(mapped_.data() + offset, data.data(), data.size());
    return vmaFlushAllocation(allocator_, allocation_, offset, data.size());
}

VkResult Buffer::invalidate() noexcept
{
    if (mapped_.empty()) {
        return VK_SUCCESS;
    }
    return vmaInvalidateAllocation(allocator_, allocation_, 0, VK_WHOLE_SIZE);
}

// --- Image -------------------------------------------------------------------------------------------------

std::uint32_t full_mip_count(VkExtent2D extent) noexcept
{
    return static_cast<std::uint32_t>(std::bit_width(std::max({extent.width, extent.height, 1u})));
}

std::expected<Image, std::string> Image::create(const GpuContext& gpu, const ImageDesc& desc)
{
    const bool cube_ok = !desc.cube || (desc.array_layers == 6 && desc.extent.width == desc.extent.height);
    KILN_ASSERT(cube_ok, "cube images need 6 layers and a square extent");
    if (!cube_ok) {
        return std::unexpected(std::format("Image '{}': a cube needs 6 layers and a square extent", desc.debug_name));
    }
    const VkImageCreateInfo image_info{
        .sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .flags = desc.cube ? VkImageCreateFlags{VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT} : VkImageCreateFlags{0},
        .imageType = VK_IMAGE_TYPE_2D,
        .format = desc.format,
        .extent = {.width = desc.extent.width, .height = desc.extent.height, .depth = 1},
        .mipLevels = desc.mip_levels,
        .arrayLayers = desc.array_layers,
        .samples = VK_SAMPLE_COUNT_1_BIT,
        .tiling = VK_IMAGE_TILING_OPTIMAL,
        .usage = desc.usage,
        .sharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .initialLayout = VK_IMAGE_LAYOUT_UNDEFINED,
    };
    VmaAllocationCreateInfo alloc_info = allocation_info(MemoryUsage::GpuOnly);
    // Render targets are large and recreated on resize: give them their own memory block.
    if ((desc.usage & (VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT)) != 0) {
        alloc_info.flags |= VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT;
    }

    Image image;
    image.allocator_ = gpu.allocator();
    image.device_ = gpu.device();
    if (const VkResult r =
            vmaCreateImage(image.allocator_, &image_info, &alloc_info, &image.image_, &image.allocation_, nullptr);
        r != VK_SUCCESS) {
        return std::unexpected(vk_error(std::format("Creating image '{}' ({}x{})", desc.debug_name,
                                                    desc.extent.width, desc.extent.height),
                                        r));
    }
    image.format_ = desc.format;
    image.extent_ = desc.extent;
    image.mip_levels_ = desc.mip_levels;
    image.array_layers_ = desc.array_layers;
    image.cube_ = desc.cube;
    image.aspect_ = desc.aspect;
    image.usage_ = desc.usage;

    const VkImageViewType view_type = desc.cube               ? VK_IMAGE_VIEW_TYPE_CUBE
                                      : desc.array_layers > 1 ? VK_IMAGE_VIEW_TYPE_2D_ARRAY
                                                              : VK_IMAGE_VIEW_TYPE_2D;
    const VkImageViewCreateInfo view_info{
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = image.image_,
        .viewType = view_type,
        .format = desc.format,
        .subresourceRange = {.aspectMask = desc.aspect, .levelCount = desc.mip_levels,
                             .layerCount = desc.array_layers},
    };
    if (const VkResult r = vkCreateImageView(image.device_, &view_info, nullptr, &image.view_); r != VK_SUCCESS) {
        return std::unexpected(vk_error(std::format("Creating view for image '{}'", desc.debug_name), r));
    }

    if (!desc.debug_name.empty()) {
        const std::string name{desc.debug_name};
        vmaSetAllocationName(image.allocator_, image.allocation_, name.c_str());
        gpu.set_debug_name(VK_OBJECT_TYPE_IMAGE, reinterpret_cast<std::uint64_t>(image.image_), name);
        gpu.set_debug_name(VK_OBJECT_TYPE_IMAGE_VIEW, reinterpret_cast<std::uint64_t>(image.view_), name + " view");
    }
    return image;
}

Image::Image(Image&& other) noexcept
    : allocator_{std::exchange(other.allocator_, nullptr)},
      allocation_{std::exchange(other.allocation_, nullptr)},
      device_{std::exchange(other.device_, VK_NULL_HANDLE)},
      image_{std::exchange(other.image_, VK_NULL_HANDLE)},
      view_{std::exchange(other.view_, VK_NULL_HANDLE)},
      format_{other.format_},
      extent_{other.extent_},
      mip_levels_{other.mip_levels_},
      array_layers_{other.array_layers_},
      cube_{other.cube_},
      aspect_{other.aspect_},
      usage_{other.usage_}
{
}

Image& Image::operator=(Image&& other) noexcept
{
    if (this != &other) {
        destroy();
        allocator_ = std::exchange(other.allocator_, nullptr);
        allocation_ = std::exchange(other.allocation_, nullptr);
        device_ = std::exchange(other.device_, VK_NULL_HANDLE);
        image_ = std::exchange(other.image_, VK_NULL_HANDLE);
        view_ = std::exchange(other.view_, VK_NULL_HANDLE);
        format_ = other.format_;
        extent_ = other.extent_;
        mip_levels_ = other.mip_levels_;
        array_layers_ = other.array_layers_;
        cube_ = other.cube_;
        aspect_ = other.aspect_;
        usage_ = other.usage_;
    }
    return *this;
}

Image::~Image()
{
    destroy();
}

void Image::destroy() noexcept
{
    if (view_ != VK_NULL_HANDLE) {
        vkDestroyImageView(device_, view_, nullptr);
        view_ = VK_NULL_HANDLE;
    }
    if (image_ != VK_NULL_HANDLE) {
        vmaDestroyImage(allocator_, image_, allocation_);
        image_ = VK_NULL_HANDLE;
        allocation_ = nullptr;
    }
}

// --- ImageView ---------------------------------------------------------------------------------------------

std::expected<ImageView, std::string> ImageView::create(const GpuContext& gpu, const Image& image,
                                                        const ImageViewDesc& desc)
{
    const bool in_range = desc.mip_count > 0 && desc.layer_count > 0 && desc.base_mip < image.mip_levels() &&
                          desc.mip_count <= image.mip_levels() - desc.base_mip &&
                          desc.base_layer < image.array_layers() &&
                          desc.layer_count <= image.array_layers() - desc.base_layer;
    KILN_ASSERT(in_range, "ImageView outside the image's mip levels or layers");
    if (!in_range) {
        return std::unexpected(std::format("Image view '{}': outside the image's mips or layers", desc.debug_name));
    }
    ImageView view;
    view.device_ = gpu.device();
    const VkImageViewCreateInfo info{
        .sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image = image.handle(),
        .viewType = desc.type,
        .format = image.format(),
        .subresourceRange = {.aspectMask = image.aspect(),
                             .baseMipLevel = desc.base_mip,
                             .levelCount = desc.mip_count,
                             .baseArrayLayer = desc.base_layer,
                             .layerCount = desc.layer_count},
    };
    if (const VkResult r = vkCreateImageView(view.device_, &info, nullptr, &view.view_); r != VK_SUCCESS) {
        return std::unexpected(vk_error(std::format("Creating image view '{}'", desc.debug_name), r));
    }
    gpu.set_debug_name(VK_OBJECT_TYPE_IMAGE_VIEW, reinterpret_cast<std::uint64_t>(view.view_), desc.debug_name);
    return view;
}

ImageView::ImageView(ImageView&& other) noexcept
    : device_{std::exchange(other.device_, VK_NULL_HANDLE)},
      view_{std::exchange(other.view_, VK_NULL_HANDLE)}
{
}

ImageView& ImageView::operator=(ImageView&& other) noexcept
{
    if (this != &other) {
        destroy();
        device_ = std::exchange(other.device_, VK_NULL_HANDLE);
        view_ = std::exchange(other.view_, VK_NULL_HANDLE);
    }
    return *this;
}

ImageView::~ImageView()
{
    destroy();
}

void ImageView::destroy() noexcept
{
    if (view_ != VK_NULL_HANDLE) {
        vkDestroyImageView(device_, view_, nullptr);
        view_ = VK_NULL_HANDLE;
    }
}

} // namespace kiln
