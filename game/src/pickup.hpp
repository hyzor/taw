#pragma once

// Pickups (PLAN Step 19): things on a course the marble takes by rolling or jumping through them. They don't collide, so they
// never disturb it. The only kind so far is a golden star, which turns and bobs where it floats.

#include "level.hpp"

#include <kiln/render/mesh.hpp>
#include <kiln/scene/scene.hpp>

#include <glm/vec3.hpp>

#include <cstddef>

namespace taw {

inline constexpr float kStarRadius = 0.48f; // m, from its middle to a tip, before its bevel
// The marble takes it from this far between its surface and the star's middle: a little inside the tips, so it looks touched.
inline constexpr float kPickupReach = 0.32f;

// The star, its middle at the origin and a tip up, facing +Z and -Z alike: flat facets, with a ridge out to every tip.
[[nodiscard]] kiln::MeshData build_star();

// Where a pickup is at `seconds` of its clock. Those `index` apart aren't in step.
[[nodiscard]] kiln::Transform pickup_pose(const Pickup& pickup, std::size_t index, double seconds) noexcept;

// Whether the marble took it on its way from `from` to `to` (its centre, one tick): swept, so no speed skips one.
[[nodiscard]] bool takes_pickup(const Pickup& pickup, const glm::vec3& from, const glm::vec3& to) noexcept;

} // namespace taw
