#include "kiln/render/mesh.hpp"

#include "kiln/render/upload.hpp"

#include <glm/common.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <limits>
#include <span>
#include <utility>

namespace kiln {

std::uint32_t pack_rgba8(const glm::vec4& color) noexcept
{
    const glm::vec4 scaled = glm::clamp(color, 0.0f, 1.0f) * 255.0f;
    const auto byte = [&](int channel) { return static_cast<std::uint32_t>(std::lround(scaled[channel])); };
    return byte(0) | (byte(1) << 8u) | (byte(2) << 16u) | (byte(3) << 24u);
}

std::expected<MeshPool, std::string> MeshPool::create(const GpuContext& gpu, const MeshPoolDesc& desc)
{
    // vkCmdDrawIndexed takes a signed vertex offset.
    if (desc.max_vertices > static_cast<std::uint32_t>(std::numeric_limits<std::int32_t>::max())) {
        return std::unexpected(std::format("mesh pool: {} vertices exceed the limit", desc.max_vertices));
    }
    MeshPool pool;
    auto vertices = Buffer::create(gpu, {.size = VkDeviceSize{desc.max_vertices} * sizeof(Vertex),
                                         // TRANSFER_SRC: readback in self tests, and later pool compaction.
                                         .usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                                                  VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                         .memory = MemoryUsage::GpuOnly,
                                         .debug_name = "mesh pool vertices"});
    if (!vertices) {
        return std::unexpected(std::move(vertices.error()));
    }
    auto indices = Buffer::create(gpu, {.size = VkDeviceSize{desc.max_indices} * sizeof(std::uint32_t),
                                        .usage = VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                                                 VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                        .memory = MemoryUsage::GpuOnly,
                                        .debug_name = "mesh pool indices"});
    if (!indices) {
        return std::unexpected(std::move(indices.error()));
    }
    pool.vertices_ = std::move(*vertices);
    pool.indices_ = std::move(*indices);
    pool.max_vertices_ = desc.max_vertices;
    pool.max_indices_ = desc.max_indices;
    return pool;
}

std::expected<MeshRange, std::string> MeshPool::add(UploadBatch& upload, const MeshData& mesh)
{
    if (mesh.vertices.empty() || mesh.indices.empty() || mesh.indices.size() % 3 != 0) {
        return std::unexpected(std::format("mesh has {} vertices and {} indices (need a non-empty triangle list)",
                                           mesh.vertices.size(), mesh.indices.size()));
    }
    // Checked here rather than trusted: an out-of-range index reads another mesh's (or no) vertices on the GPU.
    const std::uint32_t largest = *std::ranges::max_element(mesh.indices);
    if (largest >= mesh.vertices.size()) {
        return std::unexpected(
            std::format("mesh index {} is out of range ({} vertices)", largest, mesh.vertices.size()));
    }
    if (mesh.vertices.size() > max_vertices_ - vertex_count_ || mesh.indices.size() > max_indices_ - index_count_) {
        return std::unexpected(std::format("mesh pool full: {} + {} vertices of {}, {} + {} indices of {}",
                                           vertex_count_, mesh.vertices.size(), max_vertices_, index_count_,
                                           mesh.indices.size(), max_indices_));
    }

    const MeshRange range{.first_index = index_count_,
                          .index_count = static_cast<std::uint32_t>(mesh.indices.size()),
                          .vertex_offset = static_cast<std::int32_t>(vertex_count_),
                          .vertex_count = static_cast<std::uint32_t>(mesh.vertices.size())};
    upload.add_buffer(vertices_, std::as_bytes(std::span{mesh.vertices}),
                      VkDeviceSize{vertex_count_} * sizeof(Vertex));
    upload.add_buffer(indices_, std::as_bytes(std::span{mesh.indices}),
                      VkDeviceSize{index_count_} * sizeof(std::uint32_t));
    vertex_count_ += range.vertex_count;
    index_count_ += range.index_count;
    return range;
}

void MeshPool::bind(VkCommandBuffer cmd) const noexcept
{
    const VkBuffer vertex_buffer = vertices_.handle();
    const VkDeviceSize offset = 0;
    vkCmdBindVertexBuffers(cmd, 0, 1, &vertex_buffer, &offset);
    vkCmdBindIndexBuffer(cmd, indices_.handle(), 0, VK_INDEX_TYPE_UINT32);
}

void MeshPool::reset() noexcept
{
    vertex_count_ = 0;
    index_count_ = 0;
}

} // namespace kiln
