#include "checkpoint.hpp"

#include <glm/geometric.hpp>

#include <cmath>

namespace taw {

bool crosses_checkpoint(const Checkpoint& checkpoint, const glm::vec3& from, const glm::vec3& to, float radius) noexcept
{
    // The line's vertical plane: through the middle, containing `across` and +Y. Signed distances of the two centres.
    const glm::vec3 normal{-checkpoint.across.z, 0.0f, checkpoint.across.x};
    const float before = glm::dot(from - checkpoint.position, normal);
    const float after = glm::dot(to - checkpoint.position, normal);
    // Half-open: ending on the plane counts, starting on it doesn't, so one pass is one crossing.
    const bool crossed = (before > 0.0f && after <= 0.0f) || (before < 0.0f && after >= 0.0f);
    if (!crossed) {
        return false;
    }
    const float t = before / (before - after); // before != after here
    const glm::vec3 offset = from + ((to - from) * t) - checkpoint.position;
    return std::abs(glm::dot(offset, checkpoint.across)) <= checkpoint.half_length + radius && offset.y >= -radius &&
           offset.y <= kCheckpointHeight + radius;
}

} // namespace taw
