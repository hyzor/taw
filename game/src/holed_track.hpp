#pragma once

// Track with round holes to fall through, as in a wooden labyrinth game: its mesh and what the marble collides with. Any
// surface can have them, flat, falling, curved or twisted: it is laid out flat, cut, and then moved to its place.

#include "level.hpp"

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include <array>
#include <functional>
#include <span>
#include <vector>

namespace taw {

struct HoledTrack {
    float width = 3.0f;
    float length = 6.0f; // along its middle
    std::span<const Hole> holes;
    // Where the surface is `side` metres right of its middle and `ahead` metres from its near edge.
    std::function<glm::vec3(float side, float ahead)> place;
    glm::vec2 longest{100.0f}; // m, how wide and how long a flat piece of it may be: short where it is curved
    // Straight out of its boards there, for one that doesn't lie flat enough to be thick straight down (its mesh only).
    std::function<glm::vec3(float ahead)> up;
};

// kCurvedThickness thick, straight down or away from `up`. Each vertex's uv is (side, ahead).
[[nodiscard]] kiln::MeshData holed_mesh(const HoledTrack& track);

// The part of such a mesh whose uv component `along` (0 or 1) is between `from` and `to`: one plank of it.
[[nodiscard]] kiln::MeshData cut_plank(const kiln::MeshData& mesh, int along, float from, float to);

// Closes the sides where such a plank was cut out of the mesh, between `low` and `high` (side, ahead): seen once it falls.
void close_cuts(kiln::MeshData& plank, const HoledTrack& track, const glm::vec2& low, const glm::vec2& high);

// Convex parts that fill it but for the holes, eight corners each. With their edges rounded by `rounding` they meet as
// one surface.
[[nodiscard]] std::vector<std::array<glm::vec3, 8>> holed_hulls(const HoledTrack& track, float rounding);

} // namespace taw
