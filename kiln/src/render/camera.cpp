#include "kiln/render/camera.hpp"

#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/matrix.hpp>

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

FrameData make_frame_data(const Camera& camera, float aspect, const SunLight& sun, float time_seconds) noexcept
{
    FrameData data;
    data.view = view_matrix(camera);
    data.projection = projection_matrix(camera, aspect);
    data.view_projection = data.projection * data.view;
    data.inverse_view_projection = glm::inverse(data.view_projection);
    data.camera_position = glm::vec4{camera.position, 1.0f};
    data.sun_direction = glm::vec4{glm::normalize(sun.direction), 0.0f};
    data.sun_color = glm::vec4{sun.color, 0.0f};
    data.time = glm::vec4{time_seconds, 0.0f, 0.0f, 0.0f};
    return data;
}

} // namespace kiln
