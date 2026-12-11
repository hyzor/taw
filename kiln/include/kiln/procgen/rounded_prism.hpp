#pragma once

// Procedural prisms with rounded (bevelled) edges and corners: a convex 2D profile swept into a prism, then rounded
// as the Minkowski sum of the prism shrunk by `radius` with a sphere of that radius (HANDBOOK A-041). Faces stay
// flat, edges become cylinder sectors and corners sphere patches, so normals are continuous and bevels catch the
// light. The shape is the same one Jolt builds from a shape with that convex radius (Step 8), so render and
// collision geometry agree exactly.

#include "kiln/render/mesh.hpp"

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include <array>
#include <cstdint>
#include <span>

namespace kiln::procgen {

// Bevel segments per quarter circle used by bevelled_box() and ramp() unless given.
inline constexpr std::uint32_t kDefaultBevelSegments = 3;
// Upper bound for `segments`, so a typo can't generate millions of vertices.
inline constexpr std::uint32_t kMaxBevelSegments = 16;

// A prism of `profile` (in the XY plane) extruded along Z from -depth/2 to depth/2, with every edge and corner rounded
// by `radius`. The rounded shape lies inside the sharp prism and touches each of its faces.
//
// Preconditions (asserted): `profile` is strictly convex, counter-clockwise seen from +Z, with at least 3 points;
// radius > 0 and small enough that shrinking the profile by it keeps every edge (no edge vanishes or flips);
// depth >= 2 * radius. `segments` (clamped to 1..kMaxBevelSegments) is per quarter circle; corner arcs get
// ceil(segments * angle / quarter turn), so no step turns further than a quarter turn / segments.
//
// Vertices are shared, so normals are smooth everywhere (flat on the faces). The mesh is built as rings around the
// profile from the -Z cap to the +Z cap; each cap is a fan over its ring. UVs are in metres: u runs around the
// outline (measured at the widest ring; the ring's first vertex is duplicated at u = perimeter, so u doesn't wrap
// inside a triangle), v runs along the surface from the -Z cap to the +Z cap. Caps reuse their ring's UVs. Triangles
// wind counter-clockwise seen from outside; vertex color is white.
[[nodiscard]] MeshData rounded_prism(std::span<const glm::vec2> profile, float depth, float radius,
                                     std::uint32_t segments);

// An axis-aligned box centred on the origin, spanning exactly ±half_extents, with edges rounded by `radius`.
[[nodiscard]] MeshData bevelled_box(const glm::vec3& half_extents, float radius,
                                    std::uint32_t segments = kDefaultBevelSegments);

// A ramp rising towards -Z (forward): a box whose top slopes up from `low_height` at z = +length/2 to
// `low_height + rise` at z = -length/2. The sharp (unrounded) ramp is centred on the origin like bevelled_box(),
// spanning ±width/2, ±(low_height + rise)/2, ±length/2; the rounded mesh lies inside it and touches each of its
// faces, but its acute high edge (slope meets back face) rounds off slightly below +(low_height + rise)/2, so place
// ramps by their bottom (-(low_height + rise)/2), which is exact. The low end keeps a vertical lip of `low_height` (>= 2 * radius), so it doesn't
// end in a thin, acute edge: rounding an acute edge pulls it back from the sharp tip, and the lip lets the ramp meet
// a floor of that thickness flush.
struct RampDesc {
    float width = 1.0f;
    float length = 2.0f;
    float rise = 0.5f;
    float low_height = 0.1f;
    float radius = 0.01f;
    std::uint32_t segments = kDefaultBevelSegments;
};
[[nodiscard]] MeshData ramp(const RampDesc& desc);

// The sharp (unrounded) ramp's 8 corners in ramp()'s space: the convex hull a physics shape with convex radius
// `desc.radius` rounds into exactly ramp()'s surface. Bottom corners first (low end, then high end), then the top.
[[nodiscard]] std::array<glm::vec3, 8> ramp_corners(const RampDesc& desc);

} // namespace kiln::procgen
