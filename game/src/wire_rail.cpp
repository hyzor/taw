#include "wire_rail.hpp"

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/trigonometric.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <numbers>

namespace taw {
namespace {

constexpr float kHold = kMarbleRadius + kWireRadius; // from the marble's middle to a wire's
constexpr float kLeanIn = 1.6f; // m, over which it leans over before and after the start of an arc
constexpr float kStripWidth = 0.8f; // m, of the strip between the wires: still under a marble to one side on a banked rail
constexpr float kTurn = 0.16f;  // m, the radius a funnel's wires are bent down with to stand on the boards
constexpr float kStep = 0.1f;   // m, between two rings of a wire's mesh, and the length of its straight cylinders

float smooth(float share) noexcept
{
    return glm::smoothstep(0.0f, 1.0f, share);
}
// Its integral from 0.
float smooth_sum(float share) noexcept
{
    const float x = std::clamp(share, 0.0f, 1.0f);
    return (x * x * x) - (0.5f * x * x * x * x) + std::max(share - 1.0f, 0.0f);
}

// The rotation that turns +Y to `way`.
glm::quat from_up(const glm::vec3& way) noexcept
{
    if (way.y < -0.999f) {
        return {0.0f, 1.0f, 0.0f, 0.0f};
    }
    const glm::vec3 axis = glm::cross(glm::vec3{0.0f, 1.0f, 0.0f}, way);
    return glm::normalize(glm::quat{1.0f + way.y, axis.x, axis.y, axis.z});
}

float mouth_length(const WireRail& rail) noexcept
{
    return rail.mouth > 0.0f ? kWireMouth : 0.0f;
}

// How much of the drop lies behind it: the slope comes and goes smoothly, so that the marble stays on it.
float fallen(const WireRail& rail, float along) noexcept
{
    const float level = mouth_length(rail);
    const float length = wire_length(rail) - level;
    const float ease = std::min(4.0f, length / 3.0f);
    const float at = std::clamp(along - level, 0.0f, length);
    const float down = ease * (smooth_sum(at / ease) - smooth_sum((at - length + ease) / ease));
    return down / (length - ease);
}

// The angle from the marble's lowest point round to where a wire touches it: under it on the way, beside it where the
// funnel closes.
float hold_angle() noexcept
{
    return std::asin(kWireGauge * 0.5f / kHold);
}

// The middle of the wire on `side` (-1 left, 1 right), `along` metres from the start.
glm::vec3 wire_middle(const WireRail& rail, float along, float side) noexcept
{
    const WirePlace place = wire_place(rail, along);
    const glm::vec3 marble = place.position + glm::vec3{0.0f, kMarbleRadius, 0.0f};
    constexpr float kClosed = 0.75f; // share of the funnel after which it only leads the wires in under the marble
    const float share = rail.mouth > 0.0f ? std::clamp(along / kWireMouth, 0.0f, 1.0f) : 1.0f;
    const float under = smooth((share - kClosed) / (1.0f - kClosed));
    const float angle = glm::mix(std::numbers::pi_v<float> * 0.5f, hold_angle(), under);
    const float hold = kHold * (1.0f + (0.03f * (1.0f - under))); // not touching it before it holds it
    const float open = std::max((rail.mouth * 0.5f) - hold, 0.0f) * (1.0f - smooth(share / kClosed));
    return marble + (place.right * (side * ((std::sin(angle) * hold) + open))) - (place.up * (std::cos(angle) * hold));
}

// The whole wire on `side` as the middles of its rings: with a funnel it stands on the boards at its start.
std::vector<glm::vec3> wire_line(const WireRail& rail, float side)
{
    std::vector<glm::vec3> line;
    const float length = wire_length(rail);
    const auto steps = static_cast<int>(std::ceil(length / kStep));
    line.reserve(static_cast<std::size_t>(steps) + 8);
    if (rail.mouth > 0.0f) {
        const glm::vec3 first = wire_middle(rail, 0.0f, side);
        const glm::vec3 back = -glm::normalize(wire_middle(rail, 0.05f, side) - first);
        line.push_back(first + (back * kTurn) - glm::vec3{0.0f, kMarbleRadius, 0.0f});
        constexpr int kParts = 5;
        for (int i = 0; i < kParts; ++i) {
            const float angle = std::numbers::pi_v<float> * 0.5f * static_cast<float>(i) / static_cast<float>(kParts);
            line.push_back(first + (back * (kTurn * std::cos(angle))) - glm::vec3{0.0f,
                kTurn * (1.0f - std::sin(angle)), 0.0f});
        }
    }
    for (int i = 0; i <= steps; ++i) {
        line.push_back(wire_middle(rail, length * static_cast<float>(i) / static_cast<float>(steps), side));
    }
    return line;
}

// The ties under a rail: `spaces` + 1 of them, `apart` metres from one to the next.
struct Ties {
    float first = 0.0f; // m from its start
    float apart = 1.6f;
    int spaces = 1;
};
Ties ties_of(const WireRail& rail) noexcept
{
    constexpr float kApart = 1.6f; // about
    const float first = mouth_length(rail) + 0.5f;
    const float length = wire_length(rail) - 0.6f - first;
    const int spaces = std::max(static_cast<int>(std::round(length / kApart)), 1);
    return {.first = first, .apart = length / static_cast<float>(spaces), .spaces = spaces};
}

// Round steel along `line`, its ends closed by half spheres.
void add_tube(kiln::MeshData& mesh, std::span<const glm::vec3> line, float radius, int around)
{
    constexpr int kCap = 3; // rings of a half sphere
    glm::vec3 side{0.0f};
    const auto ring = [&](const glm::vec3& centre, const glm::vec3& along, float out, float forward) {
        // carried on, so the rings don't turn against each other
        side = glm::normalize(side - (along * glm::dot(side, along)));
        const glm::vec3 other = glm::cross(along, side);
        for (int i = 0; i < around; ++i) {
            const float angle = 2.0f * std::numbers::pi_v<float> * static_cast<float>(i) / static_cast<float>(around);
            const glm::vec3 normal = (((side * std::cos(angle)) + (other * std::sin(angle))) * out) + (along * forward);
            mesh.vertices.push_back({.position = centre + (normal * radius), .normal = normal});
        }
    };
    const auto first = static_cast<std::uint32_t>(mesh.vertices.size());
    const glm::vec3 start = glm::normalize(line[1] - line[0]);
    side = std::abs(start.y) < 0.9f ? glm::vec3{0.0f, 1.0f, 0.0f} : glm::vec3{1.0f, 0.0f, 0.0f};
    const auto cap_angle = [](int i) { return std::numbers::pi_v<float> * 0.5f * static_cast<float>(i) / static_cast<float>(kCap); };
    for (int i = 0; i < kCap; ++i) {
        ring(line.front(), start, std::sin(cap_angle(i)), -std::cos(cap_angle(i)));
    }
    for (std::size_t i = 0; i < line.size(); ++i) {
        const glm::vec3 along = glm::normalize(line[std::min(i + 1, line.size() - 1)] - line[i == 0 ? 0 : i - 1]);
        ring(line[i], along, 1.0f, 0.0f);
    }
    const glm::vec3 end = glm::normalize(line.back() - line[line.size() - 2]);
    for (int i = kCap - 1; i >= 0; --i) {
        ring(line.back(), end, std::sin(cap_angle(i)), std::cos(cap_angle(i)));
    }
    const auto count = static_cast<std::uint32_t>(around);
    const std::uint32_t rings = (static_cast<std::uint32_t>(mesh.vertices.size()) - first) / count;
    for (std::uint32_t r = 0; r + 1 < rings; ++r) {
        for (std::uint32_t i = 0; i < count; ++i) {
            const std::uint32_t a = first + (r * count) + i;
            const std::uint32_t b = first + (r * count) + ((i + 1) % count);
            for (const std::uint32_t index : {a, b, a + count, b, b + count, a + count}) {
                mesh.indices.push_back(index);
            }
        }
    }
}

} // namespace

float wire_length(const WireRail& rail) noexcept
{
    float length = 0.0f;
    for (const WireLeg& leg : rail.legs) {
        length += leg.length;
    }
    return length;
}

WirePlace wire_place(const WireRail& rail, float along) noexcept
{
    glm::vec3 position = rail.position;
    float yaw = rail.yaw;
    float lean = 0.0f; // of the full bank, positive to the right
    float start = 0.0f;
    const auto heading = [](float degrees) {
        const float angle = glm::radians(degrees);
        return glm::vec3{-std::sin(angle), 0.0f, -std::cos(angle)};
    };
    const auto to_right = [&](float degrees) { return heading(degrees - 90.0f); };
    for (const WireLeg& leg : rail.legs) {
        const float on = std::clamp(along - start, 0.0f, leg.length);
        if (leg.angle == 0.0f) {
            position += heading(yaw) * on;
        } else {
            const float radius = leg.length / glm::radians(leg.angle); // signed as the angle is
            const float turned = leg.angle * on / leg.length;
            position += (to_right(yaw) - to_right(yaw - turned)) * radius;
            yaw -= turned;
            const float end = start + leg.length;
            lean += std::copysign(1.0f, leg.angle) * (smooth(((along - start) / (2.0f * kLeanIn)) + 0.5f) -
                                                      smooth(((along - end) / (2.0f * kLeanIn)) + 0.5f));
        }
        start += leg.length;
    }
    // Upright at both ends, whatever it starts and ends with.
    lean *= smooth(along / kLeanIn) * smooth((start - along) / kLeanIn);
    const float bank = glm::radians(rail.bank * lean);
    const glm::vec3 right = to_right(yaw);
    constexpr glm::vec3 kUp{0.0f, 1.0f, 0.0f};
    return {.position = position - (kUp * (rail.drop * fallen(rail, along))),
            .right = (right * std::cos(bank)) - (kUp * std::sin(bank)),
            .up = (kUp * std::cos(bank)) + (right * std::sin(bank))};
}

float nearest_along_wire(const WireRail& rail, const glm::vec3& point) noexcept
{
    const float length = wire_length(rail);
    float nearest = 0.0f;
    float least = std::numeric_limits<float>::max();
    const auto search = [&](float from, float to, int steps) {
        for (int i = 0; i <= steps; ++i) {
            const float along = std::clamp(glm::mix(from, to, static_cast<float>(i) / static_cast<float>(steps)), 0.0f,
                                           length);
            if (const float distance = glm::distance(wire_place(rail, along).position, point); distance < least) {
                least = distance;
                nearest = along;
            }
        }
    };
    // Coarsely, then closely round the best: a rail passes well over itself.
    search(0.0f, length, static_cast<int>(std::ceil(length)));
    search(nearest - 1.0f, nearest + 1.0f, 20);
    search(nearest - 0.1f, nearest + 0.1f, 10);
    return nearest;
}

namespace {

// Whether a rail may come within `reach` of `point`, in a few steps when it doesn't: from a place on it `distance` away, none
// nearer along it than the difference can.
bool passes(const WireRail& rail, const glm::vec3& point, float reach) noexcept
{
    constexpr float kSpare = 0.5f; // so that every step gets somewhere
    const float length = wire_length(rail);
    const float steepest = 1.5f * rail.drop / (length - mouth_length(rail)); // fallen()
    const float stretch = std::sqrt(1.0f + (steepest * steepest)); // its way for each metre seen from above
    float along = 0.0f;
    while (along < length) {
        const float distance = glm::distance(wire_place(rail, along).position, point);
        if (distance < reach + kSpare) {
            return true;
        }
        along += (distance - reach) / stretch;
    }
    return glm::distance(wire_place(rail, length).position, point) < reach + kSpare;
}

// Where on a rail the marble lies, if it does.
struct Riding {
    const WireRail* rail = nullptr;
    float along = 0.0f;
};
Riding riding(std::span<const WireRail> rails, const glm::vec3& marble) noexcept
{
    const glm::vec3 lowest = marble - glm::vec3{0.0f, kMarbleRadius, 0.0f};
    constexpr float kOff = 0.3f; // m, hopping a little or leaning on one wire
    for (const WireRail& rail : rails) {
        if (!passes(rail, lowest, kOff)) {
            continue; // most don't, and this runs every tick
        }
        const float along = nearest_along_wire(rail, lowest);
        if (along > mouth_length(rail) * 0.75f && glm::distance(wire_place(rail, along).position, lowest) < kOff) {
            return {.rail = &rail, .along = along};
        }
    }
    return {};
}

// How far a place on a rail is from its nearest tie, metres along it.
float to_tie(const WireRail& rail, float along) noexcept
{
    const Ties ties = ties_of(rail);
    const float nearest = std::clamp(std::round((along - ties.first) / ties.apart), 0.0f, static_cast<float>(ties.spaces));
    return std::abs(along - ties.first - (nearest * ties.apart));
}

} // namespace

glm::vec2 guided_push(std::span<const WireRail> rails, const glm::vec3& marble, const glm::vec2& push) noexcept
{
    const auto [rail, along] = riding(rails, marble);
    if (rail == nullptr) {
        return push;
    }
    const glm::vec3 right = wire_place(*rail, along).right;
    const glm::vec2 ahead = glm::normalize(glm::vec2{right.z, -right.x});
    return ahead * glm::dot(push, ahead);
}

std::optional<float> tie_distance(std::span<const WireRail> rails, const glm::vec3& marble) noexcept
{
    const auto [rail, along] = riding(rails, marble);
    if (rail == nullptr) {
        return std::nullopt;
    }
    return to_tie(*rail, along);
}

std::optional<WireTouch> wire_touch(std::span<const WireRail> rails, const glm::vec3& marble) noexcept
{
    constexpr float kSlack = 0.02f; // m
    const glm::vec3 lowest = marble - glm::vec3{0.0f, kMarbleRadius, 0.0f};
    for (const WireRail& rail : rails) {
        if (!passes(rail, lowest, 2.0f * kMarbleRadius)) {
            continue;
        }
        const float along = nearest_along_wire(rail, lowest);
        if (along < mouth_length(rail) * 0.75f) {
            continue;
        }
        glm::vec3 nearest{std::numeric_limits<float>::max(), 0.0f, 0.0f};
        for (const float side : {-1.0f, 1.0f}) {
            for (int i = -4; i <= 4; ++i) { // in a curve the nearest place on a wire isn't quite beside that on the middle
                const float place = std::clamp(along + (0.05f * static_cast<float>(i)), 0.0f, wire_length(rail));
                if (const glm::vec3 offset = marble - wire_middle(rail, place, side); glm::length(offset) < glm::length(nearest)) {
                    nearest = offset;
                }
            }
        }
        if (const float distance = glm::length(nearest); distance > 1e-3f && distance <= kHold + kSlack) {
            return WireTouch{.normal = nearest / distance, .tie = to_tie(rail, along)};
        }
    }
    return std::nullopt;
}

bool on_wires(std::span<const WireRail> rails, const glm::vec3& marble) noexcept
{
    return riding(rails, marble).rail != nullptr;
}

bool hits_wire(std::span<const WireRail> rails, const glm::vec3& marble, const glm::vec3& push, float slack, float facing) noexcept
{
    const auto pushed_from = [&](const glm::vec3& offset) {
        return glm::dot(offset, push) >= facing * glm::length(offset) * glm::length(push);
    };
    const glm::vec3 lowest = marble - glm::vec3{0.0f, kMarbleRadius, 0.0f};
    for (const WireRail& rail : rails) {
        if (!passes(rail, lowest, kHold + slack + kMarbleRadius + (rail.mouth * 0.5f))) {
            continue;
        }
        const float along = nearest_along_wire(rail, lowest);
        glm::vec3 both{0.0f}; // against the two wires at once it is pushed from between them
        for (const float side : {-1.0f, 1.0f}) {
            glm::vec3 nearest{std::numeric_limits<float>::max(), 0.0f, 0.0f};
            const auto look = [&](const glm::vec3& place) {
                if (glm::length(marble - place) < glm::length(nearest)) {
                    nearest = marble - place;
                }
            };
            // The wires of a funnel run aslant: the nearest place on one isn't beside the nearest on the rail's middle.
            constexpr int kEitherWay = 16;
            for (int i = -kEitherWay; i <= kEitherWay; ++i) {
                look(wire_middle(rail, std::clamp(along + (0.05f * static_cast<float>(i)), 0.0f, wire_length(rail)), side));
            }
            if (rail.mouth > 0.0f) {
                const glm::vec3 first = wire_middle(rail, 0.0f, side);
                const glm::vec3 post = first - (glm::normalize(wire_middle(rail, 0.05f, side) - first) * kTurn);
                look({post.x, std::clamp(marble.y, first.y - kMarbleRadius, first.y - kTurn), post.z});
            }
            if (glm::length(nearest) <= kHold + slack) {
                if (pushed_from(nearest)) {
                    return true;
                }
                both += nearest;
            }
        }
        if (glm::length(both) > 0.0f && pushed_from(both)) {
            return true;
        }
        // The strip between the wires (add_wire_body()): what a marble that meets a rail's end hits first.
        if (along >= mouth_length(rail)) {
            const WirePlace place = wire_place(rail, along);
            const glm::vec3 middle = place.position + glm::vec3{0.0f, kMarbleRadius, 0.0f} - (place.up * kMarbleRadius);
            const float across = std::clamp(glm::dot(marble - middle, place.right), -kStripWidth * 0.5f, kStripWidth * 0.5f);
            const glm::vec3 offset = marble - middle - (place.right * across);
            if (glm::length(offset) <= kMarbleRadius + slack && pushed_from(offset)) {
                return true;
            }
        }
    }
    return false;
}

kiln::MeshData wire_mesh(const WireRail& rail)
{
    kiln::MeshData mesh;
    for (const float side : {-1.0f, 1.0f}) {
        add_tube(mesh, wire_line(rail, side), kWireRadius, 12);
    }
    // Ties: thinner wire from one down under the marble to the other.
    const Ties ties = ties_of(rail);
    for (int i = 0; i <= ties.spaces; ++i) {
        const WirePlace place = wire_place(rail, ties.first + (ties.apart * static_cast<float>(i)));
        const glm::vec3 marble = place.position + glm::vec3{0.0f, kMarbleRadius, 0.0f};
        constexpr int kParts = 10;
        std::array<glm::vec3, kParts + 1> line{};
        for (std::size_t part = 0; part < line.size(); ++part) {
            // A circle about the marble that dips well under it.
            const float share = (2.0f * static_cast<float>(part) / static_cast<float>(kParts)) - 1.0f;
            const float angle = share * hold_angle();
            const float hold = kHold + (0.10f * (1.0f - (share * share)));
            line[part] = marble + (place.right * (std::sin(angle) * hold)) - (place.up * (std::cos(angle) * hold));
        }
        add_tube(mesh, line, kWireRadius * 0.55f, 8);
    }
    return mesh;
}

WireShapes wire_shapes(std::span<const WireRail> rails)
{
    using kiln::physics::Shape;
    WireShapes built;
    std::vector<Shape>& shapes = built.shapes;
    std::vector<std::array<glm::vec3, 8>>& strips = built.strips;
    std::size_t steps_in_all = 0;
    for (const WireRail& rail : rails) {
        steps_in_all += static_cast<std::size_t>(std::ceil(wire_length(rail) / kStep));
    }
    constexpr int kMostLanes = 5;
    strips.reserve(steps_in_all * kMostLanes); // never grows: the shapes point into it
    for (const WireRail& rail : rails) {
        built.first.push_back(shapes.size());
        for (const float side : {-1.0f, 1.0f}) {
            const std::vector<glm::vec3> line = wire_line(rail, side);
            for (std::size_t i = 0; i + 1 < line.size(); ++i) {
                const glm::vec3 way = line[i + 1] - line[i];
                const float length = glm::length(way);
                shapes.push_back({.kind = Shape::Kind::Cylinder,
                                  .position = (line[i] + line[i + 1]) * 0.5f,
                                  .rotation = from_up(way / length),
                                  .radius = kWireRadius,
                                  .half_height = length * 0.5f});
            }
            shapes.push_back({.kind = Shape::Kind::Sphere, .position = line.front(), .radius = kWireRadius});
            shapes.push_back({.kind = Shape::Kind::Sphere, .position = line.back(), .radius = kWireRadius});
        }
        // ground_contact() looks straight down, between the wires. A strip that just touches the marble is what it finds there:
        // any lower, and a marble pressed outwards in an arc rises out of its reach.
        constexpr float kStripThickness = 0.02f;
        constexpr float kRidge = 0.002f;
        const float length = wire_length(rail);
        const auto steps = static_cast<int>(std::ceil(length / kStep));
        for (int i = static_cast<int>(mouth_length(rail) / length * static_cast<float>(steps)); i < steps; ++i) {
            const std::array ends{wire_place(rail, length * static_cast<float>(i) / static_cast<float>(steps)),
                                  wire_place(rail, length * static_cast<float>(i + 1) / static_cast<float>(steps))};
            // Where the rail leans over, a piece is twisted, and its hull has a ridge from corner to corner that the marble
            // would hop on: narrow lanes keep that under kRidge.
            const float ridge = 0.25f * kStripWidth * std::abs(glm::dot(ends[1].right, ends[0].up));
            const int lanes = std::clamp(static_cast<int>(std::ceil(ridge / kRidge)), 1, kMostLanes);
            for (int lane = 0; lane < lanes; ++lane) {
                std::array<glm::vec3, 8>& corners = strips.emplace_back();
                for (std::size_t corner = 0; corner < corners.size(); ++corner) {
                    const WirePlace& place = ends.at(corner & 1U);
                    const float side = (static_cast<float>(lane + ((corner & 2U) != 0 ? 1 : 0)) / static_cast<float>(lanes)) - 0.5f;
                    const float down = kMarbleRadius + ((corner & 4U) != 0 ? kStripThickness : 0.0f);
                    corners.at(corner) = place.position + glm::vec3{0.0f, kMarbleRadius, 0.0f} - (place.up * down) +
                                         (place.right * (side * kStripWidth));
                }
                shapes.push_back({.kind = Shape::Kind::ConvexHull, .points = corners});
            }
        }
    }
    return built;
}

std::expected<kiln::physics::BodyId, std::string> add_wire_body(kiln::physics::World& world, std::span<const WireRail> rails)
{
    return world.add_static_body(wire_shapes(rails).shapes, kWireMaterial);
}

} // namespace taw
