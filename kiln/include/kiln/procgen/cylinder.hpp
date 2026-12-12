#pragma once

// A procedural cylinder with rounded rims: a lathe of a profile (flat caps, quarter-circle rims, a straight side)
// around the Y axis. Rounded like rounded_prism() (HANDBOOK A-041): the shape is the sharp cylinder shrunk by
// `rim_radius` and Minkowski-summed with a sphere of that radius, which is the shape Jolt builds from a cylinder with
// that convex radius, so render and collision geometry agree. Normals are smooth (radial on the side), not faceted
// like a rounded_prism() of a polygon, so a turned or polished surface shows one continuous highlight.

#include "kiln/procgen/rounded_prism.hpp"
#include "kiln/render/mesh.hpp"

#include <cstdint>

namespace kiln::procgen {

// Segments around the axis unless given, and the upper bound for them.
inline constexpr std::uint32_t kDefaultCylinderSegments = 48;
inline constexpr std::uint32_t kMaxCylinderSegments = 256;

struct CylinderDesc {
    float radius = 0.5f;
    float height = 1.0f;
    float rim_radius = 0.02f;                               // > 0, below radius, at most height / 2
    std::uint32_t segments = kDefaultCylinderSegments;      // around the axis, clamped to 3..kMaxCylinderSegments
    std::uint32_t rim_segments = kDefaultBevelSegments;     // per rim (a quarter circle), clamped to 1..kMaxBevelSegments
};

// A cylinder along Y centred on the origin, spanning ±height/2 and radius `radius` (preconditions asserted). Vertices
// around the axis lie on the true circle (at angles 2πk/segments from +X towards +Z), so the mesh is inscribed in the
// rounded shape. UVs are in metres: u runs around at the full radius (the seam's first vertex repeats at
// u = 2π radius), v along the profile from the bottom cap's centre; each cap is a fan around one centre vertex that
// takes its ring's v. Triangles wind counter-clockwise seen from outside; vertex color is white.
[[nodiscard]] MeshData cylinder(const CylinderDesc& desc);

} // namespace kiln::procgen
