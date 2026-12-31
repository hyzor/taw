#include "holed_track.hpp"

#include <glm/common.hpp>
#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <limits>
#include <numbers>
#include <ranges>
#include <span>
#include <utility>

namespace taw {
namespace {

// All of this is laid out flat, seen from above: x to the right (`side`), y ahead.
struct Rect {
    glm::vec2 low{0.0f};
    glm::vec2 high{0.0f};
};

constexpr float kTurn = 2.0f * std::numbers::pi_v<float>;

glm::vec2 way_of(float angle)
{
    return {std::cos(angle), std::sin(angle)};
}

// The square cut out round a hole, which the ring between the two fills.
Rect square_of(const Hole& hole)
{
    const glm::vec2 middle{hole.side, hole.ahead};
    const float half = hole.radius + kHoleRim;
    return {.low = middle - half, .high = middle + half};
}

// Where a ray at `angle` from a square's middle leaves it, `half` its side's half.
glm::vec2 on_square(float angle, float half)
{
    const glm::vec2 way = way_of(angle);
    return way * (half / std::max(std::abs(way.x), std::abs(way.y)));
}

// `whole` without the holes' squares, as rectangles no longer than the track allows.
std::vector<Rect> around_holes(const HoledTrack& track, const Rect& whole)
{
    constexpr float kLeast = 1e-4f;
    std::vector<float> cuts{whole.low.y, whole.high.y};
    for (const Hole& hole : track.holes) {
        const Rect square = square_of(hole);
        cuts.push_back(square.low.y);
        cuts.push_back(square.high.y);
    }
    std::ranges::sort(cuts);
    std::vector<Rect> parts;
    const auto add = [&](const Rect& part) {
        const glm::vec2 size = part.high - part.low;
        if (std::min(size.x, size.y) < kLeast) {
            return;
        }
        const glm::ivec2 count = glm::max(glm::ivec2{glm::ceil((size / track.longest) - 1e-3f)}, glm::ivec2{1});
        const glm::vec2 each = size / glm::vec2{count};
        for (int x = 0; x < count.x; ++x) {
            for (int y = 0; y < count.y; ++y) {
                parts.push_back({.low = part.low + (each * glm::vec2{x, y}),
                                 .high = part.low + (each * glm::vec2{x + 1, y + 1})});
            }
        }
    };
    std::vector<Rect> across;
    for (std::size_t i = 0; i + 1 < cuts.size(); ++i) {
        const float from = cuts[i];
        const float to = cuts[i + 1];
        if (to - from < kLeast) {
            continue;
        }
        across.clear();
        std::ranges::copy_if(std::views::transform(track.holes, square_of), std::back_inserter(across),
                             [&](const Rect& square) {
            return square.low.y < (from + to) * 0.5f && square.high.y > (from + to) * 0.5f;
        });
        std::ranges::sort(across, {}, [](const Rect& square) { return square.low.x; });
        float x = whole.low.x;
        for (const Rect& square : across) {
            add({.low = {x, from}, .high = {square.low.x, to}});
            x = square.high.x;
        }
        add({.low = {x, from}, .high = {whole.high.x, to}});
    }
    return parts;
}

class Mesher {
public:
    explicit Mesher(const HoledTrack& track) : track_{track} {}

    // A vertex `up` from the surface at `at`, facing `out` (right, up, ahead) where the track is flat.
    std::uint32_t vertex(const glm::vec2& at, float up, const glm::vec3& out)
    {
        constexpr float kNear = 0.02f; // m, to measure over which way the surface runs here
        const glm::vec3 right = glm::normalize(track_.place(at.x + kNear, at.y) - track_.place(at.x - kNear, at.y));
        const glm::vec3 ahead = glm::normalize(track_.place(at.x, at.y + kNear) - track_.place(at.x, at.y - kNear));
        const glm::vec3 normal = glm::normalize(glm::cross(right, ahead));
        const glm::vec3 upwards = track_.up ? track_.up(at.y) : glm::vec3{0.0f, 1.0f, 0.0f};
        mesh_.vertices.push_back({.position = track_.place(at.x, at.y) + (upwards * up),
                                  .normal = glm::normalize((right * out.x) + (normal * out.y) + (ahead * out.z)),
                                  .uv = at});
        return static_cast<std::uint32_t>(mesh_.vertices.size() - 1);
    }
    // Corners counter-clockwise as seen from outside.
    void quad(std::uint32_t a, std::uint32_t b, std::uint32_t c, std::uint32_t d)
    {
        mesh_.indices.append_range(std::array{a, b, c, a, c, d});
    }
    // The upper face between four places, counter-clockwise from above, and the lower one.
    void faces(const std::array<glm::vec2, 4>& corners)
    {
        for (const bool top : {true, false}) {
            std::array<std::uint32_t, 4> v{};
            std::ranges::transform(corners, v.begin(), [&](const glm::vec2& at) {
                return vertex(at, top ? 0.0f : -kCurvedThickness, {0.0f, top ? 1.0f : -1.0f, 0.0f});
            });
            if (top) {
                quad(v[0], v[1], v[2], v[3]);
            } else {
                quad(v[3], v[2], v[1], v[0]);
            }
        }
    }
    // A place along an edge, the way it faces there and where its rounding takes it back from.
    struct Edge {
        glm::vec2 at;
        glm::vec2 out;
        glm::vec2 back;
    };
    // An edge from the upper face down to the lower, rounded, with the wood on the left of `path`.
    void edge(std::span<const Edge> path)
    {
        constexpr int kSteps = 3; // of a rounding
        constexpr int kRing = 2 * (kSteps + 1);
        std::uint32_t before = 0;
        for (std::size_t i = 0; i < path.size(); ++i) {
            const auto first = static_cast<std::uint32_t>(mesh_.vertices.size());
            for (int step = 0; step < kRing; ++step) {
                const bool lower = step > kSteps;
                // 0 faces up
                const float turn = kTurn * 0.25f * static_cast<float>(lower ? step - 1
                                                                      : step) / static_cast<float>(kSteps);
                // over the rounding's middle, which is a bevel in from its face
                const float rise = kHoleBevel * std::cos(turn);
                const float down = (lower ? kCurvedThickness - kHoleBevel : kHoleBevel) - rise;
                vertex(path[i].at - (path[i].back * kHoleBevel * (1.0f - std::sin(turn))), -down,
                       {path[i].out.x * std::sin(turn), std::cos(turn), path[i].out.y * std::sin(turn)});
            }
            if (i > 0) {
                for (std::uint32_t k = 0; k + 1 < static_cast<std::uint32_t>(kRing); ++k) {
                    quad(before + k, before + k + 1, first + k + 1, first + k);
                }
            }
            before = first;
        }
    }
    [[nodiscard]] kiln::MeshData take() { return std::move(mesh_); }

private:
    const HoledTrack& track_;
    kiln::MeshData mesh_;
};

} // namespace

kiln::MeshData holed_mesh(const HoledTrack& track)
{
    Mesher mesher{track};
    const float half = track.width * 0.5f;
    constexpr float kOver = 0.0002f; // m, past each seam: faces that only met would let the sky sparkle through
    const Rect face{.low = {-half + kHoleBevel, kHoleBevel}, .high = {half - kHoleBevel, track.length - kHoleBevel}};
    for (const Rect& part : around_holes(track, face)) {
        const glm::vec2 low = glm::max(part.low - kOver, face.low);
        const glm::vec2 high = glm::min(part.high + kOver, face.high);
        mesher.faces({low, glm::vec2{high.x, low.y}, high, glm::vec2{low.x, high.y}});
    }
    std::vector<Mesher::Edge> path;
    const std::array<glm::vec2, 5> corners{glm::vec2{-half, 0.0f}, glm::vec2{half, 0.0f}, glm::vec2{half, track.length},
                                           glm::vec2{-half, track.length}, glm::vec2{-half, 0.0f}};
    for (std::size_t i = 0; i + 1 < corners.size(); ++i) {
        const float length = glm::distance(corners[i], corners[i + 1]);
        const glm::vec2 way = (corners[i + 1] - corners[i]) / length;
        const glm::vec2 out{way.y, -way.x};
        const int steps = std::max(static_cast<int>(std::ceil(length / (way.x == 0.0f ? track.longest.y : track.longest.x))), 1);
        path.clear();
        for (int step = 0; step <= steps; ++step) {
            // At its ends the next side's rounding goes on where this one's stops.
            const glm::vec2 mitre = step == 0 ? -way : (step == steps ? way : glm::vec2{0.0f});
            path.push_back({.at = glm::mix(corners[i], corners[i + 1], static_cast<float>(step) / static_cast<float>(steps)),
                            .out = out, .back = out + mitre});
        }
        mesher.edge(path);
    }
    constexpr int kAround = 48; // a multiple of 8, so that some of them are the square's corners
    const auto angle_of = [](int i) { return kTurn * static_cast<float>(i) / static_cast<float>(kAround); };
    for (const Hole& hole : track.holes) {
        const glm::vec2 middle{hole.side, hole.ahead};
        path.clear();
        for (int i = 0; i <= kAround; ++i) { // clockwise, so the wood is on the left
            const glm::vec2 way = way_of(angle_of(-i));
            path.push_back({.at = middle + (way * hole.radius), .out = -way, .back = -way});
        }
        mesher.edge(path);
        for (int i = 0; i < kAround; ++i) {
            const auto inner = [&](int at) { return middle + (way_of(angle_of(at)) * (hole.radius + kHoleBevel)); };
            const auto outer = [&](int at) { return middle + on_square(angle_of(at), hole.radius + kHoleRim + kOver); };
            mesher.faces({inner(i), outer(i), outer(i + 1), inner(i + 1)});
        }
    }
    return mesher.take();
}

kiln::MeshData cut_plank(const kiln::MeshData& mesh, int along, float from, float to)
{
    kiln::MeshData plank;
    std::vector<kiln::Vertex> polygon;
    std::vector<kiln::Vertex> kept;
    // What of `polygon` lies beyond `limit`, on its far side (`sign` 1) or its near one (-1).
    const auto clip = [&](float limit, float sign) {
        kept.clear();
        for (std::size_t i = 0; i < polygon.size(); ++i) {
            const kiln::Vertex& a = polygon[i];
            const kiln::Vertex& b = polygon[(i + 1) % polygon.size()];
            const float in_a = (a.uv[along] - limit) * sign;
            const float in_b = (b.uv[along] - limit) * sign;
            if (in_a >= 0.0f) {
                kept.push_back(a);
            }
            if (in_a * in_b < 0.0f) {
                const float share = in_a / (in_a - in_b);
                kept.push_back({.position = glm::mix(a.position, b.position, share),
                                .normal = glm::normalize(glm::mix(a.normal, b.normal, share)),
                                .uv = glm::mix(a.uv, b.uv, share)});
            }
        }
        std::swap(polygon, kept);
    };
    constexpr std::uint32_t kNone = std::numeric_limits<std::uint32_t>::max();
    std::vector<std::uint32_t> taken(mesh.vertices.size(), kNone); // where a vertex is in `plank`
    for (std::size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
        const std::span<const std::uint32_t> triangle = std::span{mesh.indices}.subspan(i, 3);
        if (std::ranges::all_of(triangle,
                                [&](std::uint32_t v) { return mesh.vertices[v].uv[along] >= from &&
                                                      mesh.vertices[v].uv[along] <= to; })) {
            for (const std::uint32_t v : triangle) { // whole
                if (taken[v] == kNone) {
                    taken[v] = static_cast<std::uint32_t>(plank.vertices.size());
                    plank.vertices.push_back(mesh.vertices[v]);
                }
                plank.indices.push_back(taken[v]);
            }
            continue;
        }
        polygon.clear();
        std::ranges::transform(triangle, std::back_inserter(polygon), [&](std::uint32_t v) { return mesh.vertices[v]; });
        clip(from, 1.0f);
        clip(to, -1.0f);
        const auto first = static_cast<std::uint32_t>(plank.vertices.size());
        if (polygon.size() < 3) {
            continue;
        }
        plank.vertices.append_range(polygon);
        for (std::uint32_t k = 1; k + 1 < static_cast<std::uint32_t>(polygon.size()); ++k) {
            plank.indices.append_range(std::array{first, first + k, first + k + 1});
        }
    }
    return plank;
}

void close_cuts(kiln::MeshData& plank, const HoledTrack& track, const glm::vec2& low, const glm::vec2& high)
{
    const std::array<glm::vec2, 2> edges{glm::vec2{-track.width * 0.5f, 0.0f}, glm::vec2{track.width * 0.5f, track.length}};
    // An end of the wood along a cut: at `at`, rounded from `flat` on where that isn't the same place. The rounding is round
    // a hole of `radius`, whose middle is `off` beside the cut at `middle`; or, with none, along an edge at `middle`.
    struct End {
        float at = 0.0f;
        float flat = 0.0f;
        float middle = 0.0f;
        float off = 0.0f;
        float radius = 0.0f;
    };
    struct Gap {
        End before; // the wood that ends at the hole
        End after;
    };
    std::vector<Gap> gaps;
    std::vector<glm::vec2> outline; // along the cut, and how far down the rounding is there
    constexpr int kSteps = 3; // as Mesher::edge()
    // Between `least` and `most`, as the plank may end within the rounding.
    const auto add_end = [&](const End& end, bool starts, float least, float most) {
        if (end.at == end.flat) {
            outline.emplace_back(end.at, 0.0f);
            return;
        }
        for (int i = 0; i <= kSteps; ++i) {
            const float turn = kTurn * 0.25f * static_cast<float>(starts ? kSteps - i : i) / static_cast<float>(kSteps);
            const float place = std::clamp(glm::mix(end.flat, end.at, std::sin(turn)), least, most);
            const float from_edge = glm::length(glm::vec2{place - end.middle, end.off}) - end.radius;
            const float over = std::clamp(1.0f - (from_edge / kHoleBevel), 0.0f, 1.0f);
            outline.emplace_back(place, kHoleBevel * (1.0f - std::sqrt(1.0f - (over * over))));
        }
    };
    Mesher mesher{track};
    for (const int across : {0, 1}) {
        const int along = 1 - across;
        const End first{.at = std::max(low[along], edges[0][along]), .flat = std::max(low[along], edges[0][along] + kHoleBevel),
                        .middle = edges[0][along]};
        const End last{.at = std::min(high[along], edges[1][along]), .flat = std::min(high[along], edges[1][along] - kHoleBevel),
                       .middle = edges[1][along]};
        for (const int side : {0, 1}) {
            const float at = side == 0 ? low[across] : high[across];
            if (at <= edges[0][across] + kHoleBevel || at >= edges[1][across] - kHoleBevel) {
                continue; // the track's own edge, which is closed
            }
            gaps.clear();
            for (const Hole& hole : track.holes) {
                const glm::vec2 middle{hole.side, hole.ahead};
                const float off = at - middle[across];
                const auto half = [&](float radius) { return std::sqrt(std::max((radius * radius) - (off * off), 0.0f)); };
                const float flat = half(hole.radius + kHoleBevel);
                const float open = half(hole.radius);
                if (flat > 0.0f) {
                    const End before{.at = middle[along] - open, .flat = middle[along] - flat, .middle = middle[along],
                                     .off = off, .radius = hole.radius};
                    End after = before;
                    after.at = middle[along] + open;
                    after.flat = middle[along] + flat;
                    gaps.push_back({.before = before, .after = after});
                }
            }
            std::ranges::sort(gaps, {}, [](const Gap& gap) { return gap.before.at; });
            glm::vec3 facing{0.0f};
            (across == 0 ? facing.x : facing.z) = side == 0 ? -1.0f : 1.0f;
            const bool onwards = facing.x - facing.z > 0.0f; // which way is right as seen from outside
            const auto wall = [&](const End& from, const End& to) {
                if (to.at <= from.at) {
                    return;
                }
                outline.clear();
                add_end(from, true, first.at, last.at);
                // As often as the faces are split, or it would cut the corners of track that curves.
                const float begin = outline.back().x;
                const float flat = std::min(to.flat, last.at) - begin;
                const int parts = std::max(1, static_cast<int>(std::ceil(flat / track.longest[along])));
                for (int i = 1; i < parts; ++i) {
                    outline.emplace_back(begin + (flat * static_cast<float>(i) / static_cast<float>(parts)), 0.0f);
                }
                add_end(to, false, first.at, last.at);
                std::array<std::uint32_t, 2> before{};
                for (std::size_t i = 0; i < outline.size(); ++i) {
                    glm::vec2 place{at};
                    place[along] = outline[i].x;
                    const std::array<std::uint32_t, 2> now{mesher.vertex(place, outline[i].y - kCurvedThickness, facing),
                                                           mesher.vertex(place, -outline[i].y, facing)};
                    if (i > 0) {
                        const auto& left = onwards ? before : now;
                        const auto& right = onwards ? now : before;
                        mesher.quad(left[0], right[0], right[1], left[1]);
                    }
                    before = now;
                }
            };
            End from = first;
            for (const Gap& gap : gaps) {
                if (gap.after.flat <= from.flat || gap.before.flat >= last.flat) {
                    continue; // beside the plank
                }
                wall(from, gap.before);
                from = gap.after;
            }
            wall(from, last);
        }
    }
    const kiln::MeshData walls = mesher.take();
    const auto offset = static_cast<std::uint32_t>(plank.vertices.size());
    plank.vertices.append_range(walls.vertices);
    plank.indices.append_range(std::views::transform(walls.indices, [offset](std::uint32_t index) { return offset + index; }));
}

std::vector<std::array<glm::vec3, 8>> holed_hulls(const HoledTrack& track, float rounding)
{
    std::vector<std::array<glm::vec3, 8>> hulls;
    const auto add = [&](const std::array<glm::vec2, 4>& corners) {
        std::array<glm::vec3, 8> hull{};
        for (std::size_t i = 0; i < corners.size(); ++i) {
            hull[i + corners.size()] = track.place(corners[i].x, corners[i].y);
            hull[i] = hull[i + corners.size()] - glm::vec3{0.0f, kCurvedThickness, 0.0f};
        }
        hulls.push_back(hull);
    };
    const Rect whole{.low = {-track.width * 0.5f, 0.0f}, .high = {track.width * 0.5f, track.length}};
    for (const Rect& part : around_holes(track, whole)) {
        const glm::vec2 low = glm::max(part.low - rounding, whole.low);
        const glm::vec2 high = glm::min(part.high + rounding, whole.high);
        add({low, glm::vec2{high.x, low.y}, high, glm::vec2{low.x, high.y}});
    }
    constexpr int kAround = 16; // straight sides, within a centimetre of the circle
    constexpr float kEach = kTurn / static_cast<float>(kAround);
    for (const Hole& hole : track.holes) {
        const glm::vec2 middle{hole.side, hole.ahead};
        // of the corners: as far outside the circle as the sides are inside
        const float reach = hole.radius / std::cos(kEach * 0.25f);
        for (int i = 0; i < kAround; ++i) {
            const float from = kEach * static_cast<float>(i);
            const float to = from + kEach;
            // past both ends, as the rectangles
            const glm::vec2 along = glm::normalize(way_of(to) - way_of(from)) * rounding;
            const float outer = hole.radius + kHoleRim + rounding;
            add({middle + (way_of(from) * reach) - along, middle + on_square(from, outer) - along,
                 middle + on_square(to, outer) + along,
                 middle + (way_of(to) * reach) + along});
        }
    }
    return hulls;
}

} // namespace taw
