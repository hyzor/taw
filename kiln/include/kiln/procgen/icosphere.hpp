#pragma once

// Procedural icosphere: a subdivided icosahedron projected onto the unit sphere. Triangles are nearly uniform in
// size (unlike a UV sphere, which crowds them at the poles), so shading and silhouettes are even everywhere.

#include "kiln/render/mesh.hpp"

#include <cstdint>

namespace kiln::procgen {

// Highest supported subdivision level: 10 * 4^6 + 2 ≈ 41k vertices, already far beyond what a ball on screen needs.
inline constexpr std::uint32_t kMaxIcosphereSubdivisions = 6;

// A sphere of radius 1 centred on the origin. Each subdivision splits every triangle into four:
// 20 * 4^subdivisions triangles (capped at kMaxIcosphereSubdivisions). Vertices are shared between triangles, so
// normals are smooth (normal = position); triangles wind counter-clockwise seen from outside. UVs are
// equirectangular (u = longitude / 2π, increasing towards +Z from +X; v = 0 at the +Y pole, 1 at the -Y pole);
// triangles crossing the seam use copies of their vertices with u + 1 (so u reaches up to 1.5: sample with
// repeat), and pole vertices are copied per triangle with the average u of the other two. Vertex color is white.
[[nodiscard]] MeshData icosphere(std::uint32_t subdivisions);

} // namespace kiln::procgen
