#pragma once

// Wood species and the per-vertex / per-draw data of the wood material (game/shaders/wood.frag, HANDBOOK G-006).
// A wooden piece's mesh is painted with its species and grain once at load time (paint_wood()); draws pick the
// material returned by Renderer::add_material() for wood.frag and pass wood_params() for the per-draw seed and the
// varnish.

#include <kiln/render/mesh.hpp>

#include <glm/geometric.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>

namespace taw {

enum class WoodSpecies : std::uint8_t {
    Maple,  // light, warm: the track
    Walnut, // dark brown: rails and blocks
    Cherry, // red-brown: moving pieces, so motion is readable before it is seen (GAME_DESIGN §8)
};

// The axis of the object's space that the grain runs along (usually the piece's longest). Bent: along a board bent round a
// curve, whose vertices say in their uv where they are on it, in metres: back along it, and to the right.
enum class GrainAxis : std::uint8_t { X = 0, Y = 1, Z = 2, Bent = 3 };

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

// The sides on which a plank meets a neighbour at the same height, so their bevels form a groove (game/shaders/groove.glsl
// darkens it). Along the grain and across it, towards the negative and positive level axis. `bank` (radians, up to a
// quarter turn) turns the plank about its grain, positive raising its side towards the positive axis. Only for planks
// with the grain along X or Z and no yaw.
// `across` and `along` give a point's place on the plank from its position in the painted mesh's space, as dot products:
// -1 on the low edge, 1 on the high one. wood.frag draws joints finer than a pixel from it.
struct PlankSeams {
    bool across_low = false;
    bool across_high = false;
    bool along_low = false;
    bool along_high = false;
    float bank = 0.0f;
    glm::vec3 across{0.0f};
    glm::vec3 along{0.0f};

    [[nodiscard]] bool any() const noexcept { return across_low || across_high || along_low || along_high; }
};

// What wood.frag reads the seams from, added to the uv: 4 times a whole number per component, so the place on the plank
// (-1..1) can be told apart. Each number is 1 + low side (bit 0), high side (bit 1) and half of the bank's 10 bits; small
// enough that interpolation keeps the place to 1/30000 of the plank.
[[nodiscard]] inline glm::vec2 seam_offset(const PlankSeams& seams) noexcept
{
    const float turn = std::clamp((seams.bank / std::numbers::pi_v<float>) + 0.5f, 0.0f, 1.0f);
    const auto bank = static_cast<std::uint32_t>(std::lround(turn * 1022.0f)); // even, so no bank is exact
    const std::uint32_t across = (seams.across_low ? 1U : 0U) | (seams.across_high ? 2U : 0U) | ((bank >> 5U) << 2U);
    const std::uint32_t along = (seams.along_low ? 1U : 0U) | (seams.along_high ? 2U : 0U) | ((bank & 31U) << 2U);
    return 4.0f * glm::vec2{static_cast<float>(across + 1U), static_cast<float>(along + 1U)};
}

// Paints every vertex of `mesh` as one plank. wood.frag generates the grain in object space along `axis`; a piece
// turned about +Y by `grain_yaw` radians (a rail at an angle, merged into the level mesh in level space) turns its grain
// with it: the vertex uv carries (cos, sin) of the yaw, so wood.frag turns the position back before it picks the axis.
// A plank with seams has no yaw; its uv carries them and the place on the plank instead. A bent board keeps its uv.
inline void paint_wood(kiln::MeshData& mesh, WoodSpecies species, GrainAxis axis, std::uint32_t plank_seed,
                       float grain_yaw = 0.0f, const PlankSeams& seams = {})
{
    const std::uint32_t color = wood_vertex_color(species, axis, plank_seed);
    const glm::vec2 yaw{std::cos(grain_yaw), std::sin(grain_yaw)};
    const bool seamed = seams.any();
    const glm::vec2 offset = seam_offset(seams);
    for (kiln::Vertex& vertex : mesh.vertices) {
        vertex.color = color;
        if (axis == GrainAxis::Bent) {
            continue;
        }
        vertex.uv = seamed ? offset + glm::vec2{glm::dot(vertex.position, seams.across),
                                                glm::dot(vertex.position, seams.along)}
                           : yaw;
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
