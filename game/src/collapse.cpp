#include "collapse.hpp"

#include "hash.hpp"

#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/trigonometric.hpp>
#include <glm/vec2.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <numeric>
#include <optional>

namespace taw {
namespace {

constexpr float kSlab = 1.5f;       // m, about how long what falls at once is
constexpr float kWidest = 3.1f;     // m, and how wide: most of the track is 3 m
constexpr float kLongPass = 0.35f;  // s: what takes longer to pass is broken up
constexpr float kPart = 0.2f;       // s, into parts that take about this
constexpr float kNearInTime = 2.5f; // s: a corner nearer to another part of the course doesn't count
constexpr float kFirst = 0.05f;     // s: the start, too, waits for the clock

glm::vec3 way_of(Direction direction) noexcept
{
    constexpr std::array<glm::vec3, 4> kWays{{{0.0f, 0.0f, -1.0f}, {0.0f, 0.0f, 1.0f}, {-1.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}}};
    return kWays[static_cast<std::size_t>(direction)];
}

int parts_of(float length) noexcept
{
    return std::max(1, static_cast<int>(std::lround(length / kSlab)));
}

// Whether a checkpoint or the finish is on it.
bool stays(const Level& level, const Platform& platform) noexcept
{
    const auto on_it = [&](const CourseLine& line) {
        const glm::vec3 from = glm::abs(line.position - platform.position);
        return from.x <= platform.size.x * 0.5f && from.z <= platform.size.z * 0.5f && from.y < 0.1f;
    };
    return on_it(level.goal) || std::ranges::any_of(level.checkpoints, on_it);
}

Bounds bounds_of(const kiln::MeshData& mesh, std::span<const std::uint32_t> indices) noexcept
{
    Bounds bounds = kEmptyBounds;
    for (const std::uint32_t index : indices) {
        bounds.min = glm::min(bounds.min, mesh.vertices[index].position);
        bounds.max = glm::max(bounds.max, mesh.vertices[index].position);
    }
    return bounds;
}

// Sideways or up from the way counts more than along it, as the course passes over itself.
constexpr float kUpCounts = 3.0f;

} // namespace

Level cut_for_collapse(const Level& level)
{
    Level cut = level;
    cut.short_planks = true;
    cut.platforms.clear();
    for (const Platform& platform : level.platforms) {
        const bool along_z = platform.size.z >= platform.size.x;
        const float length = along_z ? platform.size.z : platform.size.x;
        const float across = along_z ? platform.size.x : platform.size.z;
        int parts = stays(level, platform) ? 1 : parts_of(length);
        if (platform.bank != 0.0f) { // it leans about its longer side, which must stay that
            parts = std::clamp(static_cast<int>(length / (across * 1.01f)), 1, parts);
        }
        const float part = length / static_cast<float>(parts);
        // A wide one breaks across too, or its slabs would be long the other way.
        const int columns = parts == 1 || platform.bank != 0.0f ? 1 : static_cast<int>(std::ceil(across / kWidest));
        const float column = across / static_cast<float>(columns);
        const glm::vec3 axis = along_z ? glm::vec3{0.0f, 0.0f, 1.0f} : glm::vec3{1.0f, 0.0f, 0.0f};
        const glm::vec3 aside{axis.z, 0.0f, axis.x};
        for (int i = 0; i < parts * columns; ++i) {
            Platform slab = platform;
            const int row = i / columns;
            const int beside = i % columns;
            slab.position += axis * (((static_cast<float>(row) + 0.5f) * part) - (length * 0.5f));
            slab.position += aside * (((static_cast<float>(beside) + 0.5f) * column) - (across * 0.5f));
            slab.size = {along_z ? column : part, platform.size.y, along_z ? part : column};
            cut.platforms.push_back(slab);
        }
    }
    cut.ramps.clear();
    for (const Ramp& ramp : level.ramps) {
        const int parts = parts_of(ramp.length);
        const float share = 1.0f / static_cast<float>(parts);
        for (int i = 0; i < parts; ++i) {
            Ramp slab = ramp;
            const float from = static_cast<float>(i) * share;
            slab.position += (way_of(ramp.direction) * (ramp.length * from)) + glm::vec3{0.0f, ramp.rise * from, 0.0f};
            slab.length *= share;
            slab.rise *= share;
            cut.ramps.push_back(slab);
        }
    }
    cut.rails.clear();
    for (const Rail& rail : level.rails) {
        const int parts = parts_of(rail.length);
        const float share = 1.0f / static_cast<float>(parts);
        const glm::vec3 ahead = glm::angleAxis(rail.yaw, glm::vec3{0.0f, 1.0f, 0.0f}) * glm::vec3{0.0f, 0.0f, -1.0f};
        for (int i = 0; i < parts; ++i) {
            Rail piece = rail;
            const float from_middle = ((static_cast<float>(i) + 0.5f) * share) - 0.5f;
            piece.position += (ahead * (rail.length * from_middle)) + glm::vec3{0.0f, rail.rise * from_middle, 0.0f};
            piece.length *= share;
            piece.rise *= share;
            cut.rails.push_back(piece);
        }
    }
    cut.halfpipes.clear();
    for (const Halfpipe& pipe : level.halfpipes) {
        const int parts = std::max(1, parts_of(pipe.length) / 2); // many boards each
        const float share = 1.0f / static_cast<float>(parts);
        for (int i = 0; i < parts; ++i) {
            Halfpipe piece = pipe;
            const float from = static_cast<float>(i) * share;
            piece.position += (way_of(pipe.direction) * (pipe.length * from)) - glm::vec3{0.0f, pipe.drop * from, 0.0f};
            piece.length *= share;
            piece.drop *= share;
            cut.halfpipes.push_back(piece);
        }
    }
    return cut;
}

FallTimes::FallTimes(const Level& level, const Collapse& collapse) : ways_{collapse.ways}
{
    for (const Platform& platform : level.platforms) {
        if (stays(level, platform)) {
            const glm::vec3 half{platform.size.x * 0.5f, 0.0f, platform.size.z * 0.5f};
            safe_.push_back({.min = platform.position - half - glm::vec3{0.0f, platform.size.y, 0.0f},
                             .max = platform.position + half});
        }
    }
    for (const CourseLine& checkpoint : level.checkpoints) {
        checkpoints_.push_back(at(checkpoint.position));
    }
}

float FallTimes::at(const glm::vec3& place) const noexcept
{
    float nearest = std::numeric_limits<float>::max();
    float seconds = 0.0f;
    constexpr glm::vec3 kCounts{1.0f, kUpCounts, 1.0f};
    for (const std::vector<TimedPlace>& way : ways_) {
        for (std::size_t i = 1; i < way.size(); ++i) {
            const glm::vec3 from = way[i - 1].position * kCounts;
            const glm::vec3 along = (way[i].position * kCounts) - from;
            const glm::vec3 to = (place * kCounts) - from;
            const float length2 = glm::dot(along, along);
            const float share = length2 > 0.0f ? std::clamp(glm::dot(to, along) / length2, 0.0f, 1.0f) : 0.0f;
            const glm::vec3 off = to - (along * share);
            if (const float distance2 = glm::dot(off, off); distance2 < nearest) {
                nearest = distance2;
                seconds = std::lerp(way[i - 1].seconds, way[i].seconds, share);
            }
        }
    }
    return seconds;
}

float FallTimes::of(const glm::vec3& low, const glm::vec3& high) const noexcept
{
    const glm::vec3 centre = (low + high) * 0.5f;
    constexpr float kTouching = 0.05f; // m: neighbours meet at the edge
    const auto on = [&](const Bounds& safe) {
        return centre.x > safe.min.x + kTouching && centre.x < safe.max.x - kTouching && centre.z > safe.min.z + kTouching &&
               centre.z < safe.max.z - kTouching && low.y < safe.max.y + kTouching && high.y > safe.min.y;
    };
    if (std::ranges::any_of(safe_, on)) {
        return kNeverFalls;
    }
    const float middle = at(centre);
    float last = middle;
    for (const glm::vec3& corner : {glm::vec3{low.x, high.y, low.z}, glm::vec3{low.x, high.y, high.z},
                                    glm::vec3{high.x, high.y, low.z}, high, glm::vec3{low.x, low.y, low.z},
                                    glm::vec3{low.x, low.y, high.z}, glm::vec3{high.x, low.y, low.z},
                                    glm::vec3{high.x, low.y, high.z}}) {
        if (const float seconds = at(corner); std::abs(seconds - middle) < kNearInTime) {
            last = std::max(last, seconds);
        }
    }
    return std::max(last, kFirst);
}

std::vector<Bounds> shape_bounds(const LevelGeometry& geometry)
{
    std::vector<Bounds> bounds = geometry.piece_bounds;
    for (const PieceGroup& group : geometry.groups) {
        for (std::uint32_t i = group.first_shape; group.shape_count > 1 && i < group.first_shape + group.shape_count; ++i) {
            bounds[i] = kEmptyBounds;
            for (const glm::vec3& corner : geometry.shapes[i].corners) {
                const glm::vec3 place = geometry.shapes[i].centre + (geometry.shapes[i].rotation * corner);
                bounds[i].min = glm::min(bounds[i].min, place);
                bounds[i].max = glm::max(bounds[i].max, place);
            }
        }
    }
    return bounds;
}

BrokenMesh break_up(kiln::MeshData& mesh, std::span<const PieceGroup> groups, std::span<const Bounds> shapes,
                    const FallTimes& times)
{
    // Every piece, with lists of its own until their order is known.
    struct Part {
        float falls = kNeverFalls;
        std::vector<std::uint32_t> indices;
        std::vector<std::uint32_t> shapes;
    };
    std::vector<Part> parts;
    for (const PieceGroup& group : groups) {
        const std::span<const std::uint32_t> indices{std::span{mesh.indices}.subspan(group.first_index, group.index_count)};
        std::vector<float> falls(group.shape_count);
        for (std::uint32_t i = 0; i < group.shape_count; ++i) {
            const Bounds& bounds = shapes[group.first_shape + i];
            falls[i] = times.of(bounds.min, bounds.max);
        }
        if (!group.planks.empty()) { // one by one, and each shape with a plank that goes when it should
            const std::size_t begin = parts.size();
            for (std::size_t i = 0; i < group.planks.size(); ++i) {
                const std::uint32_t from = group.planks[i];
                const std::uint32_t to = i + 1 < group.planks.size() ? group.planks[i + 1] : group.first_index + group.index_count;
                const std::span<const std::uint32_t> plank{std::span{mesh.indices}.subspan(from, to - from)};
                const Bounds bounds = bounds_of(mesh, plank);
                parts.push_back({.falls = times.of(bounds.min, bounds.max), .indices = {plank.begin(), plank.end()}, .shapes = {}});
            }
            for (std::uint32_t i = 0; i < group.shape_count; ++i) {
                // Equal first: two that never fall have no difference that compares.
                const auto nearest = std::ranges::min_element(std::span{parts}.subspan(begin), {}, [&](const Part& part) {
                    return part.falls == falls[i] ? 0.0f : std::abs(part.falls - falls[i]);
                });
                nearest->shapes.push_back(group.first_shape + i);
            }
            continue;
        }
        float first = kNeverFalls;
        float last = kFirst;
        for (const float seconds : falls) {
            first = std::min(first, seconds);
            last = std::max(last, seconds);
        }
        const bool whole = !group.long_way || !std::isfinite(last) || last - first <= kLongPass;
        const std::size_t count = whole ? 1 : static_cast<std::size_t>(std::ceil((last - first) / kPart));
        const float each = whole ? 1.0f : (last - first) / static_cast<float>(count);
        const std::size_t begin = parts.size();
        parts.resize(begin + count);
        const auto part_at = [&](float seconds) {
            const float index = whole ? 0.0f : std::clamp((seconds - first) / each, 0.0f, static_cast<float>(count - 1));
            return begin + static_cast<std::size_t>(index);
        };
        for (std::size_t i = 0; i < count; ++i) {
            parts[begin + i].falls = whole ? last : first + (each * static_cast<float>(i + 1));
        }
        for (std::uint32_t i = 0; i < group.shape_count; ++i) {
            const Bounds& bounds = shapes[group.first_shape + i];
            const float middle = whole ? 0.0f : times.at((bounds.min + bounds.max) * 0.5f); // as its triangles below
            parts[part_at(middle)].shapes.push_back(group.first_shape + i);
        }
        for (std::size_t i = 0; i + 2 < indices.size(); i += 3) {
            const glm::vec3 middle = (mesh.vertices[indices[i]].position + mesh.vertices[indices[i + 1]].position +
                                      mesh.vertices[indices[i + 2]].position) / 3.0f;
            std::vector<std::uint32_t>& into = parts[whole ? begin : part_at(times.at(middle))].indices;
            into.insert(into.end(), indices.begin() + static_cast<std::ptrdiff_t>(i), indices.begin() + static_cast<std::ptrdiff_t>(i + 3));
        }
    }
    std::ranges::stable_sort(parts, {}, &Part::falls);
    BrokenMesh broken;
    broken.pieces.reserve(parts.size());
    std::vector<std::uint32_t> sorted;
    sorted.reserve(mesh.indices.size());
    for (const Part& part : parts) {
        const Bounds bounds = bounds_of(mesh, part.indices);
        broken.pieces.push_back({.falls = part.falls,
                                 .centre = part.indices.empty() ? glm::vec3{0.0f} : (bounds.min + bounds.max) * 0.5f,
                                 .first_index = static_cast<std::uint32_t>(sorted.size()),
                                 .index_count = static_cast<std::uint32_t>(part.indices.size()),
                                 .first_shape = static_cast<std::uint32_t>(broken.shapes.size()),
                                 .shape_count = static_cast<std::uint32_t>(part.shapes.size())});
        sorted.insert(sorted.end(), part.indices.begin(), part.indices.end());
        broken.shapes.insert(broken.shapes.end(), part.shapes.begin(), part.shapes.end());
    }
    mesh.indices = std::move(sorted);
    return broken;
}

void CollapseClock::rest_at(float base, float next) noexcept
{
    *this = {};
    seconds_ = base;
    base_ = base;
    next_ = next;
    started_ = false;
}

void CollapseClock::reach(float base, float next) noexcept
{
    base_ = base;
    next_ = next;
    waited_ = 0.0f;
    left_ = false;
    started_ = false;
}

void CollapseClock::tick(float dt, bool left, float marble, const CollapseTuning& tuning) noexcept
{
    constexpr float kFastest = 4.0f; // past other track by chance, the marble may seem far ahead for a moment
    rate_ = std::min(tuning.pace + (tuning.catch_up * std::max(marble - seconds_ - tuning.lead, 0.0f)), std::max(tuning.pace, kFastest));
    left_ = left_ || left;
    if (left_ && !started_) {
        waited_ += dt;
        started_ = waited_ >= tuning.head_start;
    }
    if (seconds_ < until()) { // after a checkpoint taken early the clock may still be on its way there
        seconds_ = std::min(seconds_ + (dt * rate_), until());
    }
}

namespace {
// -1 to 1, the same every time for the `which`th (0 to 7) of a piece's.
float random_share(std::uint32_t piece, std::uint32_t which) noexcept
{
    return (static_cast<float>(hash32((piece * 8U) + which) & 0xffffU) / 32767.5f) - 1.0f;
}
} // namespace

kiln::Transform fall_pose(float falling, const glm::vec3& centre, std::uint32_t piece) noexcept
{
    const auto share = [&](std::uint32_t which) { return random_share(piece, which); };
    glm::vec3 moved{0.0f};
    glm::vec3 tilt{0.0f};
    if (falling < 0.0f) {
        const float harder = std::max(1.0f + (falling / kFallShake), 0.0f); // 0 to 1
        constexpr float kShake = 0.03f; // m
        constexpr float kRattle = 55.0f; // radians per second
        moved = glm::vec3{std::sin((falling * kRattle) + share(0)), 0.6f * std::sin((falling * kRattle * 1.3f) + share(1)),
                          std::sin((falling * kRattle * 0.8f) + share(2))} * (kShake * harder);
    } else {
        constexpr float kGravity = 9.81f;
        moved.y = -0.5f * kGravity * falling * falling;
        tilt = glm::vec3{share(0), 0.4f * share(1), share(2)} * (1.6f * falling); // radians
    }
    const float angle = glm::length(tilt);
    const glm::quat rotation = angle > 0.0f ? glm::angleAxis(angle, tilt / angle) : glm::quat{1.0f, 0.0f, 0.0f, 0.0f};
    return {.position = centre + moved - (rotation * centre), .rotation = rotation};
}

kiln::Transform spin_pose(float falling, const kiln::Transform& pose, const glm::vec3& centre, std::uint32_t object) noexcept
{
    const auto share = [&](std::uint32_t which) { return random_share(object, which); };
    const glm::vec3 moved = fall_pose(falling, glm::vec3{0.0f}, object).position;
    if (falling < 0.0f) {
        return {.position = pose.position + moved, .rotation = pose.rotation};
    }
    const float up = share(3); // evenly over the sphere
    const float round = std::numbers::pi_v<float> * share(4);
    const float flat = std::sqrt(1.0f - (up * up));
    const float speed = 4.5f + (3.0f * share(5)); // radians per second
    const glm::quat spin = glm::angleAxis(speed * falling, glm::vec3{flat * std::cos(round), up, flat * std::sin(round)});
    return {.position = centre + moved + (spin * (pose.position - centre)), .rotation = spin * pose.rotation};
}

kiln::Transform tumble_pose(float falling, const kiln::Transform& pose, const glm::vec3& centre, float tumble,
                            std::uint32_t object) noexcept
{
    const auto share = [&](std::uint32_t which) { return random_share(object, which); };
    const glm::vec3 moved = fall_pose(falling, glm::vec3{0.0f}, object).position;
    if (falling < 0.0f) {
        return {.position = pose.position + moved, .rotation = pose.rotation};
    }
    const float loose = 1.0f - std::exp(-2.5f * falling); // 0 to 1
    // Its low side goes round, as a plate's that loses its balance.
    const float round = std::copysign((8.0f + (2.5f * share(3))) * falling, share(4)) + (std::numbers::pi_v<float> * share(5));
    const glm::vec3 axis{std::cos(round), 0.0f, -std::sin(round)};
    const glm::quat rocking = glm::angleAxis((0.5f + (0.2f * share(6))) * loose, axis);
    const glm::vec3 sway = glm::cross(axis, glm::vec3{0.0f, 1.0f, 0.0f}) * (0.3f * loose);
    // Over a side of its own, always enough to be seen.
    const float over = std::numbers::pi_v<float> * share(7);
    const glm::quat turning = glm::angleAxis(tumble * (2.4f + (1.2f * share(2))) * falling, glm::vec3{std::cos(over), 0.0f, std::sin(over)});
    const glm::quat turned = turning * rocking;
    return {.position = centre + moved + sway + (turned * (pose.position - centre)), .rotation = turned * pose.rotation};
}

} // namespace taw
