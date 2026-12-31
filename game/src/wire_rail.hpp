#pragma once

// Rails of two polished steel wires, as in a pinball machine: the marble rolls along between them, resting on both. They
// carry it down ramps, round curves and down spirals, leaning into every curve, and hold it on; a peg stops it, these
// guide it.

#include "marble.hpp"

#include <kiln/physics/physics.hpp>
#include <kiln/render/mesh.hpp>

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include <array>
#include <cstddef>
#include <expected>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace taw {

inline constexpr float kWireRadius = 0.06f; // m
// Between the wires' middles: the marble sits 9 cm deep, so it takes twice its weight sideways to lift it out.
inline constexpr float kWireGauge = 0.76f;
// The funnel a rail starts with: wide enough to catch the marble anywhere on ordinary track, whose boards go on under it.
// m, how long it is: a shorter one, with steeper sides, would brake what it catches
inline constexpr float kWireMouth = 3.2f;
// Further than this the marble's lowest point leaves the space between the wires, where ground_contact() looks for it.
inline constexpr float kMaxWireBank = 28.0f; // degrees

// A part of a rail's way seen from above: straight on, or an arc.
struct WireLeg {
    float length = 4.0f; // m, along its middle
    float angle = 0.0f;  // degrees, how far it turns to the right or, negative, to the left
};

struct WireRail {
    // Where the middle of the marble's track starts: the surface it comes rolling in on.
    glm::vec3 position{0.0f};
    float yaw = 0.0f;  // degrees about +Y, from forward to the left
    float drop = 1.0f; // from end to end; it starts and ends level
    float bank = 20.0f; // degrees, how far it leans into its arcs
    float mouth = 2.4f; // m, across the funnel at its start; 0: none
    std::vector<WireLeg> legs;
};

[[nodiscard]] float wire_length(const WireRail& rail) noexcept;

// A place on a rail, `along` metres from its start.
struct WirePlace {
    glm::vec3 position{0.0f}; // the marble's lowest point there, were it level
    glm::vec3 right{1.0f, 0.0f, 0.0f}; // across the rail, leaning with it
    glm::vec3 up{0.0f, 1.0f, 0.0f};
};
[[nodiscard]] WirePlace wire_place(const WireRail& rail, float along) noexcept;
// The place on it nearest to `point`, metres from its start.
[[nodiscard]] float nearest_along_wire(const WireRail& rail, const glm::vec3& point) noexcept;

// What is left of a push while the marble, its middle at `marble`, lies between a rail's wires: only along them. Steering
// would roll it up and over one of them, and a rail is there to guide.
[[nodiscard]] glm::vec2 guided_push(std::span<const WireRail> rails, const glm::vec3& marble,
                                    const glm::vec2& push) noexcept;
// How far the marble lying there is from the nearest tie under the wires, metres along them; none when it doesn't.
[[nodiscard]] std::optional<float> tie_distance(std::span<const WireRail> rails, const glm::vec3& marble) noexcept;
// Whether it lies there.
[[nodiscard]] bool on_wires(std::span<const WireRail> rails, const glm::vec3& marble) noexcept;

// The marble touching a rail behind its funnel, be it on both wires, on top of only one or against one's side: there ground_contact()
// may find nothing under it, and on_wires() says no, but it rolls on steel all the same.
struct WireTouch {
    glm::vec3 normal{0.0f, 1.0f, 0.0f}; // from the wire it is nearest to towards the marble
    float tie = 0.0f;                   // as tie_distance()
};
[[nodiscard]] std::optional<WireTouch> wire_touch(std::span<const WireRail> rails, const glm::vec3& marble) noexcept;

// Whether `push` (what an impact changed the marble's velocity by) came from a rail: the marble's middle is within `slack` of
// touching one, anywhere along it, its ends, its funnel or the posts that stands on, and is pushed away from what it touches
// (the cosine between the two at least `facing`).
[[nodiscard]] bool hits_wire(std::span<const WireRail> rails, const glm::vec3& marble, const glm::vec3& push, float slack,
                             float facing) noexcept;

// Both wires and the ties under them, in level space.
[[nodiscard]] kiln::MeshData wire_mesh(const WireRail& rail);

// As smooth as the pegs, but the marble settles between the wires at once. A bounce would throw it off them, too: where one
// straight part of a wire meets the next, the contact with the edge ahead counts as a hit at the marble's full speed.
inline constexpr kiln::physics::BodyMaterial kWireMaterial{.friction = 0.3f, .deadening = true};

// The rails' collision shapes, rail after rail, as add_wire_body() adds them.
struct WireShapes {
    std::vector<kiln::physics::Shape> shapes;
    std::vector<std::array<glm::vec3, 8>> strips;  // what the hulls among them point to
    std::vector<std::size_t> first;                // of each rail
};
[[nodiscard]] WireShapes wire_shapes(std::span<const WireRail> rails);

// Adds the rails to `world` as one static body.
[[nodiscard]] std::expected<kiln::physics::BodyId, std::string> add_wire_body(kiln::physics::World& world,
                                                                               std::span<const WireRail> rails);

} // namespace taw
