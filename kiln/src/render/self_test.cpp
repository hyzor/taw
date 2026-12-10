#include "kiln/render/self_test.hpp"

#include "kiln/core/log.hpp"
#include "kiln/render/gpu_context.hpp"
#include "kiln/render/gpu_memory.hpp"

#include <algorithm>
#include <array>
#include <expected>
#include <string>
#include <cstddef>
#include <string_view>
#include <utility>

namespace kiln {
namespace {

class Checker {
public:
    void check(bool ok, std::string_view what)
    {
        if (ok) {
            log::info("  [pass] {}", what);
        } else {
            log::error("  [FAIL] {}", what);
            ++failures_;
        }
    }

    template <class T>
    T* expect(std::expected<T, std::string>& result, std::string_view what)
    {
        check(result.has_value(), what);
        if (!result) {
            log::error("         {}", result.error());
            return nullptr;
        }
        return &*result;
    }

    [[nodiscard]] int failures() const noexcept { return failures_; }

private:
    int failures_ = 0;
};

void test_gpu_memory(const GpuContext& gpu, Checker& c)
{
    log::info("Self test: GPU memory");

    auto device_local = Buffer::create(gpu, {.size = 1 << 20,
                                             .usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT |
                                                      VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                                                      VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                             .memory = MemoryUsage::GpuOnly,
                                             .debug_name = "self-test device-local"});
    if (Buffer* b = c.expect(device_local, "device-local buffer (1 MiB) created")) {
        c.check(b->device_address() != 0, "device-local buffer has a device address");
    }

    auto upload = Buffer::create(gpu, {.size = VkDeviceSize{64} * 1024,
                                       .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                       .memory = MemoryUsage::Upload,
                                       .debug_name = "self-test upload"});
    if (Buffer* b = c.expect(upload, "upload buffer (64 KiB) created")) {
        c.check(b->mapped().size() == b->size(), "upload buffer is persistently mapped");
        std::array<std::byte, 256> pattern{};
        for (std::size_t i = 0; i < pattern.size(); ++i) {
            pattern[i] = static_cast<std::byte>(i);
        }
        c.check(b->write(pattern, 128) == VK_SUCCESS, "upload buffer write (with flush) succeeds");
        c.check(std::ranges::equal(b->mapped().subspan(128, pattern.size()), pattern), "upload buffer write lands");
        c.check(b->write({}, 0) == VK_SUCCESS, "empty write is a no-op");
        const std::span<const std::byte> own = b->mapped().subspan(128, pattern.size());
        c.check(b->write(own, 192) == VK_SUCCESS &&
                    std::ranges::equal(b->mapped().subspan(192, pattern.size()), pattern),
                "overlapping write from the buffer's own memory");
    }

    auto dynamic = Buffer::create(gpu, {.size = 4096,
                                        .usage = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT |
                                                 VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                        .memory = MemoryUsage::Dynamic,
                                        .debug_name = "self-test dynamic"});
    if (Buffer* b = c.expect(dynamic, "dynamic buffer (4 KiB) created")) {
        c.check(!b->mapped().empty() && b->device_address() != 0, "dynamic buffer is mapped and addressable");
    }

    auto readback = Buffer::create(gpu, {.size = 4096,
                                         .usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                         .memory = MemoryUsage::Readback,
                                         .debug_name = "self-test readback"});
    if (Buffer* b = c.expect(readback, "readback buffer (4 KiB) created")) {
        c.check(!b->mapped().empty(), "readback buffer is mapped");
        c.check(b->invalidate() == VK_SUCCESS, "readback buffer invalidate succeeds");
    }

    auto color = Image::create(gpu, {.format = VK_FORMAT_R16G16B16A16_SFLOAT,
                                     .extent = {.width = 256, .height = 256},
                                     .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                                     .debug_name = "self-test HDR color"});
    if (Image* img = c.expect(color, "HDR color image (256x256 RGBA16F) created")) {
        c.check(img->view() != VK_NULL_HANDLE, "HDR color image has a view");
    }

    auto depth = Image::create(gpu, {.format = VK_FORMAT_D32_SFLOAT,
                                     .extent = {.width = 256, .height = 256},
                                     .usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
                                     .aspect = VK_IMAGE_ASPECT_DEPTH_BIT,
                                     .debug_name = "self-test depth"});
    c.expect(depth, "depth image (256x256 D32) created");

    if (device_local) {
        Buffer moved = std::move(*device_local);
        c.check(moved && !*device_local, "moving a buffer transfers ownership");
    }

    gpu.log_memory_usage();
}

} // namespace

bool run_render_self_test(const GpuContext& gpu)
{
    Checker checker;
    test_gpu_memory(gpu, checker);
    // All test resources are destroyed by now; the allocation count should be back to where it started.
    gpu.log_memory_usage();

    if (checker.failures() == 0) {
        log::info("Self test: all checks passed");
        return true;
    }
    log::error("Self test: {} check(s) failed", checker.failures());
    return false;
}

} // namespace kiln
