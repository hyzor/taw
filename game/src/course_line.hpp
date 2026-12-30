#pragma once

// Course lines (PLAN 10.8a): the checkpoints and the finish are lines across the platform each sits on, perpendicular
// to the course, spanning the platform's whole width, so only a run that leaves the course there misses one and every run
// takes it at the same place (what splits need). Crossing one is a swept test between two ticks' marble centres, so no speed skips it. A
// checkpoint's middle, on the course's centre line, is where a fall respawns. Pure data and geometry; level.cpp
// resolves the lines from the level.

#include <glm/vec3.hpp>

namespace taw {

struct CourseLine {
    glm::vec3 position{0.0f};                 // the line's middle, on the surface (a checkpoint's respawn point)
    glm::vec3 across{1.0f, 0.0f, 0.0f};       // unit, horizontal: the line's direction (perpendicular to the course)
    float half_length = 0.5f;                 // from the middle to either end: half the platform's width
    float room = 1.5f;                        // along the course, from the line to the platform's nearer edge
};

// How high above the surface a crossing still counts: the flag rods' top (kFlagPoleHeight, level.hpp), so a hop over
// the line is taken too.
inline constexpr float kLineHeight = 1.8f;

// Whether a marble of `radius` whose centre moved from `from` to `to` (one tick) crossed `line`: the segment passes
// through the line's vertical plane (either way; ending on it counts, starting on it doesn't), at a point within
// half_length + radius of the middle along the line and from `radius` below the surface to kLineHeight + radius above
// it.
[[nodiscard]] bool crosses_line(const CourseLine& line, const glm::vec3& from, const glm::vec3& to,
                                float radius) noexcept;

// The course's heading at `line` (radians, a camera's yaw: 0 looks along -Z, positive turns left) for a marble that crossed it
// from `from` to `to`: straight over it, onto the side the marble came out on.
[[nodiscard]] float heading_over(const CourseLine& line, const glm::vec3& from, const glm::vec3& to) noexcept;

} // namespace taw
