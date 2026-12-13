#pragma once

// A glass marble's look from a 32-bit seed (HANDBOOK G-007): swirl ribbons (count, palette colors, twist, thickness),
// glass tint and a milky core. glass.frag decodes the same look from the seed in MeshDraw::params
// (game/shaders/marble_look.glsl); this CPU mirror serves logs and the self tests, which check the two agree.

#include "hash.hpp"

#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <array>
#include <cstdint>
#include <string_view>

namespace taw {

struct MarblePalette {
    std::string_view name;
    std::array<glm::vec3, 3> colors; // linear
};

// Same order and values as kPalettes in marble_look.glsl.
inline constexpr std::array<MarblePalette, 8> kMarblePalettes{{
    {.name = "fire", .colors = {{{0.80f, 0.06f, 0.02f}, {0.95f, 0.35f, 0.02f}, {0.95f, 0.75f, 0.10f}}}},
    {.name = "ocean", .colors = {{{0.02f, 0.10f, 0.60f}, {0.02f, 0.45f, 0.50f}, {0.85f, 0.90f, 0.95f}}}},
    {.name = "forest", .colors = {{{0.05f, 0.40f, 0.06f}, {0.40f, 0.75f, 0.05f}, {0.90f, 0.85f, 0.60f}}}},
    {.name = "candy", .colors = {{{0.90f, 0.25f, 0.45f}, {0.95f, 0.92f, 0.95f}, {0.25f, 0.55f, 0.95f}}}},
    {.name = "galaxy", .colors = {{{0.35f, 0.05f, 0.65f}, {0.03f, 0.05f, 0.45f}, {0.95f, 0.70f, 0.15f}}}},
    {.name = "classic", .colors = {{{0.80f, 0.04f, 0.04f}, {0.95f, 0.95f, 0.95f}, {0.04f, 0.12f, 0.75f}}}},
    {.name = "earth", .colors = {{{0.35f, 0.15f, 0.05f}, {0.75f, 0.50f, 0.10f}, {0.90f, 0.82f, 0.65f}}}},
    {.name = "mint", .colors = {{{0.30f, 0.85f, 0.60f}, {0.95f, 0.97f, 0.95f}, {0.02f, 0.45f, 0.25f}}}},
}};

struct MarbleTint {
    std::string_view name;
    glm::vec3 transmittance; // light left after one diameter
};

// Same order and values as kTints in marble_look.glsl.
inline constexpr std::array<MarbleTint, 4> kMarbleTints{{
    {.name = "clear", .transmittance = {0.97f, 0.98f, 0.97f}},
    {.name = "sea green", .transmittance = {0.80f, 0.95f, 0.85f}},
    {.name = "pale blue", .transmittance = {0.82f, 0.90f, 0.98f}},
    {.name = "amber", .transmittance = {0.98f, 0.88f, 0.70f}},
}};

struct MarbleLook {
    std::uint32_t seed = 0;
    std::uint32_t ribbons = 2;   // 2..4
    std::uint32_t palette = 0;   // index into kMarblePalettes
    float twist = 0.0f;          // radians per unit of height (object space, radius 1)
    float thickness = 0.05f;     // vane half thickness at the axis, object units
    float reach = 0.5f;          // vanes' radial extent (object units): clear glass shows outside it
    float angle = 0.0f;          // first vane's angle about the axis, radians
    std::uint32_t tint = 0;      // index into kMarbleTints
    float core = 0.0f;           // milky core density, 0..0.6
};

[[nodiscard]] constexpr MarbleLook marble_look(std::uint32_t seed) noexcept
{
    const auto index = [](float h, std::uint32_t count) {
        const auto i = static_cast<std::uint32_t>(h * static_cast<float>(count));
        return i < count ? i : count - 1;
    };
    return MarbleLook{
        .seed = seed,
        .ribbons = 2 + index(hash01(seed, 1), 3),
        .palette = index(hash01(seed, 2), static_cast<std::uint32_t>(kMarblePalettes.size())),
        .twist = glsl_mix(-3.0f, 3.0f, hash01(seed, 3)),
        .thickness = glsl_mix(0.025f, 0.07f, hash01(seed, 4)),
        .reach = glsl_mix(0.35f, 0.65f, hash01(seed, 8)),
        .angle = 6.2831853f * hash01(seed, 5),
        .tint = index(hash01(seed, 6), static_cast<std::uint32_t>(kMarbleTints.size())),
        .core = glsl_mix(0.0f, 0.6f, hash01(seed, 7)),
    };
}

// The average colour of a look's swirl ribbons, weighted towards the first two (the third is usually pale):
// what the marble's reflection proxy shows inside the ball (SunOccluder::contents), so it reads as this
// marble rather than clear glass. No orientation: the proxy can't show the ribbons themselves.
[[nodiscard]] constexpr glm::vec3 marble_contents(const MarbleLook& look) noexcept
{
    const std::array<glm::vec3, 3>& colors = kMarblePalettes[look.palette].colors;
    return (0.5f * colors[0]) + (0.35f * colors[1]) + (0.15f * colors[2]);
}

// Seeds travel through MeshDraw::params.x as a float: exact up to 2^24.
inline constexpr std::uint32_t kMaxMarbleSeed = (1U << 24U) - 1U;

// glass.frag's index of refraction for soda-lime glass.
inline constexpr float kGlassIor = 1.5f;

// MeshDraw::params / MeshRenderer::params for glass.frag: x = seed, y = index of refraction, z = look strength
// (1 = the seeded swirl, core and tint; 0 = clear, non-absorbing glass), w = debug output (0 = shaded; 1 = the decoded
// look as (ribbons, twist, thickness, palette), for the self tests).
[[nodiscard]] constexpr glm::vec4 glass_params(std::uint32_t seed, float ior = kGlassIor, float look_strength = 1.0f,
                                               float debug = 0.0f) noexcept
{
    return {static_cast<float>(seed & kMaxMarbleSeed), ior, look_strength, debug};
}

} // namespace taw
