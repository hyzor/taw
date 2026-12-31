#include "bumper.hpp"

#include "marble.hpp"

#include <kiln/procgen/cylinder.hpp>
#include <kiln/procgen/mesh_merge.hpp>

#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <numbers>
#include <span>

namespace taw {
namespace {

constexpr std::uint32_t kSegments = 48; // around the axis

// Turns a profile, `points` as (radius, height) from the bottom of the outside up and in to the axis, round +Y. Where the profile bends by
// less than 45 degrees it is smooth, else an edge.
void turn(kiln::MeshData& mesh, std::span<const glm::vec2> points)
{
    const auto out = [&](std::size_t i) { // of the piece from point i to the next
        const glm::vec2 along = glm::normalize(points[i + 1] - points[i]);
        return glm::vec2{along.y, -along.x};
    };
    const auto smooth = [&](std::size_t i, std::size_t neighbour) {
        const glm::vec2 own = out(i);
        const glm::vec2 other = out(neighbour);
        return glm::dot(own, other) > 0.7f ? glm::normalize(own + other) : own;
    };
    for (std::size_t i = 0; i + 1 < points.size(); ++i) {
        const std::array<glm::vec2, 2> normals{i > 0 ? smooth(i, i - 1) : out(i), i + 2 < points.size() ? smooth(i, i + 1) : out(i)};
        const auto first = static_cast<std::uint32_t>(mesh.vertices.size());
        for (std::uint32_t k = 0; k <= kSegments; ++k) {
            const float angle = 2.0f * std::numbers::pi_v<float> * static_cast<float>(k) / static_cast<float>(kSegments);
            const glm::vec2 round{std::cos(angle), std::sin(angle)};
            for (std::size_t end = 0; end < 2; ++end) {
                const glm::vec2 at = points[i + end];
                const glm::vec2 normal = normals.at(end);
                mesh.vertices.push_back({.position = {at.x * round.x, at.y, at.x * round.y},
                                         .normal = {normal.x * round.x, normal.y, normal.x * round.y}});
            }
        }
        for (std::uint32_t k = 0; k < kSegments; ++k) {
            const std::uint32_t low = first + (2 * k);
            mesh.indices.insert(mesh.indices.end(), {low, low + 1, low + 2, low + 2, low + 1, low + 3});
        }
    }
}

// A ring of round wire: `middle` is (radius, height) of the wire's axis.
void turn_ring(kiln::MeshData& mesh, const glm::vec2& middle, float thickness)
{
    constexpr int kSteps = 12;
    std::array<glm::vec2, kSteps + 1> round{};
    for (int i = 0; i <= kSteps; ++i) { // from the inside, down and out
        const float angle = std::numbers::pi_v<float> * (1.0f + (2.0f * static_cast<float>(i) / kSteps));
        round.at(static_cast<std::size_t>(i)) = middle + (thickness * glm::vec2{std::cos(angle), std::sin(angle)});
    }
    turn(mesh, round);
}

} // namespace

BumperGeometry build_bumper(const Bumper& bumper)
{
    const float r = bumper.radius;
    BumperGeometry built{.shape = {.kind = CollisionShape::Kind::Cylinder,
                                   .centre = bumper.position + glm::vec3{0.0f, 0.5f * kBumperHeight, 0.0f},
                                   .radius = r,
                                   .half_height = 0.5f * kBumperHeight,
                                   .convex_radius = kPegRimRadius}};
    const auto turned = [](kiln::MeshData& to, std::initializer_list<glm::vec2> profile) {
        turn(to, std::span<const glm::vec2>{profile.begin(), profile.size()});
    };
    // The black foot slopes up to the post, between a brass edge and a brass collar.
    const float post = 0.43f * r;
    constexpr float kBezel = 0.665f; // where the lamp's housing begins
    turned(built.brass, {{r - 0.02f, 0.0f}, {r - 0.012f, 0.008f}, {r - 0.012f, 0.042f}, {r - 0.02f, 0.05f}, {r - 0.05f, 0.05f}});
    turned(built.black, {{r - 0.05f, 0.045f}, {r - 0.055f, 0.052f}, {post + 0.09f, 0.075f}, {post + 0.05f, 0.09f}, {post, 0.11f}});
    turn_ring(built.brass, {post + 0.004f, 0.115f}, 0.02f);
    turned(built.black, {{post, 0.1f}, {post, kBezel}});
    turn_ring(built.brass, {post + 0.002f, kBezel - 0.02f}, 0.016f);
    // The ring is an open one, hung from the housing on four rods.
    constexpr float kWire = 0.05f;
    turn_ring(built.ring, {r - kWire, kMarbleRadius}, kWire);
    for (int i = 0; i < 4; ++i) {
        const float angle = std::numbers::pi_v<float> * (0.25f + (0.5f * static_cast<float>(i)));
        kiln::procgen::append(built.brass,
                              kiln::procgen::cylinder({.radius = 0.021f, .height = 0.18f, .rim_radius = 0.004f, .segments = 16, .rim_segments = 1}),
                              glm::translate(glm::mat4{1.0f}, {(r - 0.075f) * std::cos(angle), 0.585f, (r - 0.075f) * std::sin(angle)}));
    }
    const float rim = r - 0.03f;
    turned(built.black, {{0.0f, kBezel + 0.002f}, {rim - 0.04f, kBezel + 0.002f}}); // the housing's underside
    turned(built.brass, {{rim - 0.045f, kBezel}, {rim - 0.008f, kBezel}, {rim, kBezel + 0.008f}, {rim, kBezel + 0.052f},
                         {rim - 0.008f, kBezel + 0.06f}, {rim - 0.03f, kBezel + 0.06f}, {rim - 0.036f, kBezel + 0.045f}});
    // A quarter of an ellipse, up to the bumper's height.
    const float glass = rim - 0.032f;
    constexpr float kGlassFrom = kBezel + 0.045f;
    constexpr int kSteps = 10;
    std::array<glm::vec2, kSteps + 1> dome{};
    for (int i = 0; i <= kSteps; ++i) {
        const float angle = 0.5f * std::numbers::pi_v<float> * static_cast<float>(i) / kSteps;
        dome.at(static_cast<std::size_t>(i)) = {i == kSteps ? 0.0f : glass * std::cos(angle),
                                                kGlassFrom + ((kBumperHeight - kGlassFrom) * std::sin(angle))};
    }
    turn(built.lamp, dome);
    return built;
}

std::optional<std::size_t> kick_off_bumpers(kiln::physics::World& world, kiln::physics::BodyId marble,
                                            const glm::vec3& velocity_before, std::span<const Bumper> bumpers, float strength)
{
    // Against the post, or bounced off it within the step: then it is already a little way off.
    constexpr float kAgainst = 0.005f;  // m
    constexpr float kBounced = 0.05f;   // m
    constexpr float kPushedOff = 0.1f;  // m/s: more than the push, the brake or a slope does in a step
    const glm::vec3 centre = world.position(marble);
    const glm::vec2 before{velocity_before.x, velocity_before.z};
    std::optional<std::size_t> kicked;
    for (std::size_t i = 0; i < bumpers.size(); ++i) {
        const Bumper& bumper = bumpers[i];
        const float height = centre.y - bumper.position.y;
        const glm::vec2 from_axis{centre.x - bumper.position.x, centre.z - bumper.position.z};
        const float distance = glm::length(from_axis);
        const float gap = distance - bumper.radius - kMarbleRadius;
        if (gap > kBounced || distance < 1e-3f || height < 0.0f || height > kBumperHeight) {
            continue;
        }
        const glm::vec2 out = from_axis / distance;
        const glm::vec3 velocity = world.linear_velocity(marble);
        const glm::vec2 level{velocity.x, velocity.z};
        const float away = glm::dot(level, out);
        const float came = glm::dot(before, out);
        // Leaving already, or resting against it: a touch is a marble that was coming.
        if (came >= -1e-3f || (gap > kAgainst && away - came < kPushedOff)) {
            continue;
        }
        const float kick = bumper.kick * strength;
        const float off = std::max(away, kick);
        glm::vec2 along = level - (away * out);
        const float most = std::max(glm::length(before), kBumperMostKicks * kick);
        const float along_most = std::sqrt(std::max((most * most) - (off * off), 0.0f));
        if (const float speed = glm::length(along); speed > along_most) {
            along *= along_most / speed;
        }
        const glm::vec2 thrown = (off * out) + along;
        // A marble that rolls into the post climbs it by its spin: without this the next kicks throw it over the top.
        const float up = std::min(velocity.y, std::max(velocity_before.y, 0.0f));
        world.set_linear_velocity(marble, {thrown.x, up, thrown.y});
        // Rolling without slipping: the spin is up x velocity over the radius. What it spins like a top stays.
        world.set_angular_velocity(marble, {thrown.y / kMarbleRadius, world.angular_velocity(marble).y,
                                            -thrown.x / kMarbleRadius});
        kicked = i;
    }
    return kicked;
}

} // namespace taw
