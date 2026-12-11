#include "kiln/procgen/mesh_merge.hpp"

#include "kiln/core/assert.hpp"

#include <glm/geometric.hpp>
#include <glm/mat3x3.hpp>
#include <glm/matrix.hpp>
#include <glm/vec4.hpp>

#include <cstddef>
#include <cstdint>

namespace kiln::procgen {

void append(MeshData& dst, const MeshData& src, const glm::mat4& transform)
{
    const glm::mat3 linear{transform};
    const float det = glm::determinant(linear);
    KILN_ASSERT(det != 0.0f, "procgen::append: the transform must be invertible");
    const glm::mat3 normal_matrix = glm::transpose(glm::inverse(linear));
    const auto base = static_cast<std::uint32_t>(dst.vertices.size());
    // No exact reserve(): append() is called once per piece on the same mesh, and reserving the exact total each
    // time would reallocate on every call (quadratic); push_back's geometric growth keeps merging linear.

    for (const Vertex& v : src.vertices) {
        Vertex out = v;
        out.position = glm::vec3{transform * glm::vec4{v.position, 1.0f}};
        out.normal = glm::normalize(normal_matrix * v.normal);
        dst.vertices.push_back(out);
    }

    const bool mirrored = det < 0.0f;
    for (std::size_t i = 0; i + 2 < src.indices.size(); i += 3) {
        dst.indices.push_back(base + src.indices[i]);
        dst.indices.push_back(base + src.indices[mirrored ? i + 2 : i + 1]);
        dst.indices.push_back(base + src.indices[mirrored ? i + 1 : i + 2]);
    }
}

} // namespace kiln::procgen
