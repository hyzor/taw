#pragma once

// Taw's metals (PLAN Step 10.2d, HANDBOOK G-029): turned steel for pegs, brass for fittings. Drawn by
// game/shaders/metal.frag on Kiln's conductor model (brdf.glsl: anisotropic GGX, F82-tint Fresnel). Each preset's
// Fresnel comes from the metal's measured complex index of refraction n + ik at three wavelengths standing for R, G
// and B: its reflectance at normal incidence (F0) and its tint at 82° over Schlick's curve (Hoffman 2019). metal.frag
// holds the same numbers as constants; the self tests check them against the exact conductor Fresnel of these indices
// and against the shader.

#include "wood.hpp"

#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <array>
#include <cstdint>
#include <string_view>

namespace taw {

enum class MetalKind : std::uint8_t { Steel = 0, Brass = 1 };

// A complex index of refraction n + ik per channel (R ≈ 650 nm, G ≈ 550 nm, B ≈ 450 nm).
struct ComplexIor {
    glm::vec3 n{1.0f};
    glm::vec3 k{0.0f};
};

struct MetalPreset {
    std::string_view name;
    ComplexIor ior;     // measured
    glm::vec3 f0;       // derived from `ior` (metal_fresnel_from_ior()), as metal.frag has it
    glm::vec3 f82_tint; // likewise
};

// Steel: iron's optical constants (Johnson and Christy 1974), the bulk of a plain carbon or stainless steel's
// reflectance; polished, it is a neutral grey that darkens a little towards grazing. Brass: Cu-Zn (Querry 1985), warm
// yellow, bluer at grazing.
inline constexpr std::array<MetalPreset, 2> kMetalPresets{{
    {.name = "steel",
     .ior = {.n = {2.9114f, 2.9497f, 2.5845f}, .k = {3.0893f, 2.9318f, 2.7670f}},
     .f0 = {0.5312f, 0.5124f, 0.4958f},
     .f82_tint = {0.7656f, 0.7651f, 0.7978f}},
    {.name = "brass",
     .ior = {.n = {0.444f, 0.527f, 1.094f}, .k = {3.695f, 2.765f, 1.829f}},
     // Brass's blue reflectance happens to lie near log10(e); it is a measurement, not that constant.
     // NOLINTNEXTLINE(modernize-use-std-numbers)
     .f0 = {0.8872f, 0.7887f, 0.4339f},
     .f82_tint = {0.9561f, 0.9737f, 1.0210f}},
}};

[[nodiscard]] constexpr const MetalPreset& metal_preset(MetalKind kind) noexcept
{
    return kMetalPresets[static_cast<std::size_t>(kind)];
}

// The exact reflectance of unpolarized light from air onto a conductor of index n + ik at incidence cosine
// `cos_i` (per channel).
[[nodiscard]] glm::vec3 conductor_reflectance(const ComplexIor& ior, float cos_i) noexcept;

// F0 and the F82 tint from a complex index: reflectance at normal incidence, and the reflectance at cos = 1/7 over
// Schlick's curve there.
struct MetalFresnel {
    glm::vec3 f0{0.0f};
    glm::vec3 f82_tint{1.0f};
};
[[nodiscard]] MetalFresnel metal_fresnel_from_ior(const ComplexIor& ior) noexcept;

// How a piece is finished: perceptual roughness across the tool marks and how strongly the marks stretch the
// highlight (0 = polished evenly, up to 1). Turned: the marks run around the piece's local Y axis (a lathe), so the
// highlight stretches along the profile (up and down the side of a peg, out from the centre on its cap).
// `tone` scales F0 (the draw's color): 1 is the clean metal, below 1 darkened by a thin oxide skin, as on carbon or
// tool steel that isn't freshly polished.
struct MetalFinish {
    float roughness = 0.12f;
    float anisotropy = 0.4f;
    float tone = 1.0f;
};

// The floor metal.frag's reflections see below a piece (HANDBOOK A-054): maple at wood.frag's average over its rings.
inline constexpr glm::vec3 kFloorAlbedo = species_albedo(WoodSpecies::Maple) * 0.9f;
// How far from a piece its reflections see the floor (beyond, they fade to the sky; HANDBOOK G-033, G-034). The
// floor proxy is a flat colour without the planks' grain, so it reads as a tan tint more than a reflection: a
// stopgap until screen-space reflections (PLAN 10.2f) show the real floor.
inline constexpr float kFloorReach = 1.0f;

// MeshRenderer::params for a metal draw: kind, anisotropy, a per-draw `seed` (< 2^24, exact as a float) for the tool
// marks, and how far the floor through the object's origin reaches (0 = no floor in its reflections); the roughness
// goes in MeshRenderer::roughness.
[[nodiscard]] constexpr glm::vec4 metal_params(MetalKind kind, std::uint32_t seed, const MetalFinish& finish,
                                               float floor_reach = kFloorReach) noexcept
{
    return {static_cast<float>(kind), finish.anisotropy, static_cast<float>(seed & 0xffffffU), floor_reach};
}

} // namespace taw
