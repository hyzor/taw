#include "course_line.hpp"

#include <glm/geometric.hpp>

#include <cmath>

namespace taw {

bool crosses_line(const CourseLine& line, const glm::vec3& from, const glm::vec3& to, float radius) noexcept
{
    // The line's vertical plane: through the middle, containing `across` and +Y. Signed distances of the two centres.
    const glm::vec3 normal{-line.across.z, 0.0f, line.across.x};
    const float before = glm::dot(from - line.position, normal);
    const float after = glm::dot(to - line.position, normal);
    // Half-open: ending on the plane counts, starting on it doesn't, so one pass is one crossing.
    const bool crossed = (before > 0.0f && after <= 0.0f) || (before < 0.0f && after >= 0.0f);
    if (!crossed) {
        return false;
    }
    const float t = before / (before - after); // before != after here
    const glm::vec3 offset = from + ((to - from) * t) - line.position;
    return std::abs(glm::dot(offset, line.across)) <= line.half_length + radius && offset.y >= -radius &&
           offset.y <= kLineHeight + radius;
}

float heading_over(const CourseLine& line, const glm::vec3& from, const glm::vec3& to) noexcept
{
    const glm::vec3 normal{-line.across.z, 0.0f, line.across.x};
    const glm::vec3 ahead = glm::dot(to - from, normal) < 0.0f ? -normal : normal;
    return std::atan2(-ahead.x, -ahead.z);
}

} // namespace taw
