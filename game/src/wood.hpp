#pragma once

// Wood species and the per-vertex / per-draw data of the wood material (game/shaders/wood.frag, HANDBOOK G-006).
// A wooden piece's mesh is painted with its species and grain once at load time (paint_wood()); draws pick the
// material returned by Renderer::add_material() for wood.frag and pass wood_params() for the per-draw seed and the
// varnish.

#include <kiln/render/mesh.hpp>

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <cmath>
#include <cstdint>

namespace taw {

enum class WoodSpecies : std::uint8_t {
    Maple,  // light, warm: the track
    Walnut, // dark brown: rails and blocks
    Cherry, // red-brown: moving pieces, so motion is readable before it is seen (GAME_DESIGN §8)
};

// The axis of the object's space that the grain runs along (usually the piece's longest).
enum class GrainAxis : std::uint8_t { X = 0, Y = 1, Z = 2 };

// Base albedo (linear) of a species' early wood; wood.frag darkens it towards late wood.
[[nodiscard]] constexpr glm::vec3 species_albedo(WoodSpecies species) noexcept
{
    switch (species) {
    case WoodSpecies::Maple:
        return {0.52f, 0.26f, 0.09f}; // sRGB ~(0.75, 0.55, 0.33)
    case WoodSpecies::Walnut:
        return {0.15f, 0.066f, 0.027f}; // sRGB ~(0.42, 0.29, 0.18)
    case WoodSpecies::Cherry:
        return {0.27f, 0.050f, 0.020f}; // sRGB ~(0.56, 0.25, 0.15): darker than maple, redder than walnut
    }
    return glm::vec3{0.5f};
}

// Seeds per plank in the vertex color: 6 bits (wood.frag combines them with the per-draw seed).
inline constexpr std::uint32_t kPlankSeeds = 64;

// The vertex color wood.frag expects: rgb = the species' albedo, alpha = grain axis (bits 0-1) | plank seed << 2.
[[nodiscard]] inline std::uint32_t wood_vertex_color(WoodSpecies species, GrainAxis axis, std::uint32_t plank_seed)
{
    const std::uint32_t packed = static_cast<std::uint32_t>(axis) | ((plank_seed % kPlankSeeds) << 2U);
    return kiln::pack_rgba8(glm::vec4{species_albedo(species), static_cast<float>(packed) / 255.0f});
}

// Paints every vertex of `mesh` as one plank. wood.frag generates the grain in object space along `axis`; a piece
// turned about +Y by `grain_yaw` radians (a rail at an angle, merged into the level mesh in level space) turns its grain
// with it: the vertex uv carries (cos, sin) of the yaw, so wood.frag turns the position back before it picks the axis.
inline void paint_wood(kiln::MeshData& mesh, WoodSpecies species, GrainAxis axis, std::uint32_t plank_seed,
                       float grain_yaw = 0.0f)
{
    const std::uint32_t color = wood_vertex_color(species, axis, plank_seed);
    const glm::vec2 yaw{std::cos(grain_yaw), std::sin(grain_yaw)};
    for (kiln::Vertex& vertex : mesh.vertices) {
        vertex.color = color;
        vertex.uv = yaw;
    }
}

// Varnish: a clear coat (lighting.glsl). Strength 0..1 and perceptual roughness. Satin: a gloss finish mirrored the sun
// and the sky so strongly that the grain vanished under it. wood.frag varies both with the grain.
struct WoodFinish {
    float varnish = 0.75f;
    float varnish_roughness = 0.28f;
};

// MeshDraw::params / MeshRenderer::params for a wood draw: `draw_seed` (< 2^24, exact as a float) makes draws that
// share a mesh look different.
[[nodiscard]] constexpr glm::vec4 wood_params(std::uint32_t draw_seed, const WoodFinish& finish = {}) noexcept
{
    return {static_cast<float>(draw_seed & 0xffffffU), finish.varnish, finish.varnish_roughness, 0.0f};
}

} // namespace taw
