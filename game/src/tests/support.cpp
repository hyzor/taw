#include "tests/support.hpp"

#include "level.hpp"

#include <kiln/procgen/rounded_prism.hpp>

#include <glm/common.hpp>
#include <glm/vector_relational.hpp>


namespace taw::tests {

bool close(glm::vec3 a, glm::vec3 b, float tolerance)
{
    return glm::all(glm::lessThanEqual(glm::abs(a - b), glm::vec3{tolerance}));
}

Bounds sharp_bounds(const CollisionShape& shape)
{
    glm::vec3 half = shape.half_extents;
    if (shape.kind == CollisionShape::Kind::Ramp) {
        half = {shape.ramp.width * 0.5f, (shape.ramp.low_height + shape.ramp.rise) * 0.5f, shape.ramp.length * 0.5f};
    }
    Bounds b = kEmptyBounds;
    for (int corner = 0; corner < 8; ++corner) {
        const glm::vec3 local{(corner & 1) != 0 ? half.x : -half.x, (corner & 2) != 0 ? half.y : -half.y,
                              (corner & 4) != 0 ? half.z : -half.z};
        const glm::vec3 p = shape.centre + (shape.rotation * local);
        b.min = glm::min(b.min, p);
        b.max = glm::max(b.max, p);
    }
    return b;
}

} // namespace taw::tests
