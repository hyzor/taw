#include "kiln/render/camera.hpp"

#include "kiln/core/assert.hpp"

#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/matrix.hpp>

#include <algorithm>
#include <cmath>

namespace kiln {

glm::quat yaw_pitch_orientation(float yaw, float pitch) noexcept
{
    // Yaw about world up first, then pitch about the yawed camera's X axis: no roll, horizon stays level.
    return glm::angleAxis(yaw, glm::vec3{0.0f, 1.0f, 0.0f}) * glm::angleAxis(pitch, glm::vec3{1.0f, 0.0f, 0.0f});
}

glm::mat4 view_matrix(const Camera& camera) noexcept
{
    // Inverse of the camera's world transform (rotation, then translation), without a general matrix inverse.
    const glm::mat4 rotation = glm::mat4_cast(glm::conjugate(camera.orientation));
    return glm::translate(rotation, -camera.position);
}

glm::mat4 projection_matrix(const Camera& camera, float aspect) noexcept
{
    // clip = (x * f / aspect, -y * f, near, -z): depth = near / -z, 1 at the near plane, → 0 at infinity.
    // Infinite reverse-Z keeps depth precision nearly uniform in log scale, so no far plane is needed.
    const float f = 1.0f / std::tan(camera.vertical_fov * 0.5f);
    glm::mat4 m{0.0f};
    m[0][0] = f / aspect;
    m[1][1] = -f; // Vulkan clip space: +Y down
    m[2][3] = -1.0f;
    m[3][2] = camera.near_plane;
    return m;
}

glm::mat4 sun_shadow_matrix(glm::vec3 sun_direction, const ShadowBounds& bounds) noexcept
{
    if (bounds.radius <= 0.0f) {
        return glm::mat4{1.0f};
    }
    // Light basis: z towards the sun, x and y across; any up hint not parallel to the sun will do.
    const glm::vec3 z = sun_direction;
    const glm::vec3 hint = std::abs(z.y) < 0.99f ? glm::vec3{0.0f, 1.0f, 0.0f} : glm::vec3{0.0f, 0.0f, 1.0f};
    const glm::vec3 x = glm::normalize(glm::cross(hint, z));
    const glm::vec3 y = glm::cross(z, x);
    const float inverse_radius = 1.0f / bounds.radius;
    // Rows: clip.x = x·(p - c) / r, clip.y = y·(p - c) / r, depth = 0.5 + 0.5 z·(p - c) / r, w = 1.
    glm::mat4 m{1.0f};
    for (int i = 0; i < 3; ++i) {
        m[i][0] = x[i] * inverse_radius;
        m[i][1] = y[i] * inverse_radius;
        m[i][2] = 0.5f * z[i] * inverse_radius;
    }
    m[3][0] = -glm::dot(x, bounds.centre) * inverse_radius;
    m[3][1] = -glm::dot(y, bounds.centre) * inverse_radius;
    m[3][2] = 0.5f - (0.5f * glm::dot(z, bounds.centre) * inverse_radius);
    return m;
}

FrameData make_frame_data(const Camera& camera, float aspect, const SunLight& sun, float time_seconds,
                          const ShadowBounds& shadow, std::span<const SunOccluder> occluders) noexcept
{
    KILN_ASSERT(occluders.size() <= kMaxSunOccluders, "too many sun occluders");
    FrameData data;
    data.view = view_matrix(camera);
    data.projection = projection_matrix(camera, aspect);
    data.view_projection = data.projection * data.view;
    data.inverse_view_projection = glm::inverse(data.view_projection);
    data.camera_position = glm::vec4{camera.position, 1.0f};
    data.sun_direction = glm::vec4{glm::normalize(sun.direction), 0.0f};
    data.sun_color = glm::vec4{sun.color, 0.0f};
    data.time = glm::vec4{time_seconds, 0.0f, 0.0f, 0.0f};
    data.sun_view_projection = sun_shadow_matrix(glm::vec3{data.sun_direction}, shadow);
    const std::size_t count = std::min(occluders.size(), kMaxSunOccluders); // extras are ignored in Release
    for (std::size_t i = 0; i < count; ++i) {
        const SunOccluder& o = occluders[i];
        data.occluder_spheres[i] = glm::vec4{o.centre, std::max(o.radius, 0.0f)};
        data.occluder_glass[i] = glm::vec4{glm::clamp(o.transmittance, 0.0f, 1.0f), std::max(o.ior, 1.0f)};
        data.occluder_lens[i] = glm::vec4{o.max_focus > 0.0f ? 1.0f / std::sqrt(o.max_focus) : 0.0f,
                                          glm::clamp(o.softness, 0.0f, 1.0f), 0.0f, 0.0f};
    }
    data.shadow = glm::vec4{std::max(shadow.radius, 0.0f), static_cast<float>(count), 0.0f, 0.0f};
    return data;
}

} // namespace kiln
