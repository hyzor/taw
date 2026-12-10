#include "kiln/procgen/box.hpp"

#include <array>
#include <cstdint>

namespace kiln::procgen {

MeshData box(const glm::vec3& half_extents)
{
    // Each face: outward normal, and the face's right and up directions seen from outside (right x up = normal),
    // so corners listed counter-clockwise from bottom-left wind counter-clockwise from outside.
    struct Face {
        glm::vec3 normal;
        glm::vec3 right;
        glm::vec3 up;
    };
    constexpr std::array<Face, 6> kFaces{{
        {.normal = {1, 0, 0}, .right = {0, 0, -1}, .up = {0, 1, 0}},  // +X
        {.normal = {-1, 0, 0}, .right = {0, 0, 1}, .up = {0, 1, 0}},  // -X
        {.normal = {0, 1, 0}, .right = {1, 0, 0}, .up = {0, 0, -1}},  // +Y
        {.normal = {0, -1, 0}, .right = {1, 0, 0}, .up = {0, 0, 1}},  // -Y
        {.normal = {0, 0, 1}, .right = {1, 0, 0}, .up = {0, 1, 0}},   // +Z
        {.normal = {0, 0, -1}, .right = {-1, 0, 0}, .up = {0, 1, 0}}, // -Z
    }};
    // Corners as (right, up) signs, counter-clockwise from bottom-left, with their UVs (v grows downwards).
    constexpr std::array<glm::vec2, 4> kCorners{{{-1, -1}, {1, -1}, {1, 1}, {-1, 1}}};
    constexpr std::array<glm::vec2, 4> kUvs{{{0, 1}, {1, 1}, {1, 0}, {0, 0}}};

    MeshData mesh;
    mesh.vertices.reserve(kFaces.size() * 4);
    mesh.indices.reserve(kFaces.size() * 6);
    for (const Face& face : kFaces) {
        const auto base = static_cast<std::uint32_t>(mesh.vertices.size());
        for (std::size_t i = 0; i < kCorners.size(); ++i) {
            const glm::vec3 position = face.normal + face.right * kCorners[i].x + face.up * kCorners[i].y;
            mesh.vertices.push_back(Vertex{.position = position * half_extents, .normal = face.normal, .uv = kUvs[i]});
        }
        for (const std::uint32_t corner : {0u, 1u, 2u, 0u, 2u, 3u}) {
            mesh.indices.push_back(base + corner);
        }
    }
    return mesh;
}

} // namespace kiln::procgen
