#pragma once

// Checkpoint lines (PLAN 10.8a): a checkpoint is a line across the platform it sits on, perpendicular to the course,
// spanning the platform's whole width, so a run can't miss it and every run takes it at the same place (what splits
// need). Crossing it is a swept test between two ticks' marble centres, so no speed skips it. Its middle, on the
// course's centre line, is where a fall respawns. Pure data and geometry; level.cpp resolves the line from the level.

#include <glm/vec3.hpp>

namespace taw {

struct Checkpoint {
    glm::vec3 position{0.0f};                 // the line's middle, on the surface: the respawn point
    glm::vec3 across{1.0f, 0.0f, 0.0f};       // unit, horizontal: the line's direction (perpendicular to the course)
    float half_length = 0.5f;                 // from the middle to either end: half the platform's width
};

// How high above the surface a crossing still counts: the flag poles' top (kFlagPoleHeight, level.hpp), so a hop over
// the line is taken too.
inline constexpr float kCheckpointHeight = 1.8f;

// Whether a marble of `radius` whose centre moved from `from` to `to` (one tick) crossed `checkpoint`'s line: the
// segment passes through the line's vertical plane (either way; ending on it counts, starting on it doesn't), at a
// point within half_length + radius of the middle along the line and from `radius` below the surface to
// kCheckpointHeight + radius above it.
[[nodiscard]] bool crosses_checkpoint(const Checkpoint& checkpoint, const glm::vec3& from, const glm::vec3& to,
                                      float radius) noexcept;

} // namespace taw
