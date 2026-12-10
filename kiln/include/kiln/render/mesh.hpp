#pragma once

// Meshes: one interleaved vertex format, and a pool of shared device-local vertex and index buffers.
//
// Meshes are appended to the pool at load time through an UploadBatch (bump allocation, no per-mesh free; reset()
// forgets them all, e.g. on a level change). A mesh is a range in the pool (MeshRange): binding the pool once lets
// every mesh be drawn with vkCmdDrawIndexed(range.index_count, ..., range.first_index, range.vertex_offset, ...),
// and lets static geometry be merged into few draws later. Indices are 32-bit and relative to the mesh's vertices.

#include "kiln/render/gpu_memory.hpp"
#include "kiln/render/pipeline.hpp"
#include "kiln/render/vulkan.hpp"

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <string>
#include <vector>

namespace kiln {

class GpuContext;
class UploadBatch;

// 36 bytes, interleaved. `color` is RGBA8 (R in the lowest byte, VK_FORMAT_R8G8B8A8_UNORM): a per-vertex tint whose
// meaning (linear or sRGB) is up to the shader that reads it.
struct Vertex {
    glm::vec3 position{0.0f};
    glm::vec3 normal{0.0f, 1.0f, 0.0f};
    glm::vec2 uv{0.0f};
    std::uint32_t color = 0xffffffffu;
};
static_assert(sizeof(Vertex) == 36, "Vertex must stay 36 bytes (PLAN Step 4.6)");

// Packs a 0..1 color (clamped) into Vertex::color.
[[nodiscard]] std::uint32_t pack_rgba8(const glm::vec4& color) noexcept;

// Vertex input for pipelines that draw pool meshes: locations 0 position, 1 normal, 2 uv, 3 color (vec4).
inline constexpr std::array<VkVertexInputAttributeDescription, 4> kVertexAttributes{{
    {.location = 0, .binding = 0, .format = VK_FORMAT_R32G32B32_SFLOAT, .offset = offsetof(Vertex, position)},
    {.location = 1, .binding = 0, .format = VK_FORMAT_R32G32B32_SFLOAT, .offset = offsetof(Vertex, normal)},
    {.location = 2, .binding = 0, .format = VK_FORMAT_R32G32_SFLOAT, .offset = offsetof(Vertex, uv)},
    {.location = 3, .binding = 0, .format = VK_FORMAT_R8G8B8A8_UNORM, .offset = offsetof(Vertex, color)},
}};
inline constexpr VertexLayout kVertexLayout{.stride = sizeof(Vertex), .attributes = kVertexAttributes};

// CPU-side mesh data, as produced by generators (kiln/procgen) or loaders.
struct MeshData {
    std::vector<Vertex> vertices;
    std::vector<std::uint32_t> indices; // triangle list, counter-clockwise front faces, relative to `vertices`
};

struct MeshRange {
    std::uint32_t first_index = 0;
    std::uint32_t index_count = 0;
    std::int32_t vertex_offset = 0; // added to each index (vkCmdDrawIndexed's vertexOffset)
    std::uint32_t vertex_count = 0;
};

struct MeshPoolDesc {
    std::uint32_t max_vertices = 0;
    std::uint32_t max_indices = 0;
};

class MeshPool {
public:
    [[nodiscard]] static std::expected<MeshPool, std::string> create(const GpuContext& gpu, const MeshPoolDesc& desc);

    MeshPool() = default;

    // Reserves a range for `mesh` and queues its data into `upload`; the mesh can be drawn once upload.submit()
    // has succeeded. Fails (without queuing anything) when the mesh is empty, an index is out of range, or the
    // pool is full.
    [[nodiscard]] std::expected<MeshRange, std::string> add(UploadBatch& upload, const MeshData& mesh);

    // Binds the vertex and index buffers (binding 0).
    void bind(VkCommandBuffer cmd) const noexcept;

    // Forgets every mesh; their ranges become invalid. The GPU must no longer read them.
    void reset() noexcept;

    [[nodiscard]] std::uint32_t vertex_count() const noexcept { return vertex_count_; }
    [[nodiscard]] std::uint32_t index_count() const noexcept { return index_count_; }
    [[nodiscard]] std::uint32_t max_vertices() const noexcept { return max_vertices_; }
    [[nodiscard]] std::uint32_t max_indices() const noexcept { return max_indices_; }
    [[nodiscard]] const Buffer& vertex_buffer() const noexcept { return vertices_; }
    [[nodiscard]] const Buffer& index_buffer() const noexcept { return indices_; }

private:
    Buffer vertices_;
    Buffer indices_;
    std::uint32_t max_vertices_ = 0;
    std::uint32_t max_indices_ = 0;
    std::uint32_t vertex_count_ = 0;
    std::uint32_t index_count_ = 0;
};

} // namespace kiln
