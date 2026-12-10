#pragma once

// Procedural box mesh: 24 vertices (4 per face, so each face has its own normal) and 36 indices.

#include "kiln/render/mesh.hpp"

#include <glm/vec3.hpp>

namespace kiln::procgen {

// An axis-aligned box centred on the origin. Faces wind counter-clockwise seen from outside; normals point
// outwards; UVs span 0..1 on each face (u along the face's right, v downwards); vertex color is white.
[[nodiscard]] MeshData box(const glm::vec3& half_extents);

} // namespace kiln::procgen
