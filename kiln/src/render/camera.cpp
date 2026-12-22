#include "kiln/render/camera.hpp"

#include "kiln/core/assert.hpp"

#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/mat3x3.hpp>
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

namespace {

// Light basis: z towards the sun, x and y across; any up hint not parallel to the sun will do.
glm::mat3 sun_basis(glm::vec3 sun_direction) noexcept
{
    const glm::vec3 hint =
        std::abs(sun_direction.y) < 0.99f ? glm::vec3{0.0f, 1.0f, 0.0f} : glm::vec3{0.0f, 0.0f, 1.0f};
    const glm::vec3 x = glm::normalize(glm::cross(hint, sun_direction));
    return glm::mat3{x, glm::cross(sun_direction, x), sun_direction};
}

} // namespace

glm::mat4 sun_shadow_matrix(glm::vec3 sun_direction, const ShadowBounds& bounds) noexcept
{
    if (bounds.radius <= 0.0f) {
        return glm::mat4{1.0f};
    }
    const glm::mat3 basis = sun_basis(sun_direction);
    const glm::vec3 x = basis[0];
    const glm::vec3 y = basis[1];
    const glm::vec3 z = basis[2];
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

glm::mat4 sun_near_shadow_matrix(glm::vec3 sun_direction, const ShadowBounds& bounds,
                                 const NearShadow& near_view) noexcept
{
    KILN_ASSERT(bounds.radius > 0.0f && near_view.radius > 0.0f && near_view.map_size > 0,
                "a near shadow view of nothing");
    const glm::mat3 basis = sun_basis(sun_direction);
    const float texel = 2.0f * near_view.radius / static_cast<float>(near_view.map_size);
    glm::mat4 m = sun_shadow_matrix(sun_direction, bounds); // keeps its depth row
    for (int row = 0; row < 2; ++row) {
        const glm::vec3 axis = basis[row];
        const float centre = std::round(glm::dot(axis, near_view.centre) / texel) * texel;
        for (int i = 0; i < 3; ++i) {
            m[i][row] = axis[i] / near_view.radius;
        }
        m[3][row] = -centre / near_view.radius;
    }
    return m;
}

FrameData make_frame_data(const Camera& camera, float aspect, const SunLight& sun, float time_seconds,
                          const ShadowBounds& shadow, std::span<const SunOccluder> occluders,
                          const NearShadow& near_view) noexcept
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
    data.sun_near_view_projection = data.sun_view_projection;
    if (near_view.radius > 0.0f && near_view.map_size > 0 && near_view.radius < shadow.radius) {
        data.sun_near_view_projection = sun_near_shadow_matrix(glm::vec3{data.sun_direction}, shadow, near_view);
        data.shadow_near.x = near_view.radius;
    }
    const std::size_t count = std::min(occluders.size(), kMaxSunOccluders); // extras are ignored in Release
    for (std::size_t i = 0; i < count; ++i) {
        const SunOccluder& o = occluders[i];
        data.occluder_spheres[i] = glm::vec4{o.centre, std::max(o.radius, 0.0f)};
        data.occluder_glass[i] = glm::vec4{glm::clamp(o.transmittance, 0.0f, 1.0f), std::max(o.ior, 1.0f)};
        data.occluder_lens[i] = glm::vec4{glm::clamp(o.softness, 0.0f, 1.0f), glm::max(o.contents, 0.0f)};
    }
    data.shadow = glm::vec4{std::max(shadow.radius, 0.0f), static_cast<float>(count), 0.0f, 0.0f};
    data.previous_view_projection = data.view_projection;
    return data;
}

namespace {

// The radical inverse of `index` in `base`: the Halton sequence's value in [0, 1).
float halton(std::uint32_t index, std::uint32_t base) noexcept
{
    float result = 0.0f;
    float fraction = 1.0f;
    while (index > 0) {
        fraction /= static_cast<float>(base);
        result += fraction * static_cast<float>(index % base);
        index /= base;
    }
    return result;
}

// Clip-space shear: x += jitter.x * w, y += jitter.y * w, so NDC moves by `jitter` at every depth. (A shift of
// the projection's translation column, m[3], would add a constant to clip x instead: shrinking with distance.)
glm::mat4 clip_jitter(glm::vec2 jitter_ndc) noexcept
{
    glm::mat4 m{1.0f};
    m[3][0] = jitter_ndc.x;
    m[3][1] = jitter_ndc.y;
    return m;
}

} // namespace

glm::vec2 temporal_jitter(std::uint32_t index, std::uint32_t width, std::uint32_t height) noexcept
{
    constexpr std::uint32_t kCycle = 16;
    // Index 0 of Halton is 0 on both axes, a corner: start at 1 so the cycle's points are spread around the centre.
    const std::uint32_t i = (index % kCycle) + 1;
    const glm::vec2 offset_pixels{halton(i, 2) - 0.5f, halton(i, 3) - 0.5f};
    // One pixel spans 2 / size in NDC.
    return offset_pixels * glm::vec2{2.0f / static_cast<float>(std::max(width, 1u)),
                                     2.0f / static_cast<float>(std::max(height, 1u))};
}

void apply_temporal_jitter(FrameData& data, glm::vec2 jitter_ndc, const glm::mat4& previous_view_projection,
                           glm::vec2 previous_jitter_ndc) noexcept
{
    const glm::mat4 previous = previous_view_projection; // may alias data.view_projection
    const glm::mat4 jitter = clip_jitter(jitter_ndc);
    data.projection = jitter * data.projection;
    data.view_projection = jitter * data.view_projection;
    data.inverse_view_projection = glm::inverse(data.view_projection);
    data.previous_view_projection = jitter * previous;
    data.jitter = glm::vec4{jitter_ndc, previous_jitter_ndc};
}

} // namespace kiln
