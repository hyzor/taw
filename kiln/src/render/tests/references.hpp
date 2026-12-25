#pragma once

// CPU copies of the shaders' maths (brdf.glsl, lighting.glsl, environment.glsl, ibl_sampling.glsl), which the render self
// tests compare the GPU against: keep them in sync with the shaders.

#include "kiln/render/camera.hpp"
#include "kiln/render/mesh_draw.hpp"

#include <glm/mat3x3.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include <cstdint>
#include <optional>

namespace kiln::render_tests {

[[nodiscard]] glm::vec3 environment_reference(glm::vec3 dir);

// Material parameters of brdf.glsl's Material and ClearCoat. The lit tests draw them with lit.frag (no coat) or, when
// `material` is set, with that material (lit_coated.frag, which reads the coat from MeshDraw::params).
struct MaterialParams {
    glm::vec3 albedo{1.0f};
    float roughness = 0.5f;
    float metallic = 0.0f;
    float coat = 0.0f;           // ClearCoat::strength
    float coat_roughness = 0.0f; // ClearCoat::roughness
    std::uint32_t material = kDefaultMaterial;
    std::optional<glm::vec4> params; // MeshDraw::params instead of (coat, coat_roughness, 0, 0)
};

// CPU copies of ibl_sampling.glsl.
[[nodiscard]] glm::vec2 hammersley_reference(std::uint32_t i, std::uint32_t count);

[[nodiscard]] glm::vec3 sample_ggx_reference(glm::vec2 xi, float alpha);

// CPU copy of brdf_lut.comp for one (n·v, perceptual roughness): (A, B, C) with the same 1024 Hammersley samples.
[[nodiscard]] glm::vec3 brdf_lut_reference(float n_dot_v, float roughness);

// The lit tests' environment: uniform (so the IBL terms have an exact reference), with fp16-exact radiance and the
// renderer's LUT size.
constexpr glm::vec3 kLitAmbient{0.25f, 0.5f, 0.375f};

constexpr std::uint32_t kLitLutSize = 128;
constexpr std::uint32_t kLitShadowMapSize = 64;
constexpr std::uint32_t kLitTransmittanceSize = 256;
constexpr float kSunSinRadius = 0.0316f; // sky.glsl

// sun_transmittance_test.frag's pattern on the CPU: `tint` beyond 0.1 radius on the -X side of a disc of `radius`
// around `centre`, seen along the sun direction `l`, white elsewhere.
struct TransmittancePattern {
    glm::vec3 centre{0.0f};
    float radius = 0.0f;
    glm::vec3 tint{1.0f};

    [[nodiscard]] glm::vec3 at(glm::vec3 point, glm::vec3 l) const
    {
        glm::vec3 lateral = point - centre;
        lateral -= glm::dot(lateral, l) * l; // seen from the sun, as in the shader
        return glm::length(lateral) <= radius && lateral.x < -0.1f * radius ? tint : glm::vec3{1.0f};
    }
};

constexpr int kLensSamples = 48; // lighting.glsl

// lighting.glsl's direction off the sun axis for a receiver on it (any perpendicular will do).
[[nodiscard]] glm::vec3 fallback_outward(glm::vec3 l);

// CPU copy of lighting.glsl's sphere_landing().
[[nodiscard]] float sphere_landing_reference(float b, float ior, float d);

// CPU copy of lighting.glsl's sun_occlusion(): sunlight left at `position` (receiver normal `n`) past the frame's
// sun occluders; `pattern`, if set, stands in for the sun transmittance map. The effect fades out as the receiver
// turns vertical (HANDBOOK A-066), exactly as in the shader.
[[nodiscard]] glm::vec3 sun_occlusion_reference(const FrameData& frame, glm::vec3 position, glm::vec3 n, glm::vec3 l,
    const TransmittancePattern* pattern = nullptr);

// CPU copy of lighting.glsl's shade_surface() for one surface point: sun through the BRDF (with the sun disk's
// minimum lobe width) past the sun occluders (no shadow map), plus image-based ambient light from the lit tests'
// uniform environment; `radiance` overrides the specular cube's value.
[[nodiscard]] glm::vec3 lit_reference(const FrameData& frame, const MaterialParams& m, glm::vec3 position, glm::vec3 normal,
    glm::vec3 radiance = kLitAmbient, const TransmittancePattern* pattern = nullptr);

} // namespace kiln::render_tests
