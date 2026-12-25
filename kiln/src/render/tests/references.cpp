#include "references.hpp"

#include "kiln/render/camera.hpp"

#include <glm/common.hpp>
#include <glm/exponential.hpp>
#include <glm/geometric.hpp>
#include <glm/packing.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <numbers>
#include <ranges>
#include <span>

namespace kiln::render_tests {

namespace {

// CPU copy of sky_radiance() in sky.glsl.
glm::vec3 sky_radiance_reference(glm::vec3 dir)
{
    constexpr glm::vec3 kZenith{0.10f, 0.25f, 0.80f};
    constexpr glm::vec3 kHorizon{0.70f, 0.80f, 1.00f};
    constexpr glm::vec3 kGround{0.12f, 0.10f, 0.09f};
    const float up = dir.y;
    return up >= 0.0f ? glm::mix(kHorizon, kZenith, std::sqrt(up))
                      : glm::mix(kHorizon, kGround, std::sqrt(std::min(-up * 4.0f, 1.0f)));
}

// CPU copy of environment.glsl: the sky gradient plus the workshop panels.
struct PanelReference {
    glm::vec3 centre;
    glm::vec3 up_hint;
    glm::vec2 half_size;
    float softness;
    glm::vec3 radiance;
};

constexpr std::array kPanelsReference{
    PanelReference{.centre = {0.15f, 1.0f, 0.35f},
                   .up_hint = {0.0f, 0.0f, -1.0f},
                   .half_size = {0.55f, 0.35f},
                   .softness = 0.12f,
                   .radiance = {3.2f, 3.1f, 2.9f}},
    PanelReference{.centre = {-1.0f, 0.3f, -0.25f},
                   .up_hint = {0.0f, 1.0f, 0.0f},
                   .half_size = {0.30f, 0.45f},
                   .softness = 0.06f,
                   .radiance = {2.0f, 2.3f, 2.8f}},
    PanelReference{.centre = {0.8f, 0.12f, -1.0f},
                   .up_hint = {0.0f, 1.0f, 0.0f},
                   .half_size = {0.30f, 0.06f},
                   .softness = 0.04f,
                   .radiance = {3.5f, 2.6f, 1.6f}},
};

float panel_coverage_reference(const PanelReference& p, glm::vec3 dir)
{
    const glm::vec3 c = glm::normalize(p.centre);
    const float along = glm::dot(dir, c);
    if (along <= 0.0f) {
        return 0.0f;
    }
    const glm::vec3 right = glm::normalize(glm::cross(p.up_hint, c));
    const glm::vec3 up = glm::cross(c, right);
    const glm::vec2 q = glm::abs(glm::vec2{glm::dot(dir, right), glm::dot(dir, up)} / along);
    const glm::vec2 inside = 1.0f - glm::smoothstep(p.half_size - p.softness, p.half_size, q);
    return inside.x * inside.y;
}

// CPU copy of v_smith_ggx_correlated() in brdf.glsl.
float v_smith_reference(float n_dot_v, float n_dot_l, float alpha)
{
    const float a2 = alpha * alpha;
    return 0.5f / ((n_dot_l * std::sqrt((n_dot_v * n_dot_v * (1.0f - a2)) + a2)) +
                   (n_dot_v * std::sqrt((n_dot_l * n_dot_l * (1.0f - a2)) + a2)));
}

// CPU copy of brdf_directional_coated() in brdf.glsl (brdf_directional() when m.coat is 0).
glm::vec3 brdf_reference(const MaterialParams& m, glm::vec3 n, glm::vec3 v, glm::vec3 l, float min_alpha)
{
    constexpr float kPi = std::numbers::pi_v<float>;
    constexpr float kDielectricF0 = 0.04f;
    constexpr float kMinRoughness = 0.045f;
    const float n_dot_l = glm::dot(n, l);
    if (n_dot_l <= 0.0f) {
        return glm::vec3{0.0f};
    }
    const float n_dot_v = std::max(glm::dot(n, v), 1e-4f);
    const glm::vec3 h = glm::normalize(l + v);
    const float n_dot_h = std::max(glm::dot(n, h), 0.0f);
    const float v_dot_h = std::max(glm::dot(v, h), 0.0f);

    const float roughness = std::clamp(m.roughness, kMinRoughness, 1.0f);
    const float alpha = std::max(roughness * roughness, min_alpha);
    const float a2 = alpha * alpha;
    const float d_denominator = (n_dot_h * n_dot_h * (a2 - 1.0f)) + 1.0f;
    const float d = a2 / (kPi * d_denominator * d_denominator);
    const float visibility = v_smith_reference(n_dot_v, n_dot_l, alpha);
    const glm::vec3 f0 = glm::mix(glm::vec3{kDielectricF0}, m.albedo, m.metallic);
    const glm::vec3 fresnel = f0 + ((1.0f - f0) * std::pow(1.0f - v_dot_h, 5.0f));
    const glm::vec3 diffuse = m.albedo * (1.0f - m.metallic) / kPi;
    const glm::vec3 base = (diffuse + (d * visibility * fresnel)) * n_dot_l;
    if (m.coat <= 0.0f) {
        return base;
    }
    const float coat_roughness = std::clamp(m.coat_roughness, kMinRoughness, 1.0f);
    const float coat_alpha = std::max(coat_roughness * coat_roughness, min_alpha);
    const float coat_a2 = coat_alpha * coat_alpha;
    const float coat_d_denominator = (n_dot_h * n_dot_h * (coat_a2 - 1.0f)) + 1.0f;
    const float coat_d = coat_a2 / (kPi * coat_d_denominator * coat_d_denominator);
    const float coat_fresnel = m.coat * (kDielectricF0 + ((1.0f - kDielectricF0) * std::pow(1.0f - v_dot_h, 5.0f)));
    const float coat_specular = coat_d * v_smith_reference(n_dot_v, n_dot_l, coat_alpha) * coat_fresnel;
    return (base * (1.0f - coat_fresnel)) + (coat_specular * n_dot_l);
}

// The BRDF LUT as lit.frag samples it: fp16 texels (x = n·v, y = roughness at texel centres), bilinear, clamped.
glm::vec3 brdf_lut_sample_reference(float n_dot_v, float roughness, std::uint32_t size)
{
    const auto texel = [&](float x, float y) {
        const auto last = static_cast<float>(size - 1);
        const glm::vec2 centre = (glm::clamp(glm::vec2{x, y}, 0.0f, last) + 0.5f) / static_cast<float>(size);
        const glm::vec3 abc = brdf_lut_reference(centre.x, centre.y);
        return glm::vec3{glm::unpackHalf2x16(glm::packHalf2x16(glm::vec2{abc})),
                         glm::unpackHalf2x16(glm::packHalf2x16(glm::vec2{abc.z, 0.0f})).x};
    };
    const glm::vec2 coord = (glm::vec2{n_dot_v, roughness} * static_cast<float>(size)) - 0.5f;
    const glm::vec2 base = glm::floor(coord);
    const glm::vec2 f = coord - base;
    const glm::vec3 bottom = glm::mix(texel(base.x, base.y), texel(base.x + 1.0f, base.y), f.x);
    const glm::vec3 top = glm::mix(texel(base.x, base.y + 1.0f), texel(base.x + 1.0f, base.y + 1.0f), f.x);
    return glm::mix(bottom, top, f.y);
}

// CPU copy of lighting.glsl's image_based_light() when the irradiance cube is `irradiance` and the specular cube is
// `radiance` everywhere (at every mip it reads, for the base and for the clear coat).
glm::vec3 ibl_reference(const MaterialParams& m, glm::vec3 n, glm::vec3 v, glm::vec3 irradiance, glm::vec3 radiance,
                        std::uint32_t lut_size)
{
    constexpr float kDielectricF0 = 0.04f;
    constexpr float kMinRoughness = 0.045f;
    const float n_dot_v = std::clamp(glm::dot(n, v), 1e-4f, 1.0f);
    const float roughness = std::clamp(m.roughness, kMinRoughness, 1.0f);
    const glm::vec3 f0 = glm::mix(glm::vec3{kDielectricF0}, m.albedo, m.metallic);
    const glm::vec3 ab = brdf_lut_sample_reference(n_dot_v, roughness, lut_size);
    const glm::vec3 single = (f0 * ab.x) + ab.y;
    const float missing = 1.0f - (ab.x + ab.y);
    const glm::vec3 f_average = f0 + ((1.0f - f0) / 21.0f);
    const glm::vec3 multiple = single * f_average / (1.0f - (missing * f_average)) * missing;
    const glm::vec3 diffuse = m.albedo * (1.0f - m.metallic) * (1.0f - single - multiple);
    const glm::vec3 base = (single * radiance) + ((multiple + diffuse) * irradiance);
    if (m.coat <= 0.0f) {
        return base;
    }
    const float coat_roughness = std::clamp(m.coat_roughness, kMinRoughness, 1.0f);
    const glm::vec3 coat_ab = brdf_lut_sample_reference(n_dot_v, coat_roughness, lut_size);
    const float coat_reflectance = m.coat * ((kDielectricF0 * coat_ab.x) + coat_ab.y);
    return (base * (1.0f - coat_reflectance)) + (coat_reflectance * radiance);
}

// CPU copy of brdf.glsl's fresnel_dielectric().
float fresnel_dielectric_reference(float cos_i, float ior)
{
    const float g2 = (ior * ior) - 1.0f + (cos_i * cos_i);
    if (g2 < 0.0f) {
        return 1.0f;
    }
    const float g = std::sqrt(g2);
    const float a = (g - cos_i) / (g + cos_i);
    const float b = ((cos_i * (g + cos_i)) - 1.0f) / ((cos_i * (g - cos_i)) + 1.0f);
    return 0.5f * a * a * (1.0f + (b * b));
}

constexpr float kTraceExtent = 3.0f;

constexpr float kTraceFade = 2.5f;

// CPU copy of lighting.glsl's bessel_i0_scaled() (same coefficients, evaluated by Horner's rule).
float bessel_i0_scaled_reference(float x)
{
    const auto horner = [](std::span<const float> coefficients, float t) {
        float sum = 0.0f;
        for (const float coefficient : std::views::reverse(coefficients)) {
            sum = (sum * t) + coefficient;
        }
        return sum;
    };
    if (x < 3.75f) {
        constexpr std::array kSmall{1.0f, 3.5156229f, 3.0899424f, 1.2067492f, 0.2659732f, 0.0360768f, 0.0045813f};
        return std::exp(-x) * horner(kSmall, (x / 3.75f) * (x / 3.75f));
    }
    constexpr std::array kLarge{0.39894228f, 0.01328592f, 0.00225319f, -0.00157565f, 0.00916281f,
                                -0.02057706f, 0.02635537f, -0.01647633f, 0.00392377f};
    return horner(kLarge, 3.75f / x) / std::sqrt(x);
}

// CPU copy of lighting.glsl's ring_transmittance(), with `pattern` as the map.
glm::vec3 ring_transmittance_reference(const TransmittancePattern& pattern, glm::vec3 centre, glm::vec3 toward,
                                       glm::vec3 l, float entry, float spread)
{
    constexpr float kRingSpreadDirectional = 32.0f;
    if (spread >= kRingSpreadDirectional) {
        return pattern.at(centre + (toward * entry), l);
    }
    const glm::vec3 across = glm::cross(l, toward);
    glm::vec3 sum{0.0f};
    float weights = 0.0f;
    for (int j = 0; j < 8; ++j) {
        const float phi = static_cast<float>(j) * (std::numbers::pi_v<float> / 4.0f);
        const float weight = std::exp(spread * (std::cos(phi) - 1.0f));
        sum += weight * pattern.at(centre + (((std::cos(phi) * toward) + (std::sin(phi) * across)) * entry), l);
        weights += weight;
    }
    return sum / weights;
}

} // namespace

glm::vec3 environment_reference(glm::vec3 dir)
{
    glm::vec3 radiance = sky_radiance_reference(dir);
    for (const PanelReference& panel : kPanelsReference) {
        radiance = glm::mix(radiance, panel.radiance, panel_coverage_reference(panel, dir));
    }
    return radiance;
}

glm::vec2 hammersley_reference(std::uint32_t i, std::uint32_t count)
{
    std::uint32_t bits = i; // reversed below, like GLSL's bitfieldReverse()
    bits = std::rotl(bits, 16);
    bits = ((bits & 0x55555555u) << 1u) | ((bits & 0xAAAAAAAAu) >> 1u);
    bits = ((bits & 0x33333333u) << 2u) | ((bits & 0xCCCCCCCCu) >> 2u);
    bits = ((bits & 0x0F0F0F0Fu) << 4u) | ((bits & 0xF0F0F0F0u) >> 4u);
    bits = ((bits & 0x00FF00FFu) << 8u) | ((bits & 0xFF00FF00u) >> 8u);
    return {static_cast<float>(i) / static_cast<float>(count), static_cast<float>(bits) * 2.3283064365386963e-10f};
}

glm::vec3 sample_ggx_reference(glm::vec2 xi, float alpha)
{
    const float phi = 2.0f * std::numbers::pi_v<float> * xi.x;
    const float cos_theta = std::sqrt((1.0f - xi.y) / (1.0f + (((alpha * alpha) - 1.0f) * xi.y)));
    const float sin_theta = std::sqrt(std::max(1.0f - (cos_theta * cos_theta), 0.0f));
    return {sin_theta * std::cos(phi), sin_theta * std::sin(phi), cos_theta};
}

glm::vec3 brdf_lut_reference(float n_dot_v, float roughness)
{
    constexpr std::uint32_t kSamples = 1024;
    const float alpha = roughness * roughness;
    const glm::vec3 v{std::sqrt(1.0f - (n_dot_v * n_dot_v)), 0.0f, n_dot_v};
    glm::vec3 abc{0.0f};
    for (std::uint32_t i = 0; i < kSamples; ++i) {
        const glm::vec3 h = sample_ggx_reference(hammersley_reference(i, kSamples), alpha);
        const float v_dot_h = glm::dot(v, h);
        const glm::vec3 l = (2.0f * v_dot_h * h) - v;
        if (l.z > 0.0f && h.z > 0.0f && v_dot_h > 0.0f) {
            const float weight = v_smith_reference(n_dot_v, l.z, alpha) * 4.0f * l.z * v_dot_h / h.z;
            const float fc = std::pow(1.0f - v_dot_h, 5.0f);
            abc += glm::vec3{1.0f - fc, fc, v_dot_h * std::pow(1.0f - v_dot_h, 6.0f)} * weight;
        }
    }
    return abc / static_cast<float>(kSamples);
}

glm::vec3 fallback_outward(glm::vec3 l)
{
    const glm::vec3 axis = std::abs(l.y) < 0.99f ? glm::vec3{0.0f, 1.0f, 0.0f} : glm::vec3{1.0f, 0.0f, 0.0f};
    return glm::normalize(glm::cross(l, axis));
}

float sphere_landing_reference(float b, float ior, float d)
{
    const float theta_i = std::asin(b);
    const float theta_t = std::asin(b / ior);
    const float deviation = 2.0f * (theta_i - theta_t);
    const float exit_angle = theta_i + std::numbers::pi_v<float> - (2.0f * theta_t);
    const float to_plane = std::cos(exit_angle) + d;
    if (to_plane <= 0.0f) {
        return b - (std::tan(theta_i - theta_t) * (std::cos(theta_i) + d));
    }
    if (std::cos(deviation) <= 0.05f) {
        return 1e6f;
    }
    return std::sin(exit_angle) - (std::tan(deviation) * to_plane);
}

glm::vec3 sun_occlusion_reference(const FrameData& frame, glm::vec3 position, glm::vec3 n, glm::vec3 l,
                                  const TransmittancePattern* pattern)
{
    const float receiver = glm::smoothstep(0.0f, 0.6f, n.y);
    if (receiver <= 0.0f) {
        return glm::vec3{1.0f};
    }
    glm::vec3 light{1.0f};
    const auto count = std::min(static_cast<std::size_t>(frame.shadow.y), kMaxSunOccluders);
    for (std::size_t i = 0; i < count; ++i) {
        const glm::vec4 sphere = frame.occluder_spheres[i];
        const glm::vec4 glass = frame.occluder_glass[i];
        const float radius = sphere.w;
        const glm::vec3 to_centre = glm::vec3{sphere} - position;
        const float d = glm::dot(to_centre, l);
        if (radius <= 0.0f || d <= 0.0f || glm::dot(to_centre, to_centre) <= radius * radius) {
            continue;
        }
        const glm::vec3 lateral = (d * l) - to_centre;
        const float rho = glm::length(lateral);
        const float blur = std::max(kSunSinRadius * d, frame.occluder_lens[i].x * radius);
        float covered = 0.0f;
        glm::vec3 refracted{0.0f};
        if (rho < kTraceExtent * radius) {
            const glm::vec3 outward =
                rho > 1e-6f * radius ? lateral / rho : fallback_outward(l);
            const float rho_r = rho / radius;
            const float blur_r = 0.5f * blur / radius;
            const float d_r = d / radius;
            const float step_b = 1.0f / static_cast<float>(kLensSamples);
            float previous = 0.0f;
            bool has_previous = true;
            const float straight_width = std::max(blur_r, 0.75f * step_b);
            for (int k = 0; k < kLensSamples; ++k) {
                const float b = (static_cast<float>(k) + 0.5f) * step_b;
                const float straight_offset = rho_r - b;
                if (std::abs(straight_offset) <= 4.0f * straight_width) {
                    covered += b * step_b / (straight_width * straight_width) *
                               std::exp(-straight_offset * straight_offset / (2.0f * straight_width * straight_width)) *
                               bessel_i0_scaled_reference(rho_r * b / (straight_width * straight_width));
                }
                const float landing = sphere_landing_reference(b, glass.a, d_r);
                if (landing > 1e5f) {
                    has_previous = false;
                    continue;
                }
                const float spacing = has_previous ? std::abs(landing - previous) : 0.0f;
                previous = landing;
                has_previous = true;
                const float ring = std::abs(landing);
                const float width = std::max(blur_r, 0.75f * spacing);
                const float offset = rho_r - ring;
                if (std::abs(offset) > 4.0f * width) {
                    continue;
                }
                const float fresnel = fresnel_dielectric_reference(std::sqrt(1.0f - (b * b)), glass.a);
                const float sin_t = b / glass.a;
                glm::vec3 transmitted = (1.0f - fresnel) * (1.0f - fresnel) *
                                        glm::pow(glm::vec3{glass}, glm::vec3{std::sqrt(1.0f - (sin_t * sin_t))});
                const float spread = rho_r * ring / (width * width);
                if (pattern != nullptr && frame.shadow.x > 0.0f) {
                    const float side = landing < 0.0f ? -1.0f : 1.0f;
                    transmitted *= ring_transmittance_reference(*pattern, glm::vec3{sphere}, outward * side, l,
                                                                b * radius, spread);
                }
                const float density = b * step_b / (width * width) *
                                      std::exp(-offset * offset / (2.0f * width * width)) *
                                      bessel_i0_scaled_reference(spread);
                refracted += transmitted * density;
            }
        }
        const float overshoot = std::max(covered, 1.0f);
        const float fade = 1.0f - glm::smoothstep(kTraceFade * radius, kTraceExtent * radius, rho);
        light *= glm::mix(glm::vec3{1.0f}, (1.0f - (covered / overshoot)) + (refracted / overshoot), fade);
    }
    return glm::mix(glm::vec3{1.0f}, light, receiver);
}

glm::vec3 lit_reference(const FrameData& frame, const MaterialParams& m, glm::vec3 position, glm::vec3 normal,
                        glm::vec3 radiance, const TransmittancePattern* pattern)
{
    const glm::vec3 n = glm::normalize(normal);
    const glm::vec3 v = glm::normalize(glm::vec3{frame.camera_position} - position);
    const glm::vec3 l{frame.sun_direction};
    const glm::vec3 direct = brdf_reference(m, n, v, l, kSunSinRadius) * glm::vec3{frame.sun_color} *
                             sun_occlusion_reference(frame, position, n, l, pattern);
    return direct + ibl_reference(m, n, v, kLitAmbient, radiance, kLitLutSize);
}

} // namespace kiln::render_tests
