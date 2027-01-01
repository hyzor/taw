#include "pickup.hpp"

#include "marble.hpp"

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <utility>

namespace taw {
namespace {

constexpr std::size_t kPoints = 10;        // round its outline: tips and notches by turns, a tip at the top
constexpr float kNotchRadius = 0.19f;      // m: deeper notches than a flag's star would make the arms thin from the side
constexpr float kHalfDepth = 0.15f;        // m, at its middle
constexpr float kBevel = 0.009f;           // m, from an edge to where its facets are flat
constexpr float kBulge = 0.9f;             // 1/m: shades its facets as if they curved this much, so that glints sweep over them

// A facet's corners moved in by kBevel from its sides, where its flat part ends.
std::array<glm::vec3, 3> inset(const std::array<glm::vec3, 3>& corners) noexcept
{
    const float doubled_area = glm::length(glm::cross(corners[1] - corners[0], corners[2] - corners[0]));
    std::array<glm::vec3, 3> moved{};
    for (std::size_t i = 0; i < 3; ++i) {
        const glm::vec3 to_next = corners[(i + 1) % 3] - corners[i];
        const glm::vec3 to_last = corners[(i + 2) % 3] - corners[i];
        moved[i] = corners[i] + ((glm::length(to_last) * to_next) + (glm::length(to_next) * to_last)) * (kBevel / doubled_area);
    }
    return moved;
}

} // namespace

kiln::MeshData build_star()
{
    // Ten facets a side, from its raised middle out to the outline, so each mirrors something else and they flash in turn
    // as it spins. A bevel's corners keep their own facet's normals, so it shades as if rounded: a bright line along each edge.
    const auto outline = [](std::size_t k) {
        const float angle = std::numbers::pi_v<float> * (0.5f + (static_cast<float>(k) / 5.0f));
        const float radius = k % 2 == 0 ? kStarRadius : kNotchRadius;
        return glm::vec3{radius * std::cos(angle), radius * std::sin(angle), 0.0f};
    };
    kiln::MeshData mesh;
    for (const float facing : {1.0f, -1.0f}) {
        for (std::size_t k = 0; k < kPoints; ++k) {
            const std::array<glm::vec3, 3> corners{glm::vec3{0.0f, 0.0f, facing * kHalfDepth}, outline(k), outline(k + 1)};
            const glm::vec3 normal = facing * glm::normalize(glm::cross(corners[1] - corners[0], corners[2] - corners[0]));
            const glm::vec3 middle = (corners[0] + corners[1] + corners[2]) / 3.0f;
            for (const glm::vec3& corner : inset(corners)) {
                mesh.vertices.push_back({.position = corner, .normal = glm::normalize(normal + (kBulge * (corner - middle)))});
            }
        }
    }
    // Every face of a star is seen from its middle, which tells which way round it goes.
    const auto triangle = [&](std::uint32_t a, std::uint32_t b, std::uint32_t c) {
        const glm::vec3& at = mesh.vertices[a].position;
        const glm::vec3 out = glm::cross(mesh.vertices[b].position - at, mesh.vertices[c].position - at);
        if (glm::dot(out, at) < 0.0f) {
            std::swap(b, c);
        }
        mesh.indices.insert(mesh.indices.end(), {a, b, c});
    };
    const auto quad = [&](std::uint32_t a, std::uint32_t b, std::uint32_t c, std::uint32_t d) {
        triangle(a, b, c);
        triangle(a, c, d);
    };
    // Corner 0 of facet k is at the middle, 1 at point k of the outline and 2 at the next.
    const auto at = [](std::size_t side, std::size_t k, std::uint32_t corner) {
        return static_cast<std::uint32_t>(3 * ((side * kPoints) + (k % kPoints))) + corner;
    };
    for (std::size_t k = 0; k < kPoints; ++k) {
        for (std::size_t side = 0; side < 2; ++side) {
            triangle(at(side, k, 0), at(side, k, 1), at(side, k, 2));
            quad(at(side, k, 0), at(side, k, 2), at(side, k + 1, 1), at(side, k + 1, 0)); // the edge to the next facet
            if (k >= 1 && k + 1 < kPoints) {
                triangle(at(side, 0, 0), at(side, k, 0), at(side, k + 1, 0)); // the middle
            }
        }
        quad(at(0, k, 1), at(0, k, 2), at(1, k, 2), at(1, k, 1));             // the outline's edge
        quad(at(0, k, 2), at(0, k + 1, 1), at(1, k + 1, 1), at(1, k, 2));     // and its corner
    }
    return mesh;
}

kiln::Transform pickup_pose(const Pickup& pickup, std::size_t index, double seconds) noexcept
{
    constexpr double kTurn = 1.8; // rad/s
    constexpr double kBob = 2.4;  // rad/s
    constexpr float kBobHeight = 0.06f;
    const double apart = 0.9 * static_cast<double>(index);
    const auto turned = static_cast<float>(std::fmod((seconds * kTurn) + apart, 2.0 * std::numbers::pi));
    const auto lift = static_cast<float>(std::sin((seconds * kBob) + apart));
    return {.position = pickup.position + glm::vec3{0.0f, kBobHeight * lift, 0.0f},
            .rotation = glm::angleAxis(turned, glm::vec3{0.0f, 1.0f, 0.0f})};
}

bool takes_pickup(const Pickup& pickup, const glm::vec3& from, const glm::vec3& to) noexcept
{
    const glm::vec3 way = to - from;
    const float length = glm::dot(way, way);
    const float nearest = length > 0.0f ? std::clamp(glm::dot(pickup.position - from, way) / length, 0.0f, 1.0f) : 0.0f;
    return glm::distance(from + (way * nearest), pickup.position) <= kMarbleRadius + kPickupReach;
}

} // namespace taw
