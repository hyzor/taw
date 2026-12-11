#pragma once

// Merging generated meshes: static geometry built from many pieces (a level) becomes one mesh, so it is uploaded
// once and drawn in one call (PLAN: minimize draw calls, merge static geometry).

#include "kiln/render/mesh.hpp"

#include <glm/mat4x4.hpp>

namespace kiln::procgen {

// Appends `src` to `dst` with its positions transformed by `transform` and its normals by the transform's inverse
// transpose (renormalized), so non-uniform scales keep normals perpendicular to the surface. A transform that mirrors
// (negative determinant) also reverses the triangles' winding, so they stay counter-clockwise seen from outside.
// `src`'s indices are offset by `dst`'s vertex count; UVs and colors are copied unchanged.
// Precondition (asserted): `transform` is invertible.
void append(MeshData& dst, const MeshData& src, const glm::mat4& transform);

} // namespace kiln::procgen
