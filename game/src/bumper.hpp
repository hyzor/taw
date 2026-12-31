#pragma once

// Bumpers (PLAN Step 21): brass posts that throw the marble straight away from themselves, as in a pinball machine. The game
// and the test driver both call this after each physics step, so a course plays the same for both.

#include "level.hpp"

#include <kiln/physics/physics.hpp>

#include <glm/glm.hpp>

#include <cstddef>
#include <optional>
#include <span>

namespace taw {

// Kicks may add up, as each leaves the speed along the post's side alone: a marble never leaves one faster than this many
// kicks, or than it came.
inline constexpr float kBumperMostKicks = 1.5f;

// Kicks the marble off the bumper it has just run into, if any, and says which. Its level speed away from the post becomes the
// bumper's kick times `strength` (or stays what the bounce made it, if that is more): set, not added, however gently it touched.
// Never up, and not off the top: there a bumper is a post like any other. Its spin is turned to roll the new way: it still
// spins the way it came, and the floor's grip would take half of the kick back. `velocity_before`: before the step.
std::optional<std::size_t> kick_off_bumpers(kiln::physics::World& world, kiln::physics::BodyId marble,
                                            const glm::vec3& velocity_before, std::span<const Bumper> bumpers,
                                            float strength = 1.0f);

} // namespace taw
