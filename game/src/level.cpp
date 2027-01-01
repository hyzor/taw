#include "level.hpp"

#include "holed_track.hpp"

#include "wood.hpp"

#include <kiln/core/file.hpp>
#include <kiln/platform/platform.hpp>
#include <kiln/procgen/box.hpp>
#include <kiln/procgen/cylinder.hpp>
#include <kiln/procgen/mesh_merge.hpp>
#include <kiln/render/fly_camera.hpp>

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/mat4x4.hpp>
#include <glm/trigonometric.hpp>

// toml++ is configured by the taw target: no exceptions (TOML_EXCEPTIONS=0), so parse errors come back as values.
#include <toml++/toml.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <functional>
#include <iterator>
#include <initializer_list>
#include <limits>
#include <numbers>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <tuple>
#include <utility>

namespace taw {
namespace {

// Largest level file read; levels are a few kilobytes.
constexpr std::size_t kMaxLevelFileSize = std::size_t{1} << 20;
// Coordinates and sizes are limited to a sane range, so a typo (an extra zero) fails instead of building a giant mesh.
constexpr double kMaxCoordinate = 1000.0;
// The steepest a view may look up or down: the fly camera's limit, so every pose it can show (F12 logs it) is accepted.
// The tolerance covers the logged pose's rounding (to the millimetre, 10 m ahead); the camera clamps to its limit.
constexpr float kMaxViewPitch = kiln::FlySettings{}.max_pitch + 0.001f;
// A benchmark run tags each frame with its view index in 16 bits (Benchmark::frame_tag); far more than any level needs.
constexpr std::size_t kMaxViews = 64;
constexpr double kMaxSize = 200.0;
// The steepest bank (degrees) a platform may have.
constexpr double kMaxBank = 45.0;
constexpr double kMaxLean = 60.0; // a curve's or twist's, between its level ends

// Wood pieces (HANDBOOK A-041, G-006): bevel radii, plank sizes.
constexpr float kPlankBevel = 0.015f;
// Planks reach this far past each seam, so the touching bevels cross: planks that only met there left hairline cracks
// between their edges, and the sky sparkled through.
constexpr float kSeamOverlap = 0.0002f;
constexpr float kBlockBevel = 0.03f;
constexpr float kRailBevel = 0.015f; // a rail is as thin as 5 cm: a block's bevel would round it off
constexpr float kTargetPlankWidth = 0.5f; // planks across a platform are as close to this as fits evenly
constexpr float kMaxPlankLength = 3.0f;   // longer platforms are laid from several planks per row, joints staggered
constexpr int kStaggerThirds = 3;         // rows shift their joints by 0, 2 or 1 thirds of a plank (repeating)
constexpr std::array<int, kStaggerThirds> kRowShiftThirds{0, 2, 1};
// A halfpipe's planks each turn at most this much further round it: measured, a marble's swing keeps its height as well as
// with planks half as wide.
constexpr float kMaxStaveTurn = 0.123f; // radians, 7 degrees
constexpr float kStaveThickness = 0.2f;
constexpr float kMaxStaveLength = 4.5f; // longer boards than a platform's: a pipe is long, and its rows are many
// The line bands' thickness and rounded rim: a 6 mm inlay the marble rolls over (no collision).
constexpr float kLineThickness = 0.006f;

constexpr glm::vec3 kAxisX{1.0f, 0.0f, 0.0f};
constexpr glm::vec3 kAxisZ{0.0f, 0.0f, 1.0f};

// The finish's checks on its flags (line.frag has the same for its line): black and cream (linear albedo).
glm::vec3 checker_color(int column, int row) noexcept
{
    return (column + row) % 2 == 0 ? glm::vec3{0.02f} : glm::vec3{0.76f, 0.74f, 0.64f};
}

// ---- Parsing ------------------------------------------------------------------------------------------------------

class Parser {
public:
    explicit Parser(std::string_view source) : source_{source} {}

    [[nodiscard]] std::string error_at(const toml::source_region& where, std::string_view message) const
    {
        return std::format("{}:{}:{}: {}", source_, where.begin.line, where.begin.column, message);
    }

    // Fails on any key of `table` not in `allowed`.
    [[nodiscard]] std::expected<void, std::string> check_keys(const toml::table& table,
                                                              std::initializer_list<std::string_view> allowed,
                                                              std::string_view what) const
    {
        for (const auto& [key, node] : table) {
            if (std::ranges::find(allowed, key.str()) == allowed.end()) {
                std::string list;
                for (const std::string_view name : allowed) {
                    list += list.empty() ? "" : ", ";
                    list += name;
                }
                return std::unexpected(error_at(
                    key.source(), std::format("unknown key '{}' in {} (expected: {})", key.str(), what, list)));
            }
        }
        return {};
    }

    [[nodiscard]] std::expected<const toml::node*, std::string> require(const toml::table& table, std::string_view key,
                                                                       std::string_view what) const
    {
        const toml::node* node = table.get(key);
        if (node == nullptr) {
            return std::unexpected(error_at(table.source(), std::format("{} is missing '{}'", what, key)));
        }
        return node;
    }

    [[nodiscard]] std::expected<float, std::string> number(const toml::node& node, std::string_view key, double min,
                                                          double max) const
    {
        const std::optional<double> value = node.is_number() ? node.value<double>() : std::nullopt;
        if (!value) {
            return std::unexpected(error_at(node.source(), std::format("'{}' must be a number", key)));
        }
        if (!std::isfinite(*value) || *value < min || *value > max) {
            return std::unexpected(
                error_at(node.source(), std::format("'{}' = {} is out of range ({} to {})", key, *value, min, max)));
        }
        return static_cast<float>(*value);
    }

    [[nodiscard]] std::expected<float, std::string> number(const toml::table& table, std::string_view key,
                                                          std::string_view what, double min, double max) const
    {
        auto node = require(table, key, what);
        if (!node) {
            return std::unexpected(std::move(node.error()));
        }
        return number(**node, key, min, max);
    }

    // [x, y, z], each in min..max.
    [[nodiscard]] std::expected<glm::vec3, std::string> vec3(const toml::table& table, std::string_view key,
                                                            std::string_view what, double min, double max) const
    {
        auto node = require(table, key, what);
        if (!node) {
            return std::unexpected(std::move(node.error()));
        }
        const toml::array* array = (*node)->as_array();
        if (array == nullptr || array->size() != 3) {
            return std::unexpected(error_at((*node)->source(), std::format("'{}' must be an array [x, y, z]", key)));
        }
        glm::vec3 out{0.0f};
        for (std::size_t i = 0; i < 3; ++i) {
            auto value = number(*array->get(i), key, min, max);
            if (!value) {
                return std::unexpected(std::move(value.error()));
            }
            out[static_cast<glm::length_t>(i)] = *value;
        }
        return out;
    }

    [[nodiscard]] std::expected<const toml::table*, std::string> table(const toml::table& root,
                                                                      std::string_view key) const
    {
        auto node = require(root, key, "the level");
        if (!node) {
            return std::unexpected(std::move(node.error()));
        }
        const toml::table* table = (*node)->as_table();
        if (table == nullptr) {
            return std::unexpected(error_at((*node)->source(), std::format("'{}' must be a table ([{}])", key, key)));
        }
        return table;
    }

    // An optional array of tables ([[key]]); calls `parse(table)` for each.
    template <class Parse>
    [[nodiscard]] std::expected<void, std::string> each(const toml::table& root, std::string_view key,
                                                        const Parse& parse) const
    {
        const toml::node* node = root.get(key);
        if (node == nullptr) {
            return {};
        }
        const toml::array* array = node->as_array();
        if (array == nullptr || !array->is_array_of_tables()) {
            return std::unexpected(
                error_at(node->source(), std::format("'{}' must be written as [[{}]] tables", key, key)));
        }
        for (const toml::node& element : *array) {
            if (auto parsed = parse(*element.as_table()); !parsed) {
                return parsed;
            }
        }
        return {};
    }

private:
    std::string_view source_;
};

std::expected<Direction, std::string> parse_direction(const Parser& p, const toml::table& table)
{
    const toml::node* node = table.get("direction");
    if (node == nullptr) {
        return Direction::Forward;
    }
    const std::optional<std::string_view> text = node->value<std::string_view>();
    constexpr std::array<std::pair<std::string_view, Direction>, 4> kNames{{{"forward", Direction::Forward},
                                                                           {"back", Direction::Back},
                                                                           {"left", Direction::Left},
                                                                           {"right", Direction::Right}}};
    for (const auto& [name, direction] : kNames) {
        if (text == name) {
            return direction;
        }
    }
    return std::unexpected(
        p.error_at(node->source(), R"('direction' must be "forward", "back", "left" or "right")"));
}

// Each piece type: its keys, validated ranges and conversion. Minimum sizes keep the bevelled generators' preconditions
// (sizes of at least twice the bevel radius) with margin.
std::expected<Platform, std::string> parse_platform(const Parser& p, const toml::table& t)
{
    constexpr std::string_view kWhat = "a [[platform]]";
    if (auto ok = p.check_keys(t, {"position", "size", "bank"}, kWhat); !ok) {
        return std::unexpected(std::move(ok.error()));
    }
    auto position = p.vec3(t, "position", kWhat, -kMaxCoordinate, kMaxCoordinate);
    if (!position) {
        return std::unexpected(std::move(position.error()));
    }
    auto size = p.vec3(t, "size", kWhat, 0.05, kMaxSize);
    if (!size) {
        return std::unexpected(std::move(size.error()));
    }
    if (size->x < 0.2f || size->z < 0.2f) {
        return std::unexpected(p.error_at(t.source(), "a platform must be at least 0.2 m wide and long"));
    }
    Platform platform{.position = *position, .size = *size};
    if (const toml::node* bank = t.get("bank"); bank != nullptr) {
        // Degrees in the file. Steeper than kMaxBank is a wall, not a bank: a block or a rail says that better.
        auto value = p.number(*bank, "bank", -kMaxBank, kMaxBank);
        if (!value) {
            return std::unexpected(std::move(value.error()));
        }
        platform.bank = glm::radians(*value);
    }
    return platform;
}

// A checkpoint or the finish (PLAN 10.8a): `position` on a flat platform's top face, centred across the course
// (`direction`, the course's heading there); the line spans that platform's width. Centred by validation, never
// silently moved: an off-centre line names how far off it is. `what` names the table in errors ("a [[checkpoint]]").
std::expected<CourseLine, std::string> parse_line(const Parser& p, const toml::table& t,
                                                  std::span<const Platform> platforms, std::string_view what)
{
    if (auto ok = p.check_keys(t, {"position", "direction"}, what); !ok) {
        return std::unexpected(std::move(ok.error()));
    }
    auto position = p.vec3(t, "position", what, -kMaxCoordinate, kMaxCoordinate);
    if (!position) {
        return std::unexpected(std::move(position.error()));
    }
    auto direction = parse_direction(p, t);
    if (!direction) {
        return std::unexpected(std::move(direction.error()));
    }
    // The line runs across the course: along X for a course heading forward or back, along Z for left or right.
    const bool along_x = *direction == Direction::Forward || *direction == Direction::Back;
    const glm::length_t across = along_x ? 0 : 2;
    constexpr float kOnSurface = 0.01f; // how near the top face, and how near its centre across, the position must be
    const Platform* off_centre = nullptr;
    for (const Platform& platform : platforms) {
        const glm::vec3 offset = *position - platform.position;
        const bool on = platform.bank == 0.0f && std::abs(offset.y) <= kOnSurface &&
                        std::abs(offset.x) <= platform.size.x * 0.5f && std::abs(offset.z) <= platform.size.z * 0.5f;
        if (!on) {
            continue;
        }
        if (std::abs(offset[across]) > kOnSurface) {
            off_centre = off_centre != nullptr ? off_centre : &platform;
            continue;
        }
        glm::vec3 axis{0.0f};
        axis[across] = 1.0f;
        glm::vec3 middle = *position;
        middle[across] = platform.position[across]; // exactly on the centre line
        const glm::length_t heading = 2 - across;
        return CourseLine{.position = middle,
                          .across = axis,
                          .half_length = platform.size[across] * 0.5f,
                          .room = (platform.size[heading] * 0.5f) - std::abs(offset[heading])};
    }
    if (off_centre != nullptr) {
        const float off = (*position)[across] - off_centre->position[across];
        return std::unexpected(p.error_at(
            t.source(), std::format("{} must be centred across its platform: it is {:.3f} m off {} = {:.3f}", what, off,
                                    along_x ? "x" : "z", off_centre->position[across])));
    }
    return std::unexpected(
        p.error_at(t.source(), std::format("{} must stand on the top face of a flat (unbanked) [[platform]]", what)));
}

std::expected<Ramp, std::string> parse_ramp(const Parser& p, const toml::table& t)
{
    constexpr std::string_view kWhat = "a [[ramp]]";
    if (auto ok = p.check_keys(t, {"position", "width", "length", "rise", "thickness", "direction"}, kWhat); !ok) {
        return std::unexpected(std::move(ok.error()));
    }
    Ramp ramp;
    auto position = p.vec3(t, "position", kWhat, -kMaxCoordinate, kMaxCoordinate);
    auto width = p.number(t, "width", kWhat, 0.2, kMaxSize);
    auto length = p.number(t, "length", kWhat, 0.2, kMaxSize);
    if (!position || !width || !length) {
        return std::unexpected(!position ? position.error() : !width ? width.error() : length.error());
    }
    // Up to a 2:1 slope (63°): steeper isn't a ramp, and keeps the rounded high edge well formed.
    auto rise = p.number(t, "rise", kWhat, 0.01, 2.0 * static_cast<double>(*length));
    if (!rise) {
        return std::unexpected(std::move(rise.error()));
    }
    if (const toml::node* thickness = t.get("thickness"); thickness != nullptr) {
        auto value = p.number(*thickness, "thickness", 0.05, kMaxSize);
        if (!value) {
            return std::unexpected(std::move(value.error()));
        }
        ramp.thickness = *value;
    }
    auto direction = parse_direction(p, t);
    if (!direction) {
        return std::unexpected(std::move(direction.error()));
    }
    ramp.position = *position;
    ramp.width = *width;
    ramp.length = *length;
    ramp.rise = *rise;
    ramp.direction = *direction;
    return ramp;
}

std::expected<Halfpipe, std::string> parse_halfpipe(const Parser& p, const toml::table& t)
{
    constexpr std::string_view kWhat = "a [[halfpipe]]";
    if (auto ok = p.check_keys(t, {"position", "radius", "length", "drop", "from", "to", "direction"}, kWhat); !ok) {
        return std::unexpected(std::move(ok.error()));
    }
    Halfpipe pipe;
    auto position = p.vec3(t, "position", kWhat, -kMaxCoordinate, kMaxCoordinate);
    auto radius = p.number(t, "radius", kWhat, 1.0, 20.0); // the marble must fit with room to roll
    auto length = p.number(t, "length", kWhat, 0.5, kMaxSize);
    if (!position || !radius || !length) {
        return std::unexpected(!position ? position.error() : !radius ? radius.error() : length.error());
    }
    // Up to 45 degrees down.
    auto drop = p.number(t, "drop", kWhat, 0.0, static_cast<double>(*length));
    if (!drop) {
        return std::unexpected(std::move(drop.error()));
    }
    // Degrees in the file. Up to upright walls.
    for (const auto& [key, angle] : {std::pair{"from", &pipe.from}, std::pair{"to", &pipe.to}}) {
        if (const toml::node* node = t.get(key); node != nullptr) {
            auto value = p.number(*node, key, -90.0, 90.0);
            if (!value) {
                return std::unexpected(std::move(value.error()));
            }
            *angle = glm::radians(*value);
        }
    }
    if (pipe.to - pipe.from < glm::radians(4.99f)) {
        return std::unexpected(p.error_at(t.source(), "a halfpipe's 'to' must be at least 5 degrees more than its 'from'"));
    }
    auto direction = parse_direction(p, t);
    if (!direction) {
        return std::unexpected(std::move(direction.error()));
    }
    pipe.position = *position;
    pipe.radius = *radius;
    pipe.length = *length;
    pipe.drop = *drop;
    pipe.direction = *direction;
    return pipe;
}

// `holes = [[ahead, side, radius], ...]` of a track that size.
std::expected<std::vector<Hole>, std::string> parse_holes(const Parser& p, const toml::node& holes, float width,
                                                          float length)
{
    const toml::array* list = holes.as_array();
    if (list == nullptr) {
        return std::unexpected(p.error_at(holes.source(), "'holes' must be an array of [ahead, side, radius]"));
    }
    constexpr float kSlack = 1e-3f; // m, for what writing them rounds
    std::vector<Hole> result;
    for (const toml::node& node : *list) {
        const toml::array* hole = node.as_array();
        if (hole == nullptr || hole->size() != 3) {
            return std::unexpected(p.error_at(node.source(), "a hole must be [ahead, side, radius]"));
        }
        auto ahead = p.number(*hole->get(0), "holes", 0.0, kMaxSize);
        auto side = p.number(*hole->get(1), "holes", -20.0, 20.0);
        auto radius = p.number(*hole->get(2), "holes", 0.1, 5.0);
        if (!ahead || !side || !radius) {
            return std::unexpected(!ahead ? ahead.error() : !side ? side.error() : radius.error());
        }
        const float reach = *radius + (2.0f * kHoleRim) - kSlack;
        if (std::abs(*side) + reach > width * 0.5f || *ahead < reach || *ahead + reach > length) {
            return std::unexpected(p.error_at(node.source(), "a hole is too near the track's edge"));
        }
        if (std::ranges::any_of(result, [&](const Hole& other) {
                const float apart = other.radius + reach;
                return std::abs(*side - other.side) < apart && std::abs(*ahead - other.ahead) < apart;
            })) {
            return std::unexpected(p.error_at(node.source(), "a hole is too near another"));
        }
        result.push_back({.ahead = *ahead, .side = *side, .radius = *radius});
    }
    return result;
}

std::string holes_text(std::span<const Hole> holes)
{
    std::string text = "holes = [";
    for (std::size_t i = 0; i < holes.size(); ++i) {
        std::format_to(std::back_inserter(text), "{}[{}, {}, {}]", i > 0 ? ", " : "", holes[i].ahead, holes[i].side,
                       holes[i].radius);
    }
    return text + "]\n";
}

constexpr std::array<std::string_view, 4> kRailSideNames{"none", "left", "right", "both"}; // RailSides' order

// Along its middle.
float bend_length(const Bend& bend)
{
    return glm::radians(std::abs(bend.angle)) * bend.radius;
}

std::expected<Bend, std::string> parse_bend(const Parser& p, const toml::table& t)
{
    constexpr std::string_view kWhat = "a [[bend]]";
    if (auto ok = p.check_keys(t, {"position", "radius", "angle", "width", "yaw", "drop", "bank", "rails",
                                   "rail_height", "holes"}, kWhat); !ok) {
        return std::unexpected(std::move(ok.error()));
    }
    auto position = p.vec3(t, "position", kWhat, -kMaxCoordinate, kMaxCoordinate);
    auto radius = p.number(t, "radius", kWhat, 1.0, kMaxSize);
    auto angle = p.number(t, "angle", kWhat, -270.0, 270.0);
    auto width = p.number(t, "width", kWhat, 0.5, 20.0);
    if (!position || !radius || !angle || !width) {
        return std::unexpected(!position ? position.error()
                               : !radius ? radius.error()
                               : !angle  ? angle.error()
                                         : width.error());
    }
    if (std::abs(*angle) < 5.0f) {
        return std::unexpected(p.error_at(t.source(), "a bend must turn by at least 5 degrees"));
    }
    // Its boards narrow towards the inside, where they still need room for their bevels.
    if (*radius < (*width * 0.5f) + 0.5f) {
        return std::unexpected(p.error_at(t.source(), "a bend's 'radius' must be at least half its 'width' plus 0.5 m"));
    }
    Bend bend{.position = *position, .radius = *radius, .angle = *angle, .width = *width};
    for (const auto& [key, min, max, value] : {std::tuple{std::string_view{"yaw"}, -360.0, 360.0, &bend.yaw},
                                               std::tuple{std::string_view{"drop"}, 0.0, 100.0, &bend.drop},
                                               std::tuple{std::string_view{"bank"}, 0.0, kMaxLean, &bend.bank},
                                               std::tuple{std::string_view{"rail_height"}, 0.05, 2.0, &bend.rail_height}}) {
        if (const toml::node* node = t.get(key); node != nullptr) {
            auto number = p.number(*node, key, min, max);
            if (!number) {
                return std::unexpected(std::move(number.error()));
            }
            *value = *number;
        }
    }
    if (const toml::node* rails = t.get("rails"); rails != nullptr) {
        const std::string_view text = rails->value<std::string_view>().value_or("");
        const auto side = static_cast<std::size_t>(std::ranges::find(kRailSideNames, text) - kRailSideNames.begin());
        if (side == kRailSideNames.size()) {
            return std::unexpected(p.error_at(rails->source(), R"('rails' must be "none", "left", "right" or "both")"));
        }
        bend.rails = static_cast<RailSides>(side);
    }
    if (const toml::node* holes = t.get("holes"); holes != nullptr) {
        auto read = parse_holes(p, *holes, bend.width, bend_length(bend));
        if (!read) {
            return std::unexpected(std::move(read.error()));
        }
        bend.holes = std::move(*read);
    }
    return bend;
}

std::expected<Twist, std::string> parse_twist(const Parser& p, const toml::table& t)
{
    constexpr std::string_view kWhat = "a [[twist]]";
    if (auto ok = p.check_keys(t, {"position", "width", "length", "drop", "bank", "rolls", "direction", "holes"},
                               kWhat); !ok) {
        return std::unexpected(std::move(ok.error()));
    }
    auto position = p.vec3(t, "position", kWhat, -kMaxCoordinate, kMaxCoordinate);
    auto width = p.number(t, "width", kWhat, 0.2, 20.0);
    auto length = p.number(t, "length", kWhat, 1.0, kMaxSize);
    auto drop = p.number(t, "drop", kWhat, 0.0, 100.0);
    auto bank = p.number(t, "bank", kWhat, -kMaxLean, kMaxLean);
    auto rolls = p.number(t, "rolls", kWhat, 1.0, 20.0);
    auto direction = parse_direction(p, t);
    if (!position) {
        return std::unexpected(std::move(position.error()));
    }
    for (const auto* number : {&width, &length, &drop, &bank, &rolls}) {
        if (!*number) {
            return std::unexpected(number->error());
        }
    }
    if (!direction) {
        return std::unexpected(std::move(direction.error()));
    }
    if (*rolls != std::floor(*rolls)) {
        return std::unexpected(p.error_at(t.source(), "a twist's 'rolls' must be a whole number"));
    }
    Twist twist{.position = *position, .width = *width, .length = *length, .drop = *drop, .bank = *bank,
                .rolls = static_cast<int>(*rolls), .direction = *direction, .holes = {}};
    if (const toml::node* holes = t.get("holes"); holes != nullptr) {
        auto read = parse_holes(p, *holes, twist.width, twist.length);
        if (!read) {
            return std::unexpected(std::move(read.error()));
        }
        twist.holes = std::move(*read);
    }
    return twist;
}

std::expected<Board, std::string> parse_board(const Parser& p, const toml::table& t)
{
    constexpr std::string_view kWhat = "a [[board]]";
    if (auto ok = p.check_keys(t, {"position", "width", "length", "drop", "direction", "holes"}, kWhat); !ok) {
        return std::unexpected(std::move(ok.error()));
    }
    auto position = p.vec3(t, "position", kWhat, -kMaxCoordinate, kMaxCoordinate);
    auto width = p.number(t, "width", kWhat, 1.0, 20.0);
    auto length = p.number(t, "length", kWhat, 1.0, kMaxSize);
    auto drop = p.number(t, "drop", kWhat, 0.0, 100.0);
    auto direction = parse_direction(p, t);
    auto holes = p.require(t, "holes", kWhat);
    if (!position || !direction || !holes) {
        return std::unexpected(!position ? position.error() : !direction ? direction.error() : holes.error());
    }
    for (const auto* number : {&width, &length, &drop}) {
        if (!*number) {
            return std::unexpected(number->error());
        }
    }
    Board board{.position = *position, .width = *width, .length = *length, .drop = *drop, .direction = *direction,
                .holes = {}};
    auto read = parse_holes(p, **holes, board.width, board.length);
    if (!read) {
        return std::unexpected(std::move(read.error()));
    }
    board.holes = std::move(*read);
    return board;
}

std::expected<Loop, std::string> parse_loop(const Parser& p, const toml::table& t)
{
    constexpr std::string_view kWhat = "a [[loop]]";
    if (auto ok = p.check_keys(t, {"position", "radius", "width", "shift", "direction"}, kWhat); !ok) {
        return std::unexpected(std::move(ok.error()));
    }
    auto position = p.vec3(t, "position", kWhat, -kMaxCoordinate, kMaxCoordinate);
    auto radius = p.number(t, "radius", kWhat, 1.0, 20.0);
    auto width = p.number(t, "width", kWhat, 0.5, 20.0);
    auto shift = p.number(t, "shift", kWhat, -20.0, 20.0);
    auto direction = parse_direction(p, t);
    if (!position || !direction) {
        return std::unexpected(!position ? position.error() : direction.error());
    }
    for (const auto* number : {&radius, &width, &shift}) {
        if (!*number) {
            return std::unexpected(number->error());
        }
    }
    if (std::abs(*shift) < *width) {
        return std::unexpected(p.error_at(t.source(),
                                          "a loop's 'shift' must be at least its 'width', or it runs into itself"));
    }
    return Loop{.position = *position, .radius = *radius, .width = *width, .shift = *shift, .direction = *direction};
}

std::expected<WireRail, std::string> parse_wire(const Parser& p, const toml::table& t)
{
    constexpr std::string_view kWhat = "a [[wire]]";
    if (auto ok = p.check_keys(t, {"position", "yaw", "drop", "bank", "mouth", "legs"}, kWhat); !ok) {
        return std::unexpected(std::move(ok.error()));
    }
    auto position = p.vec3(t, "position", kWhat, -kMaxCoordinate, kMaxCoordinate);
    if (!position) {
        return std::unexpected(std::move(position.error()));
    }
    WireRail rail{.position = *position, .legs = {}};
    const std::array<std::tuple<std::string_view, double, double, float*>, 4> numbers{{{"yaw", -360.0, 360.0, &rail.yaw},
                                                                                       {"drop", 0.0, 100.0, &rail.drop},
                                                                                       {"bank", 0.0, kMaxWireBank,
                                                                                           &rail.bank},
                                                                                       {"mouth", 0.0, 10.0, &rail.mouth}}};
    for (const auto& [key, low, high, value] : numbers) {
        auto number = p.number(t, key, kWhat, low, high);
        if (!number) {
            return std::unexpected(std::move(number.error()));
        }
        *value = *number;
    }
    auto node = p.require(t, "legs", kWhat);
    if (!node) {
        return std::unexpected(std::move(node.error()));
    }
    const toml::array* legs = (*node)->as_array();
    if (legs == nullptr || legs->empty() || legs->size() > 64) {
        return std::unexpected(p.error_at((*node)->source(), "'legs' must be an array of 1 to 64 [length, angle] pairs"));
    }
    for (const toml::node& each : *legs) {
        const toml::array* pair = each.as_array();
        if (pair == nullptr || pair->size() != 2) {
            return std::unexpected(p.error_at(each.source(), "a leg must be [length, angle]"));
        }
        auto length = p.number(*pair->get(0), "length", 0.1, 200.0);
        auto angle = p.number(*pair->get(1), "angle", -1440.0, 1440.0);
        if (!length || !angle) {
            return std::unexpected(!length ? length.error() : angle.error());
        }
        rail.legs.push_back({.length = *length, .angle = *angle});
    }
    if (wire_length(rail) < 4.0f + kWireMouth) {
        return std::unexpected(p.error_at((*node)->source(),
                                          std::format("a [[wire]] must be at least {} m long", 4.0f + kWireMouth)));
    }
    if (rail.mouth > 0.0f && (rail.legs.front().angle != 0.0f || rail.legs.front().length < kWireMouth)) {
        return std::unexpected(p.error_at((*node)->source(),
                                          std::format("a [[wire]] with a 'mouth' must start with a straight leg of {} m or more", kWireMouth)));
    }
    return rail;
}

std::expected<Hill, std::string> parse_hill(const Parser& p, const toml::table& t)
{
    constexpr std::string_view kWhat = "a [[hill]]";
    if (auto ok = p.check_keys(t, {"position", "width", "length", "rise", "direction"}, kWhat); !ok) {
        return std::unexpected(std::move(ok.error()));
    }
    auto position = p.vec3(t, "position", kWhat, -kMaxCoordinate, kMaxCoordinate);
    auto width = p.number(t, "width", kWhat, 0.2, kMaxSize);
    auto length = p.number(t, "length", kWhat, 1.0, kMaxSize);
    if (!position || !width || !length) {
        return std::unexpected(!position ? position.error() : !width ? width.error() : length.error());
    }
    // At its steepest a hill rises pi x rise / length: up to 57 degrees.
    auto rise = p.number(t, "rise", kWhat, 0.05, 0.5 * static_cast<double>(*length));
    if (!rise) {
        return std::unexpected(std::move(rise.error()));
    }
    auto direction = parse_direction(p, t);
    if (!direction) {
        return std::unexpected(std::move(direction.error()));
    }
    return Hill{.position = *position, .width = *width, .length = *length, .rise = *rise, .direction = *direction};
}

std::expected<Block, std::string> parse_block(const Parser& p, const toml::table& t)
{
    constexpr std::string_view kWhat = "a [[block]]";
    if (auto ok = p.check_keys(t, {"position", "size"}, kWhat); !ok) {
        return std::unexpected(std::move(ok.error()));
    }
    auto position = p.vec3(t, "position", kWhat, -kMaxCoordinate, kMaxCoordinate);
    if (!position) {
        return std::unexpected(std::move(position.error()));
    }
    auto size = p.vec3(t, "size", kWhat, 0.1, kMaxSize);
    if (!size) {
        return std::unexpected(std::move(size.error()));
    }
    return Block{.position = *position, .size = *size};
}

std::expected<Rail, std::string> parse_rail(const Parser& p, const toml::table& t)
{
    constexpr std::string_view kWhat = "a [[rail]]";
    if (auto ok = p.check_keys(t, {"position", "length", "height", "width", "yaw", "rise"}, kWhat); !ok) {
        return std::unexpected(std::move(ok.error()));
    }
    auto position = p.vec3(t, "position", kWhat, -kMaxCoordinate, kMaxCoordinate);
    if (!position) {
        return std::unexpected(std::move(position.error()));
    }
    auto length = p.number(t, "length", kWhat, 0.2, kMaxSize);
    if (!length) {
        return std::unexpected(std::move(length.error()));
    }
    Rail rail{.position = *position, .length = *length};
    // A rail is a lip, not a wall (a block is that): at most as tall as the marble. At least three bevels thick.
    float yaw_degrees = 0.0f;
    for (const auto& [key, min, max, value] : {std::tuple{std::string_view{"height"}, 0.05, 1.0, &rail.height},
                                               std::tuple{std::string_view{"width"}, 0.05, 1.0, &rail.width},
                                               std::tuple{std::string_view{"rise"}, -100.0, 100.0, &rail.rise},
                                               std::tuple{std::string_view{"yaw"}, -360.0, 360.0, &yaw_degrees}}) {
        if (const toml::node* node = t.get(key); node != nullptr) {
            auto number = p.number(*node, key, min, max);
            if (!number) {
                return std::unexpected(std::move(number.error()));
            }
            *value = *number;
        }
    }
    // Its ends are upright: the steeper it is, the more of them the bevel takes.
    if (rail.height < 2.2f * kRailBevel * std::hypot(rail.length, rail.rise) / rail.length) {
        return std::unexpected(p.error_at(t.source(), "a [[rail]] this low can't be this steep"));
    }
    rail.yaw = glm::radians(yaw_degrees);
    return rail;
}

// Shortest time a mover may take for one leg of its travel: quicker reads as random, not timing (GAME_DESIGN §4).
constexpr double kMinMoverLeg = 0.25;

std::expected<Mover, std::string> parse_mover(const Parser& p, const toml::table& t)
{
    constexpr std::string_view kWhat = "a [[mover]]";
    if (auto ok = p.check_keys(t, {"position", "size", "travel", "period", "dwell", "phase"}, kWhat); !ok) {
        return std::unexpected(std::move(ok.error()));
    }
    auto position = p.vec3(t, "position", kWhat, -kMaxCoordinate, kMaxCoordinate);
    if (!position) {
        return std::unexpected(std::move(position.error()));
    }
    auto size = p.vec3(t, "size", kWhat, 0.05, kMaxSize);
    if (!size) {
        return std::unexpected(std::move(size.error()));
    }
    if (size->x < 0.2f || size->z < 0.2f) {
        return std::unexpected(p.error_at(t.source(), "a mover must be at least 0.2 m wide and long"));
    }
    auto travel = p.vec3(t, "travel", kWhat, -kMaxSize, kMaxSize);
    if (!travel) {
        return std::unexpected(std::move(travel.error()));
    }
    auto period = p.number(t, "period", kWhat, 1.0, 600.0);
    if (!period) {
        return std::unexpected(std::move(period.error()));
    }
    Mover mover{.position = *position, .size = *size, .travel = *travel, .period = *period};
    const double longest_dwell = (static_cast<double>(*period) / 2.0) - kMinMoverLeg;
    if (const toml::node* dwell = t.get("dwell"); dwell != nullptr) {
        auto value = p.number(*dwell, "dwell", 0.0, longest_dwell);
        if (!value) {
            return std::unexpected(std::move(value.error()));
        }
        mover.dwell = *value;
    } else if (static_cast<double>(mover.dwell) > longest_dwell) {
        return std::unexpected(p.error_at(t.source(), std::format("the default dwell ({} s) leaves too short a travel: "
                                                                  "give a dwell or a longer period", mover.dwell)));
    }
    if (const toml::node* phase = t.get("phase"); phase != nullptr) {
        auto value = p.number(*phase, "phase", -600.0, 600.0);
        if (!value) {
            return std::unexpected(std::move(value.error()));
        }
        mover.phase = *value;
    }
    return mover;
}

// Fastest a spinner may turn: quicker reads as random, not timing (GAME_DESIGN §4); slower is a static bar.
constexpr double kMaxSpinnerSpeed = 360.0; // degrees per second
constexpr double kMinSpinnerSpeed = 5.0;

std::expected<Spinner, std::string> parse_spinner(const Parser& p, const toml::table& t)
{
    constexpr std::string_view kWhat = "a [[spinner]]";
    if (auto ok = p.check_keys(t, {"position", "length", "width", "height", "speed", "direction", "angle", "arms"},
                               kWhat);
        !ok) {
        return std::unexpected(std::move(ok.error()));
    }
    auto position = p.vec3(t, "position", kWhat, -kMaxCoordinate, kMaxCoordinate);
    if (!position) {
        return std::unexpected(std::move(position.error()));
    }
    auto length = p.number(t, "length", kWhat, 0.5, 20.0);
    if (!length) {
        return std::unexpected(std::move(length.error()));
    }
    auto speed = p.number(t, "speed", kWhat, kMinSpinnerSpeed, kMaxSpinnerSpeed);
    if (!speed) {
        return std::unexpected(std::move(speed.error()));
    }
    Spinner spinner{.position = *position, .length = *length, .speed = *speed};
    if (const toml::node* direction = t.get("direction"); direction != nullptr) {
        const std::optional<std::string_view> text = direction->value<std::string_view>();
        if (text == "clockwise") {
            spinner.clockwise = true;
        } else if (text != "counterclockwise") {
            return std::unexpected(
                p.error_at(direction->source(), R"('direction' must be "clockwise" or "counterclockwise")"));
        }
    }
    // The optional numbers: key, range, destination.
    struct Optional {
        std::string_view key;
        double min;
        double max;
        float* value;
    };
    const std::array<Optional, 3> optionals{
        {{.key = "width", .min = 0.1, .max = 2.0, .value = &spinner.width},
         {.key = "height", .min = 0.2, .max = 3.0, .value = &spinner.height},
         {.key = "angle", .min = -360.0, .max = 360.0, .value = &spinner.angle}}};
    for (const Optional& o : optionals) {
        if (const toml::node* node = t.get(o.key); node != nullptr) {
            auto value = p.number(*node, o.key, o.min, o.max);
            if (!value) {
                return std::unexpected(std::move(value.error()));
            }
            *o.value = *value;
        }
    }
    if (const toml::node* arms = t.get("arms"); arms != nullptr) {
        const std::optional<std::int64_t> count = arms->is_integer() ? arms->value<std::int64_t>() : std::nullopt;
        if (!count || *count < 0 || *count > 2) {
            return std::unexpected(p.error_at(arms->source(), "'arms' must be 1 or 2, or 0 for a disk"));
        }
        spinner.arms = static_cast<int>(*count);
    }
    if (spinner.length < spinner.width) {
        return std::unexpected(p.error_at(t.source(), "a spinner's arm must be longer than it is wide"));
    }
    return spinner;
}

std::expected<Peg, std::string> parse_peg(const Parser& p, const toml::table& t)
{
    constexpr std::string_view kWhat = "a [[peg]]";
    if (auto ok = p.check_keys(t, {"position", "radius", "height"}, kWhat); !ok) {
        return std::unexpected(std::move(ok.error()));
    }
    auto position = p.vec3(t, "position", kWhat, -kMaxCoordinate, kMaxCoordinate);
    if (!position) {
        return std::unexpected(std::move(position.error()));
    }
    Peg peg{.position = *position};
    // Thinner than 5 cm reads as a wire, not a peg; the rim rounding needs at least 2.5 times its radius.
    for (const auto& [key, min, max, value] : {std::tuple{std::string_view{"radius"}, 0.05, 1.0, &peg.radius},
                                               std::tuple{std::string_view{"height"}, 0.1, 3.0, &peg.height}}) {
        if (const toml::node* node = t.get(key); node != nullptr) {
            auto number = p.number(*node, key, min, max);
            if (!number) {
                return std::unexpected(std::move(number.error()));
            }
            *value = *number;
        }
    }
    return peg;
}

std::expected<Bumper, std::string> parse_bumper(const Parser& p, const toml::table& t)
{
    constexpr std::string_view kWhat = "a [[bumper]]";
    if (auto ok = p.check_keys(t, {"position", "radius", "kick"}, kWhat); !ok) {
        return std::unexpected(std::move(ok.error()));
    }
    auto position = p.vec3(t, "position", kWhat, -kMaxCoordinate, kMaxCoordinate);
    if (!position) {
        return std::unexpected(std::move(position.error()));
    }
    Bumper bumper{.position = *position};
    for (const auto& [key, min, max, value] : {std::tuple{std::string_view{"radius"}, 0.25, 1.5, &bumper.radius},
                                               std::tuple{std::string_view{"kick"}, 1.0, 15.0, &bumper.kick}}) {
        if (const toml::node* node = t.get(key); node != nullptr) {
            auto number = p.number(*node, key, min, max);
            if (!number) {
                return std::unexpected(std::move(number.error()));
            }
            *value = *number;
        }
    }
    return bumper;
}

} // namespace

std::expected<void, std::string> check_view_direction(glm::vec3 camera, glm::vec3 target)
{
    // The camera looks from `camera` towards `target`: the same point has no direction, and points too far apart
    // (a squared length past float range) none that show_view() could compute either.
    constexpr float kMaxDistance = 1.0e6f;
    const float distance = glm::distance(camera, target);
    if (!(distance >= 0.01f)) { // NaN fails too
        return std::unexpected(std::string{"'target' must differ from its 'camera'"});
    }
    if (!(distance <= kMaxDistance)) {
        return std::unexpected(std::format("'target' may be at most {:.0e} m from its 'camera'", kMaxDistance));
    }
    // The fly camera that shows the view stops short of straight up or down (kiln::FlySettings::max_pitch, 1.5 rad):
    // a steeper view would silently render another direction.
    const glm::vec3 direction = (target - camera) / distance;
    if (std::abs(direction.y) > std::sin(kMaxViewPitch)) {
        return std::unexpected(std::format("direction may be at most {:.1f} degrees up or down",
                                           glm::degrees(kiln::FlySettings{}.max_pitch)));
    }
    return {};
}

namespace {

std::expected<View, std::string> parse_view(const Parser& p, const toml::table& t)
{
    constexpr std::string_view kWhat = "a [[view]]";
    if (auto ok = p.check_keys(t, {"name", "camera", "target", "marble"}, kWhat); !ok) {
        return std::unexpected(std::move(ok.error()));
    }
    auto name = p.require(t, "name", kWhat);
    if (!name) {
        return std::unexpected(std::move(name.error()));
    }
    const std::optional<std::string_view> text = (*name)->value<std::string_view>();
    if (!text || text->empty()) {
        return std::unexpected(p.error_at((*name)->source(), "'name' must be a non-empty string"));
    }
    // Names head rows of the benchmark's Markdown table: no characters that would split a cell or a row.
    const auto plain = [](char ch) {
        return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '-' ||
               ch == '_' || ch == ' ';
    };
    if (!std::ranges::all_of(*text, plain)) {
        return std::unexpected(
            p.error_at((*name)->source(), "'name' may only use letters, digits, '-', '_' and spaces"));
    }
    View view{.name = std::string{*text}};
    for (const auto& [key, value] : {std::pair{std::string_view{"camera"}, &view.camera},
                                     std::pair{std::string_view{"target"}, &view.target},
                                     std::pair{std::string_view{"marble"}, &view.marble}}) {
        auto point = p.vec3(t, key, kWhat, -kMaxCoordinate, kMaxCoordinate);
        if (!point) {
            return std::unexpected(std::move(point.error()));
        }
        *value = *point;
    }
    if (auto direction = check_view_direction(view.camera, view.target); !direction) {
        return std::unexpected(p.error_at(t.source(), "a [[view]]'s " + direction.error()));
    }
    return view;
}

// [start]: a table with only a position.
std::expected<glm::vec3, std::string> parse_point(const Parser& p, const toml::table& root, std::string_view key)
{
    auto table = p.table(root, key);
    if (!table) {
        return std::unexpected(std::move(table.error()));
    }
    const std::string what = std::format("[{}]", key);
    if (auto ok = p.check_keys(**table, {"position"}, what); !ok) {
        return std::unexpected(std::move(ok.error()));
    }
    return p.vec3(**table, "position", what, -kMaxCoordinate, kMaxCoordinate);
}

constexpr std::array<std::string_view, 3> kLessonNames{"roll", "camera", "jump"}; // in Prompt::Lesson's order

std::expected<Prompt, std::string> parse_prompt(const Parser& p, const toml::table& t)
{
    constexpr std::string_view kWhat = "[[prompt]]";
    if (auto ok = p.check_keys(t, {"teaches", "position", "radius"}, kWhat); !ok) {
        return std::unexpected(std::move(ok.error()));
    }
    const std::optional<std::string_view> teaches = t["teaches"].value<std::string_view>();
    const auto lesson = std::ranges::find(kLessonNames, teaches.value_or(""));
    if (lesson == kLessonNames.end()) {
        return std::unexpected(p.error_at(t.source(), R"([[prompt]]: 'teaches' must be "roll", "camera" or "jump")"));
    }
    auto position = p.vec3(t, "position", kWhat, -kMaxCoordinate, kMaxCoordinate);
    if (!position) {
        return std::unexpected(std::move(position.error()));
    }
    auto radius = p.number(t, "radius", kWhat, 0.5, kMaxSize);
    if (!radius) {
        return std::unexpected(std::move(radius.error()));
    }
    return Prompt{.teaches = static_cast<Prompt::Lesson>(lesson - kLessonNames.begin()),
                  .position = *position,
                  .radius = *radius};
}

// ---- Building -----------------------------------------------------------------------------------------------------

float yaw(Direction direction)
{
    constexpr float kQuarter = std::numbers::pi_v<float> / 2.0f;
    switch (direction) {
    case Direction::Forward: return 0.0f;
    case Direction::Back: return 2.0f * kQuarter;
    case Direction::Left: return kQuarter;   // turns -Z towards -X
    case Direction::Right: return -kQuarter; // turns -Z towards +X
    }
    return 0.0f;
}

Bounds vertex_bounds(std::span<const kiln::Vertex> vertices)
{
    Bounds b = kEmptyBounds;
    for (const kiln::Vertex& v : vertices) {
        b.min = glm::min(b.min, v.position);
        b.max = glm::max(b.max, v.position);
    }
    return b;
}

class Builder {
public:
    // Appends one wooden piece; each gets the next plank seed (wood.hpp), so merged pieces don't share a grain.
    // `grain_yaw` turns the grain about +Y with a piece that `transform` turns off the level's axes, `seams` are the
    // sides it shares with neighbouring planks (paint_wood()).
    void add(kiln::MeshData piece, WoodSpecies species, GrainAxis axis, const glm::mat4& transform,
             float grain_yaw = 0.0f, const PlankSeams& seams = {})
    {
        paint_wood(piece, species, axis, next_seed_++, grain_yaw, seams);
        kiln::procgen::append(geometry_.mesh, piece, transform);
    }

    explicit Builder(bool short_planks = false) : short_planks_{short_planks} {}
    [[nodiscard]] bool short_planks() const noexcept { return short_planks_; } // Level::short_planks

    // The next piece added falls by itself, not with the others of its shapes.
    void loose_piece() { loose_.push_back(static_cast<std::uint32_t>(geometry_.mesh.indices.size())); }

    // The open shapes follow one another along what they are of (PieceGroup::long_way).
    void long_way() { long_way_ = true; }

    // Starts a collision shape; the pieces added until the next begin_shape()/finish() are its render pieces.
    // With `more`, all of them are the same pieces' shapes.
    void begin_shape(const CollisionShape& shape, std::span<const CollisionShape> more = {})
    {
        close_shape();
        geometry_.shapes.push_back(shape);
        geometry_.shapes.append_range(more);
        open_shapes_ = 1 + more.size();
        shape_first_vertex_ = geometry_.mesh.vertices.size();
        shape_first_index_ = geometry_.mesh.indices.size();
        open_ = true;
    }

    void end_shape() { close_shape(); }

    // `movers`, `spinners` and `pegs` extend the bounds (and so the default kill height) by where they go.
    [[nodiscard]] LevelGeometry finish(const Level& level, std::vector<MoverGeometry> movers,
                                       std::vector<SpinnerGeometry> spinners, std::vector<PegGeometry> pegs = {})
    {
        close_shape();
        geometry_.bounds = vertex_bounds(geometry_.mesh.vertices);
        for (std::size_t i = 0; i < movers.size(); ++i) {
            const Bounds local = vertex_bounds(movers[i].mesh.vertices);
            for (const glm::vec3& end : {level.movers[i].position, level.movers[i].position + level.movers[i].travel}) {
                geometry_.bounds.min = glm::min(geometry_.bounds.min, local.min + end);
                geometry_.bounds.max = glm::max(geometry_.bounds.max, local.max + end);
            }
        }
        for (std::size_t i = 0; i < spinners.size(); ++i) {
            // Whatever the rotation, the spinner stays within the circle of its farthest vertex from the axis.
            const Spinner& spinner = level.spinners[i];
            float reach = 0.0f;
            float top = 0.0f;
            for (const kiln::Vertex& v : spinners[i].mesh.vertices) {
                reach = std::max(reach, glm::length(glm::vec2{v.position.x, v.position.z}));
                top = std::max(top, v.position.y);
            }
            geometry_.bounds.min = glm::min(geometry_.bounds.min, spinner.position - glm::vec3{reach, 0.0f, reach});
            geometry_.bounds.max = glm::max(geometry_.bounds.max, spinner.position + glm::vec3{reach, top, reach});
        }
        for (std::size_t i = 0; i < pegs.size(); ++i) {
            const Bounds local = vertex_bounds(pegs[i].mesh.vertices);
            geometry_.bounds.min = glm::min(geometry_.bounds.min, local.min + level.pegs[i].position);
            geometry_.bounds.max = glm::max(geometry_.bounds.max, local.max + level.pegs[i].position);
        }
        for (const Bumper& bumper : level.bumpers) {
            const CollisionShape& shape = geometry_.bumpers.emplace_back(build_bumper(bumper)).shape;
            const glm::vec3 half{shape.radius, shape.half_height, shape.radius};
            geometry_.bounds.min = glm::min(geometry_.bounds.min, shape.centre - half);
            geometry_.bounds.max = glm::max(geometry_.bounds.max, shape.centre + half);
        }
        for (const WireRail& rail : level.wires) {
            const Bounds wire = vertex_bounds(geometry_.wires.emplace_back(wire_mesh(rail)).vertices);
            geometry_.bounds.min = glm::min(geometry_.bounds.min, wire.min);
            geometry_.bounds.max = glm::max(geometry_.bounds.max, wire.max);
        }
        geometry_.movers = std::move(movers);
        geometry_.pegs = std::move(pegs);
        geometry_.spinners = std::move(spinners);
        geometry_.kill_height = level.kill_height.value_or(geometry_.bounds.min.y - kKillDepth);
        return std::move(geometry_);
    }

private:
    void close_shape()
    {
        if (open_) {
            geometry_.piece_bounds.insert(geometry_.piece_bounds.end(), open_shapes_,
                                          vertex_bounds(std::span{geometry_.mesh.vertices}.subspan(shape_first_vertex_)));
            open_ = false;
            geometry_.groups.push_back({.first_index = static_cast<std::uint32_t>(shape_first_index_),
                                        .index_count = static_cast<std::uint32_t>(geometry_.mesh.indices.size() - shape_first_index_),
                                        .first_shape = static_cast<std::uint32_t>(geometry_.shapes.size() - open_shapes_),
                                        .shape_count = static_cast<std::uint32_t>(open_shapes_),
                                        .long_way = std::exchange(long_way_, false),
                                        .planks = std::exchange(loose_, {})});
        }
    }

    LevelGeometry geometry_;
    std::uint32_t next_seed_ = 0;
    std::size_t shape_first_vertex_ = 0;
    std::size_t shape_first_index_ = 0;
    std::size_t open_shapes_ = 1;
    bool short_planks_;
    bool long_way_ = false;
    std::vector<std::uint32_t> loose_; // where those pieces of the open shapes start
    bool open_ = false;
};

// How a platform is laid: rows of planks along its longer horizontal side, `kTargetPlankWidth` wide, each row made
// of `pieces` planks no longer than kMaxPlankLength, joints staggered by thirds of a plank.
struct PlankLayout {
    bool along_z = true;
    float length = 0.0f; // along the planks
    float across = 0.0f;
    int rows = 1;
    int pieces = 1;
};

PlankLayout plank_layout(const glm::vec3& size)
{
    PlankLayout l;
    l.along_z = size.z >= size.x;
    l.length = l.along_z ? size.z : size.x;
    l.across = l.along_z ? size.x : size.z;
    l.rows = std::max(1, static_cast<int>(std::lround(l.across / kTargetPlankWidth)));
    l.pieces = std::max(1, static_cast<int>(std::ceil(l.length / kMaxPlankLength)));
    return l;
}

// The row's shift in thirds of a plank (0 when the row is one plank).
int row_shift(const PlankLayout& l, int row)
{
    return l.pieces > 1 ? kRowShiftThirds[static_cast<std::size_t>(row) % kRowShiftThirds.size()] : 0;
}

// Planks a platform is laid from: a shifted row has one more (cut short at both ends).
int platform_plank_count(const glm::vec3& size)
{
    const PlankLayout l = plank_layout(size);
    int count = 0;
    for (int row = 0; row < l.rows; ++row) {
        count += l.pieces + (row_shift(l, row) > 0 ? 1 : 0);
    }
    return count;
}

int ramp_plank_count(float width)
{
    return std::max(1, static_cast<int>(std::lround(width / kTargetPlankWidth)));
}

// A banked platform's tilt about its longer axis, through its top face's centre (Platform::bank's sign convention).
glm::quat bank_rotation(const Platform& platform)
{
    const PlankLayout l = plank_layout(platform.size);
    // A right-handed turn about +Z raises +X; about +X it lowers +Z, so that one turns the other way.
    return l.along_z ? glm::angleAxis(platform.bank, glm::vec3{0.0f, 0.0f, 1.0f})
                     : glm::angleAxis(-platform.bank, glm::vec3{1.0f, 0.0f, 0.0f});
}

// Calls `lay(from, to, first, last)` for each plank of a row of the layout, in metres from the row's low end.
template <class Lay>
void each_plank(const PlankLayout& l, int row, const Lay& lay)
{
    // Cuts along the row in whole thirds of a plank: the first plank is `shift` thirds long when the row is shifted, so
    // neighbouring rows never share a joint. Integer cuts end exactly at the row's end.
    const int thirds = kStaggerThirds * l.pieces;
    const int shift = row_shift(l, row);
    int from = 0;
    while (from < thirds) {
        const int to = std::min(from == 0 && shift > 0 ? shift : from + kStaggerThirds, thirds);
        const float start = l.length * static_cast<float>(from) / static_cast<float>(thirds);
        const float end = to == thirds ? l.length : l.length * static_cast<float>(to) / static_cast<float>(thirds);
        lay(start, end, from == 0, to == thirds);
        from = to;
    }
}

// A halfpipe's rows round the pipe, each planks laid along it.
PlankLayout halfpipe_layout(const Halfpipe& pipe)
{
    return {.along_z = pipe.direction == Direction::Forward || pipe.direction == Direction::Back,
            .length = std::hypot(pipe.length, pipe.drop),
            .rows = std::max(1, static_cast<int>(std::ceil(((pipe.to - pipe.from) / kMaxStaveTurn) - 1e-3f))),
            .pieces = std::max(1, static_cast<int>(std::ceil(std::hypot(pipe.length, pipe.drop) / kMaxStaveLength)))};
}

int halfpipe_plank_count(const Halfpipe& pipe)
{
    const PlankLayout l = halfpipe_layout(pipe);
    int count = 0;
    for (int row = 0; row < l.rows; ++row) {
        count += l.pieces + (row_shift(l, row) > 0 ? 1 : 0);
    }
    return count;
}

// A platform: maple planks (plank_layout()), meeting in shallow bevel grooves like the test scene's floor. Banked, the
// whole slab turns about its top face's centre line.
void build_platform(Builder& b, const Platform& platform, WoodSpecies species = WoodSpecies::Maple)
{
    const glm::vec3 half = platform.size * 0.5f;
    const glm::quat bank = bank_rotation(platform);
    const glm::vec3 centre = platform.position - (bank * glm::vec3{0.0f, half.y, 0.0f});
    b.begin_shape({.kind = CollisionShape::Kind::Box, .centre = centre, .rotation = bank, .half_extents = half,
                   .convex_radius = kPlankBevel});
    const glm::mat4 to_level = glm::translate(glm::mat4{1.0f}, centre) * glm::mat4_cast(bank);

    const PlankLayout l = plank_layout(platform.size);
    const float row_width = l.across / static_cast<float>(l.rows);
    const GrainAxis axis = l.along_z ? GrainAxis::Z : GrainAxis::X;

    for (int row = 0; row < l.rows; ++row) {
        const float offset_across = (-l.across * 0.5f) + ((static_cast<float>(row) + 0.5f) * row_width);
        each_plank(l, row, [&](float start, float end, bool first, bool last) {
            const float piece_length = end - start;
            const float offset_along = (-l.length * 0.5f) + start + (piece_length * 0.5f);
            const PlankSeams seams{.across_low = row > 0,
                                   .across_high = row + 1 < l.rows,
                                   .along_low = !first,
                                   .along_high = !last,
                                   .bank = platform.bank,
                                   .across = (l.along_z ? kAxisX : kAxisZ) * (2.0f / row_width),
                                   .along = (l.along_z ? kAxisZ : kAxisX) * (2.0f / piece_length)};
            // The plank reaches past its seams, not past the platform's outer edges, so its centre can move.
            const float low_across = seams.across_low ? kSeamOverlap : 0.0f;
            const float high_across = seams.across_high ? kSeamOverlap : 0.0f;
            const float low_along = seams.along_low ? kSeamOverlap : 0.0f;
            const float high_along = seams.along_high ? kSeamOverlap : 0.0f;
            const float half_across = (row_width + low_across + high_across) * 0.5f;
            const float half_along = (piece_length + low_along + high_along) * 0.5f;
            const float centre_across = offset_across + ((high_across - low_across) * 0.5f);
            const float centre_along = offset_along + ((high_along - low_along) * 0.5f);
            const glm::vec3 piece_half = l.along_z ? glm::vec3{half_across, half.y, half_along}
                                                   : glm::vec3{half_along, half.y, half_across};
            const glm::vec3 offset = l.along_z ? glm::vec3{centre_across, 0.0f, centre_along}
                                               : glm::vec3{centre_along, 0.0f, centre_across};
            b.add(kiln::procgen::bevelled_box(piece_half, kPlankBevel), species, axis,
                  to_level * glm::translate(glm::mat4{1.0f}, offset), 0.0f,
                  seams);
        });
    }
}

// A ramp: planks running up the slope, side by side across its width, like a platform's rows. One collision ramp.
void build_ramp(Builder& b, const Ramp& ramp)
{
    const kiln::procgen::RampDesc desc{.width = ramp.width,
                                       .length = ramp.length,
                                       .rise = ramp.rise,
                                       .low_height = ramp.thickness,
                                       .radius = kPlankBevel};
    const glm::quat rotation = glm::angleAxis(yaw(ramp.direction), glm::vec3{0.0f, 1.0f, 0.0f});
    // procgen::ramp() is centred on its sharp box; its low edge's top centre is at (0, low_height - h/2, length/2).
    const float height = ramp.thickness + ramp.rise;
    const glm::vec3 centre =
        ramp.position - (rotation * glm::vec3{0.0f, ramp.thickness - (height * 0.5f), ramp.length * 0.5f});
    b.begin_shape({.kind = CollisionShape::Kind::Ramp, .centre = centre, .rotation = rotation, .ramp = desc,
                   .convex_radius = kPlankBevel});

    const bool along_z = ramp.direction == Direction::Forward || ramp.direction == Direction::Back;
    const int rows = ramp_plank_count(ramp.width);
    kiln::procgen::RampDesc plank = desc;
    const float row_width = ramp.width / static_cast<float>(rows);
    const glm::mat4 to_level = glm::translate(glm::mat4{1.0f}, centre) * glm::mat4_cast(rotation);
    // Whether the rows, laid towards the ramp's own +X, run towards the level's positive axis: +X turned by the yaw.
    const glm::vec3 across = rotation * glm::vec3{1.0f, 0.0f, 0.0f};
    const bool rows_ascend = across.x + across.z > 0.0f;
    for (int row = 0; row < rows; ++row) {
        // Past its seams, not past the ramp's outer sides, as on a platform.
        const float left = row > 0 ? kSeamOverlap : 0.0f;
        const float right = row + 1 < rows ? kSeamOverlap : 0.0f;
        plank.width = row_width + left + right;
        const float x = (-ramp.width * 0.5f) + ((static_cast<float>(row) + 0.5f) * row_width) + (0.5f * (right - left));
        b.add(kiln::procgen::ramp(plank), WoodSpecies::Maple, along_z ? GrainAxis::Z : GrainAxis::X,
              to_level * glm::translate(glm::mat4{1.0f}, glm::vec3{x, 0.0f, 0.0f}), 0.0f,
              {.across_low = rows_ascend ? row > 0 : row + 1 < rows,
               .across_high = rows_ascend ? row + 1 < rows : row > 0,
               .across = kAxisX * ((rows_ascend ? 2.0f : -2.0f) / row_width)});
    }
}

// A halfpipe: rows of planks round the pipe, each one long collision box. A row's box is as wide as the pipe's outside,
// so neighbours meet there and cross on the inside, where each one's edge lies buried in the next: no gaps, no grooves
// to roll over.
void build_halfpipe(Builder& b, const Halfpipe& pipe)
{
    const PlankLayout l = halfpipe_layout(pipe);
    const float turn = (pipe.to - pipe.from) / static_cast<float>(l.rows);
    const float half_inside = pipe.radius * std::tan(turn * 0.5f);
    const glm::vec3 half{(pipe.radius + kStaveThickness) * std::tan(turn * 0.5f), kStaveThickness * 0.5f, l.length * 0.5f};
    // The pipe's own space runs along -Z; pitched down, then turned.
    const glm::quat heading = glm::angleAxis(yaw(pipe.direction), glm::vec3{0.0f, 1.0f, 0.0f});
    const glm::quat along = heading * glm::angleAxis(-std::atan2(pipe.drop, pipe.length), kAxisX);
    const GrainAxis axis = l.along_z ? GrainAxis::Z : GrainAxis::X;
    // Seams are named by the level's axes: whether the pipe's own +X and +Z run towards the positive ones.
    const glm::vec3 right = heading * kAxisX;
    const glm::vec3 back = heading * kAxisZ;
    const float right_sign = right.x + right.z > 0.0f ? 1.0f : -1.0f;
    const float back_sign = back.x + back.z > 0.0f ? 1.0f : -1.0f;
    for (int row = 0; row < l.rows; ++row) {
        const float angle = pipe.from + ((static_cast<float>(row) + 0.5f) * turn);
        const glm::quat rotation = along * glm::angleAxis(angle, kAxisZ);
        const glm::vec3 centre = pipe.position + (along * glm::vec3{0.0f, pipe.radius, -half.z}) -
                                 (rotation * glm::vec3{0.0f, pipe.radius + half.y, 0.0f});
        b.begin_shape({.kind = CollisionShape::Kind::Box, .centre = centre, .rotation = rotation, .half_extents = half,
                       .convex_radius = kPlankBevel});
        const glm::mat4 to_level = glm::translate(glm::mat4{1.0f}, centre) * glm::mat4_cast(rotation);
        const bool low = row > 0;
        const bool high = row + 1 < l.rows;
        each_plank(l, row, [&](float start, float end, bool first, bool last) {
            const float front = first ? 0.0f : kSeamOverlap;
            const float rear = last ? 0.0f : kSeamOverlap;
            const glm::vec3 plank{half.x, half.y, (end - start + front + rear) * 0.5f};
            const float z = -half.z + ((start - front + end + rear) * 0.5f);
            b.add(kiln::procgen::bevelled_box(plank, kPlankBevel), WoodSpecies::Maple, axis,
                  to_level * glm::translate(glm::mat4{1.0f}, glm::vec3{0.0f, 0.0f, z}), 0.0f,
                  {.across_low = right_sign > 0.0f ? low : high,
                   .across_high = right_sign > 0.0f ? high : low,
                   .along_low = back_sign > 0.0f ? !first : !last,
                   .along_high = back_sign > 0.0f ? !last : !first,
                   .bank = angle * right_sign,
                   .across = kAxisX * (right_sign / half_inside),
                   .along = kAxisZ * (back_sign * 2.0f / (end - start))});
        });
    }
}

// A bend's boards: about as wide as a platform's planks along its outside.
int bend_board_count(const Bend& bend)
{
    const float outside = glm::radians(std::abs(bend.angle)) * (bend.radius + (bend.width * 0.5f));
    return std::max(1, static_cast<int>(std::ceil((outside / kTargetPlankWidth) - 1e-3f)));
}

// A hill's: as wide, and none turns further from the one before than a halfpipe's.
int hill_board_count(const Hill& hill)
{
    constexpr float kPi = std::numbers::pi_v<float>;
    const float sharpest = 2.0f * kPi * kPi * hill.rise / (hill.length * hill.length); // per metre, at its top and ends
    const float board = std::min(kTargetPlankWidth, kMaxStaveTurn / sharpest);
    return std::max(4, static_cast<int>(std::ceil((hill.length / board) - 1e-3f)));
}

// Lays track with holes, its planks along it or across. `yaw_at` is which way it runs there.
void build_holed(Builder& b, HoledTrack track, bool planks_along, const std::function<float(float ahead)>& yaw_at)
{
    constexpr float kShort = 1.4f; // m
    const bool short_planks = b.short_planks();
    if (short_planks) {
        track.longest = glm::min(track.longest, glm::vec2{kShort});
    }
    std::vector<CollisionShape> shapes;
    for (std::array<glm::vec3, 8> corners : holed_hulls(track, kPlankBevel)) {
        const glm::vec3 centre = corners[0];
        for (glm::vec3& corner : corners) {
            corner -= centre;
        }
        shapes.push_back({.kind = CollisionShape::Kind::Hull, .centre = centre, .convex_radius = kPlankBevel,
                          .corners = corners});
    }
    b.begin_shape(shapes.front(), std::span{shapes}.subspan(1));
    const kiln::MeshData mesh = holed_mesh(track);
    const float across = planks_along ? track.width : track.length;
    const float from = planks_along ? -track.width * 0.5f : 0.0f;
    const int planks = std::max(1, static_cast<int>(std::lround(across / kTargetPlankWidth)));
    const float each = across / static_cast<float>(planks);
    for (int i = 0; i < planks; ++i) {
        const float low = from + (each * static_cast<float>(i));
        kiln::MeshData plank = cut_plank(mesh, planks_along ? 0 : 1, low - kSeamOverlap, low + each + kSeamOverlap);
        const float yawed = yaw_at(planks_along ? 0.0f : low + (each * 0.5f));
        const GrainAxis grain = planks_along ? GrainAxis::Z : GrainAxis::X;
        if (!short_planks) {
            if (!plank.vertices.empty()) {
                b.add(std::move(plank), WoodSpecies::Maple, grain, glm::mat4{1.0f}, yawed);
            }
            continue;
        }
        const int along = planks_along ? 1 : 0;
        const float start = planks_along ? 0.0f : -track.width * 0.5f;
        const float end = start + (planks_along ? track.length : track.width);
        const int count = static_cast<int>(std::ceil((end - start) / kShort));
        const float piece = (end - start) / static_cast<float>(count);
        const float stagger = static_cast<float>(i % 3) / 3.0f;
        for (int k = 0; k < (i % 3 == 0 ? count : count + 1); ++k) {
            const float at = start + (piece * (static_cast<float>(k) - stagger));
            const float near = std::max(at, start);
            const float far = std::min(at + piece, end);
            kiln::MeshData cut = cut_plank(plank, along, near - kSeamOverlap, far + kSeamOverlap);
            if (cut.vertices.empty()) {
                continue; // all hole
            }
            close_cuts(cut, track, planks_along ? glm::vec2{low, near} : glm::vec2{near, low},
                       planks_along ? glm::vec2{low + each, far} : glm::vec2{far, low + each});
            b.loose_piece();
            b.add(std::move(cut), WoodSpecies::Maple, grain, glm::mat4{1.0f}, yawed);
        }
    }
}

void build_board(Builder& b, const Board& board)
{
    const glm::quat rotation = glm::angleAxis(yaw(board.direction), glm::vec3{0.0f, 1.0f, 0.0f});
    build_holed(b, {.width = board.width, .length = board.length, .holes = board.holes,
                    .place = [&](float side, float ahead) {
                        return board.position + (rotation * glm::vec3{side, -board.drop * ahead / board.length, -ahead});
                    }},
                true, [&](float) { return yaw(board.direction); });
}

// Neighbours of a bend's, hill's or twist's boards collide as one surface: each hull reaches past the seam by its
// rounding, so the marble doesn't feel the grooves. Not where a hill bends down: the end of one board would stand up
// over the next.

// A board laid across the track. `corner(end, metres, side)` is a place on the surface at its near (0) or far (1) edge,
// moved `metres` past it, `side` metres right of the middle; `height(point)` the surface's height at a point seen from
// above.
template <class Corner, class Height>
void lay_board(Builder& b, float width, bool twisted, float grain_yaw, const Corner& corner, const Height& height)
{
    // Between two edges that aren't parallel no board is flat, and one hull would bulge in its middle: strips bulge less.
    constexpr std::size_t kStrips = 4;
    const std::size_t strips = twisted ? kStrips : 1;
    const glm::vec3 half_down{0.0f, kCurvedThickness * 0.5f, 0.0f};
    const glm::vec3 middle = (corner(0, 0.0f, 0.0f) + corner(1, 0.0f, 0.0f)) * 0.5f;
    const glm::vec3 centre = middle - half_down;
    // Left and right at the near end, then right and left at the far one, `metres` past the seams.
    const auto outline = [&](float metres, float left, float right) {
        return std::array<glm::vec3, 4>{corner(0, metres, left) - middle, corner(0, metres, right) - middle,
                                        corner(1, metres, right) - middle, corner(1, metres, left) - middle};
    };
    std::array<CollisionShape, kStrips> shapes{};
    for (std::size_t strip = 0; strip < strips; ++strip) {
        const float each = width / static_cast<float>(strips);
        const float left = (-width * 0.5f) + (each * static_cast<float>(strip)) - (strip > 0 ? kPlankBevel : 0.0f);
        const float past = strip + 1 < strips ? kPlankBevel : 0.0f;
        const float right = (-width * 0.5f) + (each * static_cast<float>(strip + 1)) + past;
        CollisionShape& shape = shapes[strip];
        shape = {.kind = CollisionShape::Kind::Hull, .centre = centre, .convex_radius = kPlankBevel};
        const std::array<glm::vec3, 4> hull = outline(kPlankBevel, left, right);
        for (std::size_t i = 0; i < hull.size(); ++i) {
            shape.corners[i] = hull[i] - half_down;
            shape.corners[i + hull.size()] = hull[i] + half_down;
        }
    }
    b.begin_shape(shapes.front(), std::span{shapes}.subspan(1, strips - 1));
    // The outline as the prism's profile, then turned to lie down, (x, y, z) to (x, z, -y), and every vertex moved up
    // or down to where a falling or banked track is there.
    std::array<glm::vec2, 4> profile{};
    std::ranges::transform(outline(kSeamOverlap, -width * 0.5f, width * 0.5f), profile.begin(),
                           [](const glm::vec3& v) { return glm::vec2{v.x, -v.z}; });
    kiln::MeshData board = kiln::procgen::rounded_prism(profile, kCurvedThickness, kPlankBevel,
                                                        kiln::procgen::kDefaultBevelSegments);
    for (kiln::Vertex& v : board.vertices) {
        v.position = {v.position.x, v.position.z, -v.position.y};
        v.normal = {v.normal.x, v.normal.z, -v.normal.y};
        constexpr float kNear = 0.05f; // m, to measure the slope over
        const auto up = [&](float x, float z) { return height(middle + v.position + glm::vec3{x, 0.0f, z}) - middle.y; };
        const glm::vec2 slope{(up(kNear, 0.0f) - up(-kNear, 0.0f)) / (2.0f * kNear),
                              (up(0.0f, kNear) - up(0.0f, -kNear)) / (2.0f * kNear)};
        v.position.y += up(0.0f, 0.0f);
        v.normal = glm::normalize(v.normal - (glm::vec3{slope.x, 0.0f, slope.y} * v.normal.y));
    }
    b.add(std::move(board), WoodSpecies::Maple, GrainAxis::X, glm::translate(glm::mat4{1.0f}, centre), grain_yaw);
}

constexpr float kCurvedPiece = 0.4f; // m, how long a flat piece of holed track that is curved may be

void build_bend(Builder& b, const Bend& bend)
{
    if (!bend.holes.empty()) {
        const float length = bend_length(bend);
        const auto angle = [&](float ahead) { return bend.angle * ahead / length; };
        build_holed(b, {.width = bend.width, .length = length, .holes = bend.holes,
                        .place = [&](float side, float ahead) { return bend_place(bend, angle(ahead), side).position; },
                        .longest = glm::vec2{kCurvedPiece}},
                    false, [&](float ahead) { return glm::radians(bend_place(bend, angle(ahead)).yaw); });
        return;
    }
    const int count = bend_board_count(bend);
    const float step = bend.angle / static_cast<float>(count);
    const float inside = bend.radius - (bend.width * 0.5f);
    for (int i = 0; i < count; ++i) {
        const std::array<float, 2> ends{step * static_cast<float>(i),
                                        i + 1 == count ? bend.angle : step * static_cast<float>(i + 1)};
        const auto corner = [&](std::size_t end, float metres, float side) {
            // `metres` on the inside of the bend, in degrees of its turn; never past the bend's ends, however short its
            // inside is.
            const float past = std::copysign(glm::degrees(metres / inside), bend.angle) * (end == 0 ? -1.0f : 1.0f);
            const float angle = std::clamp(ends.at(end) + past, std::min(bend.angle, 0.0f), std::max(bend.angle, 0.0f));
            return bend_place(bend, angle, side).position;
        };
        lay_board(b, bend.width, bend.bank != 0.0f, glm::radians(bend_place(bend, (ends[0] + ends[1]) * 0.5f).yaw), corner,
                  [&](const glm::vec3& point) { return nearest_on_bend(bend, point).y; });
    }
}

int twist_board_count(const Twist& twist)
{
    constexpr float kBoard = 0.4f; // m: narrower than a plank, as each turns a little further than the last
    constexpr int kToRoll = 6; // or the boards' ends might all lie where it is level
    return std::max({4, kToRoll * twist.rolls, static_cast<int>(std::ceil((twist.length / kBoard) - 1e-3f))});
}

void build_twist(Builder& b, const Twist& twist)
{
    if (!twist.holes.empty()) {
        build_holed(b, {.width = twist.width, .length = twist.length, .holes = twist.holes,
                        .place = [&](float side, float ahead) { return twist_place(twist, ahead, side); },
                        .longest = glm::vec2{kCurvedPiece}},
                    false, [&](float) { return yaw(twist.direction); });
        return;
    }
    const int count = twist_board_count(twist);
    const float step = twist.length / static_cast<float>(count);
    for (int i = 0; i < count; ++i) {
        const std::array<float, 2> ends{step * static_cast<float>(i),
                                        i + 1 == count ? twist.length : step * static_cast<float>(i + 1)};
        const auto corner = [&](std::size_t end, float metres, float side) {
            return twist_place(twist, std::clamp(ends.at(end) + (end == 0 ? -metres : metres), 0.0f, twist.length), side);
        };
        lay_board(b, twist.width, true, yaw(twist.direction), corner,
                  [&](const glm::vec3& point) { return nearest_on_twist(twist, point).y; });
    }
}

constexpr int kLoopBoards = 48;

void build_loop(Builder& b, const Loop& loop)
{
    constexpr int kHulls = 3; // to a board: each turn between two flat pieces costs a fast marble speed
    const glm::quat heading = glm::angleAxis(yaw(loop.direction), glm::vec3{0.0f, 1.0f, 0.0f});
    const float half = loop.width * 0.5f;
    // One flat piece from `from` to `to` degrees round it, `metres` longer at both ends: its corners from `centre`, the
    // inner ones last.
    const auto corners_of = [&](float from, float to, float metres, const glm::vec3& centre) {
        const glm::vec3 up = loop_up(loop, (from + to) * 0.5f);
        const float at = glm::radians((from + to) * 0.5f);
        const glm::vec3 along = heading * glm::vec3{0.0f, std::sin(at), -std::cos(at)};
        std::array<glm::vec3, 8> corners{loop_place(loop, from, -half) - (along * metres),
                                         loop_place(loop, from, half) - (along * metres),
                                         loop_place(loop, to, half) + (along * metres),
                                         loop_place(loop, to, -half) + (along * metres)};
        for (std::size_t i = 0; i < 4; ++i) {
            corners[i + 4] = corners[i] - centre;
            corners[i] = corners[i + 4] - (up * kCurvedThickness);
        }
        return corners;
    };
    // Its boards are cut from one smooth surface, bent as it is: flat ones would look like a barrel's staves.
    const float length = glm::radians(360.0f) * loop.radius;
    const auto metres_at = [&](float turned) { return length * turned / 360.0f; };
    const auto turned_at = [&](float metres) { return 360.0f * metres / length; };
    const kiln::MeshData mesh =
        holed_mesh({.width = loop.width, .length = length, .holes = {},
                    .place = [&](float side, float ahead) { return loop_place(loop, turned_at(ahead), side); },
                    .longest = {loop.width / 4.0f, metres_at(3.0f)}, // as many vertices whatever its size
                    .up = [&](float ahead) { return loop_up(loop, turned_at(ahead)); }});
    constexpr float kEach = 360.0f / static_cast<float>(kLoopBoards);
    for (int i = 0; i < kLoopBoards; ++i) {
        const float from = kEach * static_cast<float>(i);
        const glm::vec3 centre = (loop_place(loop, from) + loop_place(loop, from + kEach)) * 0.5f;
        std::array<CollisionShape, kHulls> shapes{};
        for (int k = 0; k < kHulls; ++k) {
            constexpr float kPart = kEach / static_cast<float>(kHulls);
            const float start = from + (kPart * static_cast<float>(k));
            shapes.at(static_cast<std::size_t>(k)) = {.kind = CollisionShape::Kind::Hull, .centre = centre,
                                                      .convex_radius = kPlankBevel,
                                                      .corners = corners_of(start, start + kPart, kPlankBevel, centre)};
        }
        b.begin_shape(shapes.front(), std::span{shapes}.subspan(1));
        b.add(cut_plank(mesh, 1, metres_at(from) - kSeamOverlap, metres_at(from + kEach) + kSeamOverlap), WoodSpecies::Maple,
              GrainAxis::X, glm::mat4{1.0f}, yaw(loop.direction));
    }
}

void build_hill(Builder& b, const Hill& hill)
{
    const int count = hill_board_count(hill);
    const float step = hill.length / static_cast<float>(count);
    const glm::quat rotation = glm::angleAxis(yaw(hill.direction), glm::vec3{0.0f, 1.0f, 0.0f});
    const bool along_z = hill.direction == Direction::Forward || hill.direction == Direction::Back;
    const glm::vec3 ahead = rotation * -kAxisZ;
    const float sign = ahead.x + ahead.z > 0.0f ? 1.0f : -1.0f; // whether it runs towards the level's positive axis
    for (int i = 0; i < count; ++i) {
        const float from = step * static_cast<float>(i);
        const float to = i + 1 == count ? hill.length : step * static_cast<float>(i + 1);
        const float low = hill_height(hill, from);
        const float high = hill_height(hill, to);
        const float slope = (high - low) / (to - from);
        const glm::vec2 middle{(from + to) * 0.5f, ((low + high) * 0.5f) - (kCurvedThickness * 0.5f)};
        // Its side, x ahead and y up from its middle, reaching past the seams.
        const auto side = [&](float before, float after) {
            const float x0 = from - before - middle.x;
            const float x1 = to + after - middle.x;
            const float y0 = low - (slope * before) - middle.y;
            const float y1 = high + (slope * after) - middle.y;
            return std::array<glm::vec2, 4>{glm::vec2{x0, y0 - kCurvedThickness}, glm::vec2{x1, y1 - kCurvedThickness},
                                            glm::vec2{x1, y1}, glm::vec2{x0, y0}};
        };
        const auto hollow = [&](float along) { // whether the hill bends up there
            return along < hill.length * 0.25f || along > hill.length * 0.75f;
        };
        const glm::vec3 centre = hill.position + (ahead * middle.x) + glm::vec3{0.0f, middle.y, 0.0f};
        CollisionShape shape{.kind = CollisionShape::Kind::Hull, .centre = centre, .convex_radius = kPlankBevel};
        const std::array<glm::vec2, 4> hull = side(i > 0 && hollow(from) ? kPlankBevel : 0.0f,
                                                   i + 1 < count && hollow(to) ? kPlankBevel : 0.0f);
        for (std::size_t corner = 0; corner < hull.size(); ++corner) {
            const float half_width = hill.width * 0.5f;
            shape.corners[corner] = rotation * glm::vec3{-half_width, hull[corner].y, -hull[corner].x};
            shape.corners[corner + hull.size()] = rotation * glm::vec3{half_width, hull[corner].y, -hull[corner].x};
        }
        b.begin_shape(shape);
        kiln::MeshData board = kiln::procgen::rounded_prism(side(i > 0 ? kSeamOverlap : 0.0f, i + 1 < count ? kSeamOverlap : 0.0f),
                                                            hill.width, kPlankBevel, kiln::procgen::kDefaultBevelSegments);
        for (kiln::Vertex& v : board.vertices) { // as procgen::ramp()
            v.position = {v.position.z, v.position.y, -v.position.x};
            v.normal = {v.normal.z, v.normal.y, -v.normal.x};
        }
        b.add(std::move(board), WoodSpecies::Maple, along_z ? GrainAxis::X : GrainAxis::Z,
              glm::translate(glm::mat4{1.0f}, centre) * glm::mat4_cast(rotation), 0.0f,
              {.across_low = sign > 0.0f ? i > 0 : i + 1 < count,
               .across_high = sign > 0.0f ? i + 1 < count : i > 0,
               .bank = std::atan(slope) * sign,
               .across = kAxisZ * (-2.0f * sign / (to - from))});
    }
}

void build_block(Builder& b, const Block& block)
{
    const glm::vec3 half = block.size * 0.5f;
    const glm::vec3 centre = block.position + glm::vec3{0.0f, half.y, 0.0f};
    b.begin_shape({.kind = CollisionShape::Kind::Box, .centre = centre, .half_extents = half,
                   .convex_radius = kBlockBevel, .walnut = true});
    b.add(kiln::procgen::bevelled_box(half, kBlockBevel), WoodSpecies::Walnut, GrainAxis::X,
          glm::translate(glm::mat4{1.0f}, centre));
}

// A sloping rail's side, x ahead and y up from its middle.
std::array<glm::vec2, 4> rail_side(const Rail& rail)
{
    const glm::vec2 half{rail.length * 0.5f, rail.height * 0.5f};
    const float up = rail.rise * 0.5f;
    return {glm::vec2{-half.x, -up - half.y}, glm::vec2{half.x, up - half.y}, glm::vec2{half.x, up + half.y},
            glm::vec2{-half.x, -up + half.y}};
}

CollisionShape sloping_rail_shape(const Rail& rail)
{
    const glm::vec3 half{rail.width * 0.5f, rail.height * 0.5f, rail.length * 0.5f};
    const glm::quat rotation = glm::angleAxis(rail.yaw, glm::vec3{0.0f, 1.0f, 0.0f});
    const float up = rail.rise * 0.5f;
    const float along = std::hypot(half.z, up); // half its length, up the slope
    CollisionShape shape{.kind = CollisionShape::Kind::Hull, .centre = rail.position + glm::vec3{0.0f, half.y, 0.0f},
                         .rotation = rotation * glm::angleAxis(std::atan2(up, half.z), kAxisX),
                         .half_extents = {half.x, half.y * half.z / along, along}, .convex_radius = kRailBevel,
                         .walnut = true};
    const std::array<glm::vec2, 4> side = rail_side(rail);
    const glm::quat to_shape = glm::conjugate(shape.rotation) * rotation;
    for (std::size_t corner = 0; corner < side.size(); ++corner) {
        shape.corners[corner] = to_shape * glm::vec3{-half.x, side[corner].y, -side[corner].x};
        shape.corners[corner + side.size()] = to_shape * glm::vec3{half.x, side[corner].y, -side[corner].x};
    }
    return shape;
}

// A bend's rail along its right (`side` 1) or left (-1) edge: one board bent round the curve, upright all along.
void build_bend_rail(Builder& b, const Bend& bend, float side)
{
    const float aside = side * ((bend.width * 0.5f) - kRailInside);
    const float reach = bend.radius - (std::copysign(1.0f, bend.angle) * aside); // from the point it turns about
    const float half_width = kBendRailWidth * 0.5f;
    // It stands in the surface, not on it, where that leans.
    const float foot = -half_width * std::tan(glm::radians(bend.bank));
    const float length = glm::radians(std::abs(bend.angle)) * reach;

    // What it stops the marble with: straight pieces so short that they stay within a centimetre of the curve.
    constexpr float kTurn = 4.0f; // degrees
    const auto pieces = static_cast<std::size_t>(std::ceil(std::abs(bend.angle) / kTurn));
    std::vector<CollisionShape> shapes;
    shapes.reserve(pieces);
    const float each = bend.angle / static_cast<float>(pieces);
    for (std::size_t i = 0; i < pieces; ++i) {
        const float from = each * static_cast<float>(i);
        const glm::vec3 start = bend_place(bend, from, aside).position;
        const glm::vec3 end = bend_place(bend, from + each, aside).position;
        const float flat = glm::length(glm::vec2{end.x - start.x, end.z - start.z});
        const float longer = (flat + (2.0f * kRailBevel)) / flat; // reaching into the next one, so no groove is left
        shapes.push_back(sloping_rail_shape({.position = ((start + end) * 0.5f) + glm::vec3{0.0f, foot, 0.0f},
                                             .length = flat * longer, .height = bend.rail_height - foot,
                                             .width = kBendRailWidth,
                                             .yaw = std::atan2(start.x - end.x, start.z - end.z),
                                             .rise = (end.y - start.y) * longer}));
    }
    b.begin_shape(shapes.front(), std::span{shapes}.subspan(1));
    b.long_way();

    // Its outline seen along it, corners rounded: a place and the way it faces, right and up.
    constexpr int kRound = 3; // steps round a corner
    struct Point {
        glm::vec2 place;
        glm::vec2 normal;
    };
    std::vector<Point> outline;
    const std::array<glm::vec2, 4> corners{glm::vec2{half_width, bend.rail_height}, glm::vec2{-half_width, bend.rail_height},
                                           glm::vec2{-half_width, foot}, glm::vec2{half_width, foot}};
    const glm::vec2 middle{0.0f, (bend.rail_height + foot) * 0.5f};
    for (std::size_t corner = 0; corner < corners.size(); ++corner) {
        const glm::vec2 inner = corners[corner] - (glm::sign(corners[corner] - middle) * kRailBevel);
        for (int step = 0; step <= kRound; ++step) {
            const float angle = glm::radians(90.0f * (static_cast<float>(corner) + (static_cast<float>(step) / static_cast<float>(kRound))));
            const glm::vec2 normal{std::cos(angle), std::sin(angle)};
            outline.push_back({.place = inner + (normal * kRailBevel), .normal = normal});
        }
    }
    kiln::MeshData board;
    const auto ring_size = static_cast<std::uint32_t>(outline.size());
    // A ring of vertices `along` metres from its near end; `inset` shrinks it and turns its normals to that end (`facing` -1
    // at the near one, 1 at the far one).
    const auto ring = [&](float along, float inset, float facing) {
        const float angle = bend.angle * (along / length);
        const BendPlace place = bend_place(bend, angle, aside);
        const float heading = glm::radians(place.yaw);
        const glm::vec3 ahead{-std::sin(heading), 0.0f, -std::cos(heading)};
        const glm::vec3 right{-ahead.z, 0.0f, ahead.x};
        constexpr float kNear = 0.25f; // degrees, to measure its slope over
        const glm::vec3 before = bend_place(bend, angle - kNear, aside).position;
        const glm::vec3 after = bend_place(bend, angle + kNear, aside).position;
        const float slope = std::copysign(1.0f, bend.angle) * (after.y - before.y) / (glm::radians(2.0f * kNear) * reach);
        for (const Point& point : outline) {
            const glm::vec2 at = point.place - (point.normal * inset);
            const glm::vec3 up{0.0f, point.normal.y, 0.0f};
            const glm::vec3 out = (right * point.normal.x) + up - (ahead * slope * point.normal.y);
            board.vertices.push_back({.position = place.position + (right * at.x) + glm::vec3{0.0f, at.y, 0.0f},
                                      .normal = glm::normalize(out + (ahead * facing)), .uv = {-along, aside + at.x}});
        }
    };
    const auto cap = [&](std::uint32_t first, bool near) {
        for (std::uint32_t i = 1; i + 1 < ring_size; ++i) {
            board.indices.append_range(near ? std::array{first, first + i, first + i + 1}
                                       : std::array{first, first + i + 1, first + i});
        }
    };
    constexpr float kFlat = 100.0f; // a normal along the board, as good as
    ring(0.0f, kRailBevel, -kFlat);
    cap(0, true);
    ring(0.0f, kRailBevel, -1.0f);
    constexpr float kStep = 3.0f; // degrees
    const int steps = std::max(static_cast<int>(std::ceil(std::abs(bend.angle) / kStep)), 2);
    for (int i = 0; i <= steps; ++i) {
        const float share = static_cast<float>(i) / static_cast<float>(steps);
        ring(glm::mix(kRailBevel, length - kRailBevel, share), 0.0f, 0.0f);
    }
    ring(length, kRailBevel, 1.0f);
    const auto rings = static_cast<std::uint32_t>(steps) + 3; // but the flat ends'
    for (std::uint32_t i = 0; i + 1 < rings; ++i) {
        for (std::uint32_t k = 0; k < ring_size; ++k) {
            const std::uint32_t next = (k + 1) % ring_size;
            const std::uint32_t a = (ring_size * (i + 1)) + k;
            const std::uint32_t c = (ring_size * (i + 1)) + next;
            board.indices.append_range(std::array{a, a + ring_size, c, c, a + ring_size, c + ring_size});
        }
    }
    const auto end = static_cast<std::uint32_t>(board.vertices.size());
    ring(length, kRailBevel, kFlat);
    cap(end, false);
    b.add(std::move(board), WoodSpecies::Walnut, GrainAxis::Bent, glm::mat4{1.0f});
}

// A rail: one walnut board along its length, standing on its bottom face's centre, turned by its yaw. On a slope it is that
// board pushed up at one end, not tilted.
void build_rail(Builder& b, const Rail& rail)
{
    const glm::vec3 half{rail.width * 0.5f, rail.height * 0.5f, rail.length * 0.5f};
    const glm::quat rotation = glm::angleAxis(rail.yaw, glm::vec3{0.0f, 1.0f, 0.0f});
    const glm::vec3 centre = rail.position + glm::vec3{0.0f, half.y, 0.0f};
    if (rail.rise != 0.0f) {
        const std::array<glm::vec2, 4> side = rail_side(rail);
        b.begin_shape(sloping_rail_shape(rail));
        kiln::MeshData board = kiln::procgen::rounded_prism(side, rail.width, kRailBevel, kiln::procgen::kDefaultBevelSegments);
        for (kiln::Vertex& v : board.vertices) { // as procgen::ramp()
            v.position = {v.position.z, v.position.y, -v.position.x};
            v.normal = {v.normal.z, v.normal.y, -v.normal.x};
        }
        b.add(std::move(board), WoodSpecies::Walnut, GrainAxis::Z, glm::translate(glm::mat4{1.0f}, centre) * glm::mat4_cast(rotation),
              rail.yaw);
        return;
    }
    b.begin_shape({.kind = CollisionShape::Kind::Box, .centre = centre, .rotation = rotation, .half_extents = half,
                   .convex_radius = kRailBevel, .walnut = true});
    b.add(kiln::procgen::bevelled_box(half, kRailBevel), WoodSpecies::Walnut, GrainAxis::Z,
          glm::translate(glm::mat4{1.0f}, centre) * glm::mat4_cast(rotation), rail.yaw);
}

// A spinner at the origin: an arm along +X (both ways with two arms) on a taller hub, both clearing the surface by
// kSpinnerClearance. All of enamelled steel: enamel.frag draws it, and doesn't look at the wood painted on here.
void build_spinner(Builder& b, const Spinner& spinner)
{
    if (spinner.arms == 0) {
        const glm::vec3 centre{0.0f, -kDiskThickness * 0.5f, 0.0f};
        b.begin_shape({.kind = CollisionShape::Kind::Cylinder, .centre = centre, .radius = spinner.length,
                       .half_height = kDiskThickness * 0.5f, .convex_radius = kBlockBevel});
        b.add(kiln::procgen::cylinder({.radius = spinner.length, .height = kDiskThickness, .rim_radius = kBlockBevel,
                                       .segments = 128}),
              WoodSpecies::Maple, GrainAxis::X, glm::translate(glm::mat4{1.0f}, centre));
        return;
    }
    const float arm_length = spinner.arms == 2 ? 2.0f * spinner.length : spinner.length;
    const glm::vec3 arm_half{arm_length * 0.5f, spinner.height * 0.5f, spinner.width * 0.5f};
    const glm::vec3 arm_centre{spinner.arms == 2 ? 0.0f : spinner.length * 0.5f, kSpinnerClearance + arm_half.y, 0.0f};
    b.begin_shape({.kind = CollisionShape::Kind::Box, .centre = arm_centre, .half_extents = arm_half,
                   .convex_radius = kBlockBevel});
    b.add(kiln::procgen::bevelled_box(arm_half, kBlockBevel), WoodSpecies::Maple, GrainAxis::X,
          glm::translate(glm::mat4{1.0f}, arm_centre));
    // The hub stands a little wider and taller than the arm, so the axis reads.
    constexpr float kHubRise = 0.1f;
    const float hub_half_width = std::max(spinner.width * 0.8f, 0.15f);
    const glm::vec3 hub_half{hub_half_width, (spinner.height + kHubRise) * 0.5f, hub_half_width};
    const glm::vec3 hub_centre{0.0f, kSpinnerClearance + hub_half.y, 0.0f};
    b.begin_shape({.kind = CollisionShape::Kind::Box, .centre = hub_centre, .half_extents = hub_half,
                   .convex_radius = kBlockBevel});
    b.add(kiln::procgen::bevelled_box(hub_half, kBlockBevel), WoodSpecies::Maple, GrainAxis::Y,
          glm::translate(glm::mat4{1.0f}, hub_centre));
}

// A peg's segments around its axis: turned metal shows its highlight sharply, and with 64 a 0.15 m peg's outline stays
// within 0.2 mm of the circle.
constexpr std::uint32_t kPegSegments = 64;

// A kinematic body's box shapes, as the physics world takes them.
std::vector<kiln::physics::Shape> box_shapes(std::span<const CollisionShape> shapes)
{
    std::vector<kiln::physics::Shape> out;
    out.reserve(shapes.size());
    for (const CollisionShape& shape : shapes) {
        using Kind = kiln::physics::Shape::Kind;
        out.push_back({.kind = shape.kind == CollisionShape::Kind::Cylinder ? Kind::Cylinder : Kind::Box,
                       .position = shape.centre,
                       .rotation = shape.rotation,
                       .half_extents = shape.half_extents,
                       .radius = shape.radius,
                       .half_height = shape.half_height,
                       .convex_radius = shape.convex_radius});
    }
    return out;
}

// An hour: far beyond any course, and well inside what medal_for() can compare as shown hundredths.
constexpr double kMaxMedalSeconds = 3600.0;

// `[marble]`: any of its keys; the others keep the constants.
std::expected<MarbleTuning, std::string> parse_marble(const Parser& p, const toml::node& node)
{
    const toml::table* table = node.as_table();
    if (table == nullptr) {
        return std::unexpected(p.error_at(node.source(), "'marble' must be a table"));
    }
    if (auto ok = p.check_keys(*table, {"push", "top_speed", "assist", "cornering"}, "[marble]"); !ok) {
        return std::unexpected(std::move(ok.error()));
    }
    MarbleTuning marble;
    struct Field {
        std::string_view key;
        float* value;
        double min;
        double max;
    };
    for (const Field& field : {Field{.key = "push", .value = &marble.push_acceleration, .min = 1.0, .max = 10.0},
                               Field{.key = "top_speed", .value = &marble.push_top_speed, .min = 2.0, .max = 20.0},
                               Field{.key = "assist", .value = &marble.assist_acceleration, .min = 0.0, .max = 4.0},
                               Field{.key = "cornering", .value = &marble.cornering, .min = 0.0, .max = 12.0}}) {
        if (const toml::node* given = table->get(field.key); given != nullptr) {
            auto value = p.number(*given, field.key, field.min, field.max);
            if (!value) {
                return std::unexpected(std::move(value.error()));
            }
            *field.value = *value;
        }
    }
    return marble;
}

std::expected<Collapse, std::string> parse_collapse(const Parser& p, const toml::node& node)
{
    constexpr std::string_view kWhat = "[collapse]";
    const toml::table* table = node.as_table();
    if (table == nullptr) {
        return std::unexpected(p.error_at(node.source(), "'collapse' must be a table"));
    }
    if (auto ok = p.check_keys(*table, {"pace", "head_start", "lead", "catch_up", "ways"}, kWhat); !ok) {
        return std::unexpected(std::move(ok.error()));
    }
    Collapse collapse;
    CollapseTuning& tuning = collapse.tuning;
    struct Field {
        std::string_view key;
        float* value;
        double min;
        double max;
    };
    for (const Field& field : {Field{.key = "pace", .value = &tuning.pace, .min = 0.1, .max = 10.0},
                               Field{.key = "head_start", .value = &tuning.head_start, .min = 0.0, .max = 60.0},
                               Field{.key = "lead", .value = &tuning.lead, .min = 0.0, .max = 60.0},
                               Field{.key = "catch_up", .value = &tuning.catch_up, .min = 0.0, .max = 10.0}}) {
        if (const toml::node* given = table->get(field.key); given != nullptr) {
            auto value = p.number(*given, field.key, field.min, field.max);
            if (!value) {
                return std::unexpected(std::move(value.error()));
            }
            *field.value = *value;
        }
    }
    auto ways = p.require(*table, "ways", kWhat);
    if (!ways) {
        return std::unexpected(std::move(ways.error()));
    }
    const auto wrong = [&](const toml::node& at) {
        return std::unexpected(p.error_at(at.source(), "'ways' must be lists of at least two [x, y, z, seconds], the seconds rising"));
    };
    const toml::array* lists = (*ways)->as_array();
    if (lists == nullptr || lists->empty()) {
        return wrong(**ways);
    }
    for (const toml::node& list : *lists) {
        const toml::array* places = list.as_array();
        if (places == nullptr || places->size() < 2) {
            return wrong(list);
        }
        std::vector<TimedPlace>& way = collapse.ways.emplace_back();
        for (const toml::node& node_of_place : *places) {
            const toml::array* place = node_of_place.as_array();
            if (place == nullptr || place->size() != 4) {
                return wrong(node_of_place);
            }
            std::array<float, 4> values{};
            for (std::size_t i = 0; i < values.size(); ++i) {
                auto value = i < 3 ? p.number(*place->get(i), "ways", -kMaxCoordinate, kMaxCoordinate)
                                   : p.number(*place->get(i), "ways", 0.0, 10'000.0);
                if (!value) {
                    return std::unexpected(std::move(value.error()));
                }
                values.at(i) = *value;
            }
            if (!way.empty() && values[3] < way.back().seconds) {
                return wrong(node_of_place);
            }
            way.push_back({.position = {values[0], values[1], values[2]}, .seconds = values[3]});
        }
    }
    return collapse;
}

// `[medals]`: creator < gold < silver < bronze, in seconds, all four stated, at most kMaxMedalSeconds.
std::expected<MedalTimes, std::string> parse_medals(const Parser& p, const toml::node& node)
{
    const toml::table* table = node.as_table();
    if (table == nullptr) {
        return std::unexpected(p.error_at(node.source(), "'medals' must be a table"));
    }
    if (auto ok = p.check_keys(*table, {"gold", "silver", "bronze", "creator"}, "[medals]"); !ok) {
        return std::unexpected(std::move(ok.error()));
    }
    MedalTimes times;
    const std::array<std::pair<std::string_view, double*>, 4> fields{{{"creator", &times.creator},
                                                                      {"gold", &times.gold},
                                                                      {"silver", &times.silver},
                                                                      {"bronze", &times.bronze}}};
    double previous = 0.0;
    for (const auto& [key, field] : fields) {
        auto value = p.require(*table, key, "[medals]");
        if (!value) {
            return std::unexpected(std::move(value.error()));
        }
        // Read as double, not Parser::number()'s float: the creator's time is compared to the tick.
        const std::optional<double> seconds = (*value)->is_number() ? (*value)->value<double>() : std::nullopt;
        if (!seconds || !std::isfinite(*seconds) || *seconds <= previous || *seconds > kMaxMedalSeconds) {
            return std::unexpected(p.error_at(
                (*value)->source(), std::format("'{}' must be seconds, with 0 < creator < gold < silver < bronze <= {}", key,
                                                kMaxMedalSeconds)));
        }
        *field = *seconds;
        previous = *seconds;
    }
    return times;
}

} // namespace

std::string_view difficulty_name(std::uint8_t difficulty) noexcept
{
    constexpr std::array<std::string_view, 5> kNames{"very easy", "easy", "intermediate", "expert", "insane"};
    return difficulty >= 1 && difficulty <= kNames.size() ? kNames[difficulty - 1U] : std::string_view{};
}

std::expected<Level, std::string> parse_level(std::string_view text, std::string_view source)
{
    const Parser p{source};
    toml::parse_result parsed = toml::parse(text, source);
    if (!parsed) {
        return std::unexpected(p.error_at(parsed.error().source(), parsed.error().description()));
    }
    const toml::table& root = parsed.table();
    if (auto ok = p.check_keys(root,
                               {"name", "revision", "difficulty", "medals", "marble", "collapse", "kill_height", "camera_yaw",
                                "start", "prompt", "goal", "checkpoint",
                                "platform", "ramp", "halfpipe", "bend", "hill", "twist", "board", "loop", "wire",
                                "block", "rail", "mover", "spinner", "peg", "bumper", "pickup",
                                "view"},
                               "the level");
        !ok) {
        return std::unexpected(std::move(ok.error()));
    }

    Level level;
    if (const toml::node* name = root.get("name"); name != nullptr) {
        const std::optional<std::string_view> value = name->value<std::string_view>();
        if (!value) {
            return std::unexpected(p.error_at(name->source(), "'name' must be a string"));
        }
        level.name = *value;
    }
    if (const toml::node* revision = root.get("revision"); revision != nullptr) {
        // value_exact: value<>() would also take 2.0 or true.
        const std::optional<std::int64_t> value = revision->value_exact<std::int64_t>();
        if (!value || *value < 1 || std::cmp_greater(*value, std::numeric_limits<std::uint32_t>::max())) {
            return std::unexpected(p.error_at(revision->source(), "'revision' must be a positive integer"));
        }
        level.revision = static_cast<std::uint32_t>(*value);
    }
    if (const toml::node* difficulty = root.get("difficulty"); difficulty != nullptr) {
        const std::optional<std::int64_t> value = difficulty->value_exact<std::int64_t>();
        if (!value || *value < 1 || *value > 5) {
            return std::unexpected(p.error_at(difficulty->source(), "'difficulty' must be an integer from 1 to 5"));
        }
        level.difficulty = static_cast<std::uint8_t>(*value);
    }
    if (const toml::node* medals = root.get("medals"); medals != nullptr) {
        auto times = parse_medals(p, *medals);
        if (!times) {
            return std::unexpected(std::move(times.error()));
        }
        level.medals = *times;
    }
    if (const toml::node* marble = root.get("marble"); marble != nullptr) {
        auto handling = parse_marble(p, *marble);
        if (!handling) {
            return std::unexpected(std::move(handling.error()));
        }
        level.marble = *handling;
    }
    if (const toml::node* collapse = root.get("collapse"); collapse != nullptr) {
        auto falling = parse_collapse(p, *collapse);
        if (!falling) {
            return std::unexpected(std::move(falling.error()));
        }
        level.collapse = std::move(*falling);
    }
    if (const toml::node* kill = root.get("kill_height"); kill != nullptr) {
        auto value = p.number(*kill, "kill_height", -kMaxCoordinate, kMaxCoordinate);
        if (!value) {
            return std::unexpected(std::move(value.error()));
        }
        level.kill_height = *value;
    }
    if (const toml::node* yaw = root.get("camera_yaw"); yaw != nullptr) {
        // Degrees in the file: easier to write and read than radians.
        auto value = p.number(*yaw, "camera_yaw", -360.0, 360.0);
        if (!value) {
            return std::unexpected(std::move(value.error()));
        }
        level.camera_yaw = glm::radians(*value);
    }
    auto start = parse_point(p, root, "start");
    if (!start) {
        return std::unexpected(std::move(start.error()));
    }
    level.start = *start;
    auto prompts = p.each(root, "prompt", [&](const toml::table& t) -> std::expected<void, std::string> {
        auto prompt = parse_prompt(p, t);
        if (!prompt) {
            return std::unexpected(std::move(prompt.error()));
        }
        level.prompts.push_back(*prompt);
        return {};
    });
    if (!prompts) {
        return std::unexpected(std::move(prompts.error()));
    }
    auto platforms = p.each(root, "platform", [&](const toml::table& t) -> std::expected<void, std::string> {
        auto platform = parse_platform(p, t);
        if (!platform) {
            return std::unexpected(std::move(platform.error()));
        }
        level.platforms.push_back(*platform);
        return {};
    });
    if (!platforms) {
        return std::unexpected(std::move(platforms.error()));
    }
    auto ramps = p.each(root, "ramp", [&](const toml::table& t) -> std::expected<void, std::string> {
        auto ramp = parse_ramp(p, t);
        if (!ramp) {
            return std::unexpected(std::move(ramp.error()));
        }
        level.ramps.push_back(*ramp);
        return {};
    });
    if (!ramps) {
        return std::unexpected(std::move(ramps.error()));
    }
    auto halfpipes = p.each(root, "halfpipe", [&](const toml::table& t) -> std::expected<void, std::string> {
        auto halfpipe = parse_halfpipe(p, t);
        if (!halfpipe) {
            return std::unexpected(std::move(halfpipe.error()));
        }
        level.halfpipes.push_back(*halfpipe);
        return {};
    });
    if (!halfpipes) {
        return std::unexpected(std::move(halfpipes.error()));
    }
    auto bends = p.each(root, "bend", [&](const toml::table& t) -> std::expected<void, std::string> {
        auto bend = parse_bend(p, t);
        if (!bend) {
            return std::unexpected(std::move(bend.error()));
        }
        level.bends.push_back(*bend);
        return {};
    });
    if (!bends) {
        return std::unexpected(std::move(bends.error()));
    }
    auto hills = p.each(root, "hill", [&](const toml::table& t) -> std::expected<void, std::string> {
        auto hill = parse_hill(p, t);
        if (!hill) {
            return std::unexpected(std::move(hill.error()));
        }
        level.hills.push_back(*hill);
        return {};
    });
    if (!hills) {
        return std::unexpected(std::move(hills.error()));
    }
    auto twists = p.each(root, "twist", [&](const toml::table& t) -> std::expected<void, std::string> {
        auto twist = parse_twist(p, t);
        if (!twist) {
            return std::unexpected(std::move(twist.error()));
        }
        level.twists.push_back(*twist);
        return {};
    });
    if (!twists) {
        return std::unexpected(std::move(twists.error()));
    }
    auto boards = p.each(root, "board", [&](const toml::table& t) -> std::expected<void, std::string> {
        auto board = parse_board(p, t);
        if (!board) {
            return std::unexpected(std::move(board.error()));
        }
        level.boards.push_back(std::move(*board));
        return {};
    });
    if (!boards) {
        return std::unexpected(std::move(boards.error()));
    }
    auto loops = p.each(root, "loop", [&](const toml::table& t) -> std::expected<void, std::string> {
        auto loop = parse_loop(p, t);
        if (!loop) {
            return std::unexpected(std::move(loop.error()));
        }
        level.loops.push_back(*loop);
        return {};
    });
    if (!loops) {
        return std::unexpected(std::move(loops.error()));
    }
    auto wires = p.each(root, "wire", [&](const toml::table& t) -> std::expected<void, std::string> {
        auto wire = parse_wire(p, t);
        if (!wire) {
            return std::unexpected(std::move(wire.error()));
        }
        level.wires.push_back(std::move(*wire));
        return {};
    });
    if (!wires) {
        return std::unexpected(std::move(wires.error()));
    }
    auto blocks = p.each(root, "block", [&](const toml::table& t) -> std::expected<void, std::string> {
        auto block = parse_block(p, t);
        if (!block) {
            return std::unexpected(std::move(block.error()));
        }
        level.blocks.push_back(*block);
        return {};
    });
    if (!blocks) {
        return std::unexpected(std::move(blocks.error()));
    }
    auto rails = p.each(root, "rail", [&](const toml::table& t) -> std::expected<void, std::string> {
        auto rail = parse_rail(p, t);
        if (!rail) {
            return std::unexpected(std::move(rail.error()));
        }
        level.rails.push_back(*rail);
        return {};
    });
    if (!rails) {
        return std::unexpected(std::move(rails.error()));
    }
    auto movers = p.each(root, "mover", [&](const toml::table& t) -> std::expected<void, std::string> {
        auto mover = parse_mover(p, t);
        if (!mover) {
            return std::unexpected(std::move(mover.error()));
        }
        level.movers.push_back(*mover);
        return {};
    });
    if (!movers) {
        return std::unexpected(std::move(movers.error()));
    }
    auto spinners = p.each(root, "spinner", [&](const toml::table& t) -> std::expected<void, std::string> {
        auto spinner = parse_spinner(p, t);
        if (!spinner) {
            return std::unexpected(std::move(spinner.error()));
        }
        level.spinners.push_back(*spinner);
        return {};
    });
    if (!spinners) {
        return std::unexpected(std::move(spinners.error()));
    }
    auto pegs = p.each(root, "peg", [&](const toml::table& t) -> std::expected<void, std::string> {
        auto peg = parse_peg(p, t);
        if (!peg) {
            return std::unexpected(std::move(peg.error()));
        }
        level.pegs.push_back(*peg);
        return {};
    });
    if (!pegs) {
        return std::unexpected(std::move(pegs.error()));
    }
    auto bumpers = p.each(root, "bumper", [&](const toml::table& t) -> std::expected<void, std::string> {
        auto bumper = parse_bumper(p, t);
        if (!bumper) {
            return std::unexpected(std::move(bumper.error()));
        }
        if (level.collapse) { // until PLAN 21.2: they would be left standing in the air
            return std::unexpected(p.error_at(t.source(), "a track that falls away can't have a [[bumper]] yet"));
        }
        level.bumpers.push_back(*bumper);
        return {};
    });
    if (!bumpers) {
        return std::unexpected(std::move(bumpers.error()));
    }
    auto pickups = p.each(root, "pickup", [&](const toml::table& t) -> std::expected<void, std::string> {
        constexpr std::string_view kWhat = "a [[pickup]]";
        if (auto ok = p.check_keys(t, {"position"}, kWhat); !ok) {
            return std::unexpected(std::move(ok.error()));
        }
        auto position = p.vec3(t, "position", kWhat, -kMaxCoordinate, kMaxCoordinate);
        if (!position) {
            return std::unexpected(std::move(position.error()));
        }
        level.pickups.push_back({.position = *position});
        return {};
    });
    if (!pickups) {
        return std::unexpected(std::move(pickups.error()));
    }
    if (level.pickups.size() > kMaxPickups) {
        return std::unexpected(
            p.error_at(root.source(), std::format("a level may have at most {} [[pickup]]s", kMaxPickups)));
    }
    auto views = p.each(root, "view", [&](const toml::table& t) -> std::expected<void, std::string> {
        auto view = parse_view(p, t);
        if (!view) {
            return std::unexpected(std::move(view.error()));
        }
        // Names identify rows of the benchmark table: two equal names would make two rows indistinguishable.
        if (std::ranges::any_of(level.views, [&](const View& other) { return other.name == view->name; })) {
            return std::unexpected(p.error_at(t.source(), std::format("a second [[view]] named '{}'", view->name)));
        }
        level.views.push_back(std::move(*view));
        return {};
    });
    if (!views) {
        return std::unexpected(std::move(views.error()));
    }
    if (level.views.size() > kMaxViews) {
        return std::unexpected(
            p.error_at(root.source(), std::format("a level may have at most {} [[view]]s", kMaxViews)));
    }
    if (level.platforms.empty()) {
        return std::unexpected(p.error_at(root.source(), "the level needs at least one [[platform]]"));
    }
    // Last: the finish and each checkpoint span the platform under them (PLAN 10.8a), so every other error in the
    // file is reported first.
    auto goal_table = p.table(root, "goal");
    if (!goal_table) {
        return std::unexpected(std::move(goal_table.error()));
    }
    auto goal = parse_line(p, **goal_table, level.platforms, "the [goal]");
    if (!goal) {
        return std::unexpected(std::move(goal.error()));
    }
    level.goal = *goal;
    auto checkpoints = p.each(root, "checkpoint", [&](const toml::table& t) -> std::expected<void, std::string> {
        auto checkpoint = parse_line(p, t, level.platforms, "a [[checkpoint]]");
        if (!checkpoint) {
            return std::unexpected(std::move(checkpoint.error()));
        }
        level.checkpoints.push_back(*checkpoint);
        return {};
    });
    if (!checkpoints) {
        return std::unexpected(std::move(checkpoints.error()));
    }
    if (level.checkpoints.size() > kMaxCheckpoints) {
        return std::unexpected(p.error_at(
            root.source(), std::format("a level may have at most {} [[checkpoint]]s", kMaxCheckpoints)));
    }
    // Bound the generated geometry before building it: a few huge platforms would otherwise generate millions of
    // planks before the mesh pool could reject them.
    const std::int64_t pieces = level_pieces(level);
    const std::int64_t most = level.collapse ? kMaxLevelPieces : kMaxCutPieces; // the others aren't cut up
    if (pieces > most) {
        return std::unexpected(
            p.error_at(root.source(), std::format("the level is too large: {} planks, blocks, rails and pegs "
                                                  "(at most {})",
                                                  pieces, most)));
    }
    return level;
}

std::int64_t level_pieces(const Level& level)
{
    // What isn't made of planks counts as as many as its mesh is worth, by the larger of kPieceVertices and kPieceIndices.
    constexpr std::int64_t kPeg = 6;
    constexpr std::int64_t kBumper = 44; // its turned parts
    constexpr std::int64_t kStar = 1; // one mesh for all the pickups
    constexpr std::int64_t kArms = 2; // and their hub
    constexpr std::int64_t kDisk = 10;
    constexpr std::int64_t kLoop = 114;       // whatever its size
    constexpr float kWireMetre = 3.0f;
    constexpr float kRailRings = 7.0f;        // of a bend's smooth rail, in one
    constexpr std::int64_t kHole = 9;         // its edge and the wood round it
    constexpr float kHoledSquareMetre = 1.0f; // of a curved piece with holes, which is cut into small faces; a flat one isn't
    const auto hole_pieces = [](std::span<const Hole> holes, float curved_area) {
        return (kHole * static_cast<std::int64_t>(holes.size())) +
               (holes.empty() ? 0 : static_cast<std::int64_t>(std::ceil(curved_area * kHoledSquareMetre)));
    };
    auto pieces = static_cast<std::int64_t>(level.blocks.size() + level.rails.size()) +
                  (kPeg * static_cast<std::int64_t>(level.pegs.size())) +
                  (kBumper * static_cast<std::int64_t>(level.bumpers.size())) + (level.pickups.empty() ? 0 : kStar);
    for (const Spinner& spinner : level.spinners) {
        pieces += spinner.arms == 0 ? kDisk : kArms;
    }
    for (const Platform& platform : level.platforms) {
        pieces += platform_plank_count(platform.size);
    }
    for (const Ramp& ramp : level.ramps) {
        pieces += ramp_plank_count(ramp.width);
    }
    for (const Halfpipe& pipe : level.halfpipes) {
        pieces += halfpipe_plank_count(pipe);
    }
    for (const Bend& bend : level.bends) {
        pieces += bend_board_count(bend) + hole_pieces(bend.holes, bend.width * bend_length(bend));
        const auto rail = static_cast<std::int64_t>(std::ceil(((std::abs(bend.angle) / 3.0f) + 5.0f) / kRailRings)); // build_bend_rail()
        pieces += rail * (bend.rails == RailSides::Both ? 2 : (bend.rails == RailSides::None ? 0 : 1));
    }
    for (const Hill& hill : level.hills) {
        pieces += hill_board_count(hill);
    }
    for (const Twist& twist : level.twists) {
        pieces += twist_board_count(twist) + hole_pieces(twist.holes, twist.width * twist.length);
    }
    for (const Board& board : level.boards) {
        pieces += ramp_plank_count(board.width) + hole_pieces(board.holes, 0.0f);
    }
    pieces += kLoop * static_cast<std::int64_t>(level.loops.size());
    for (const WireRail& rail : level.wires) {
        pieces += static_cast<std::int64_t>(std::ceil(wire_length(rail) * kWireMetre));
    }
    for (const Mover& mover : level.movers) {
        pieces += platform_plank_count(mover.size);
    }
    return pieces;
}

std::string serialize_level(const Level& level, std::string_view comment)
{
    std::string out;
    const auto add = [&out]<class... Args>(std::format_string<const Args&...> format, const Args&... args) {
        std::format_to(std::back_inserter(out), format, args...);
    };
    // `{}` writes a float's shortest text that reads back as the same float.
    // Adding 0 turns -0 into 0: TOML reads "-0" as the integer 0, so it wouldn't come back as written.
    const auto vec3 = [](const glm::vec3& v) {
        return std::format("[{}, {}, {}]", v.x + 0.0f, v.y + 0.0f, v.z + 0.0f);
    };
    const auto line = [&](std::string_view table, const CourseLine& l) {
        // Which way the course crosses it doesn't matter to a line: only its axis is kept.
        add("\n{}\nposition = {}\ndirection = \"{}\"\n", table, vec3(l.position),
            l.across.x != 0.0f ? "forward" : "right");
    };
    for (const auto comment_line : std::views::split(comment, '\n')) {
        if (const std::string_view text{comment_line}; !text.empty()) {
            add("# {}\n", text);
        }
    }
    std::string name;
    for (const char c : level.name) {
        if (const auto byte = static_cast<unsigned char>(c); byte < 0x20 || byte == 0x7F) {
            name += std::format("\\u{:04X}", byte); // TOML allows control characters only escaped
            continue;
        }
        if (c == '"' || c == '\\') {
            name += '\\';
        }
        name += c;
    }
    add("name = \"{}\"\nrevision = {}\n", name, level.revision);
    if (level.difficulty) {
        add("difficulty = {}\n", *level.difficulty);
    }
    if (level.kill_height) {
        add("kill_height = {}\n", *level.kill_height);
    }
    add("camera_yaw = {}\n", glm::degrees(level.camera_yaw));
    if (level.medals) {
        add("\n[medals]\ngold = {}\nsilver = {}\nbronze = {}\ncreator = {}\n", level.medals->gold,
            level.medals->silver, level.medals->bronze, level.medals->creator);
    }
    if (level.marble != MarbleTuning{}) {
        add("\n[marble]\npush = {}\ntop_speed = {}\nassist = {}\ncornering = {}\n", level.marble.push_acceleration,
            level.marble.push_top_speed, level.marble.assist_acceleration, level.marble.cornering);
    }
    if (level.collapse) {
        add("\n[collapse]\npace = {}\nhead_start = {}\nlead = {}\ncatch_up = {}\nways = [\n", level.collapse->tuning.pace,
            level.collapse->tuning.head_start, level.collapse->tuning.lead, level.collapse->tuning.catch_up);
        for (const std::vector<TimedPlace>& way : level.collapse->ways) {
            add("  [\n");
            for (const TimedPlace& place : way) {
                add("    [{}, {}, {}, {}],\n", place.position.x + 0.0f, place.position.y + 0.0f, place.position.z + 0.0f,
                    place.seconds);
            }
            add("  ],\n");
        }
        add("]\n");
    }
    add("\n[start]\nposition = {}\n", vec3(level.start));
    for (const Prompt& prompt : level.prompts) {
        add("\n[[prompt]]\nteaches = \"{}\"\nposition = {}\nradius = {}\n",
            kLessonNames[static_cast<std::size_t>(prompt.teaches)], vec3(prompt.position), prompt.radius);
    }
    line("[goal]", level.goal);
    for (const CourseLine& checkpoint : level.checkpoints) {
        line("[[checkpoint]]", checkpoint);
    }
    for (const Platform& p : level.platforms) {
        add("\n[[platform]]\nposition = {}\nsize = {}\n", vec3(p.position), vec3(p.size));
        if (p.bank != 0.0f) {
            add("bank = {}\n", glm::degrees(p.bank));
        }
    }
    constexpr std::array<std::string_view, 4> kNames{"forward", "back", "left", "right"}; // Direction's order
    for (const Ramp& r : level.ramps) {
        add("\n[[ramp]]\nposition = {}\nwidth = {}\nlength = {}\nrise = {}\nthickness = {}\ndirection = \"{}\"\n",
            vec3(r.position), r.width, r.length, r.rise, r.thickness, kNames[static_cast<std::size_t>(r.direction)]);
    }
    for (const Halfpipe& h : level.halfpipes) {
        add("\n[[halfpipe]]\nposition = {}\nradius = {}\nlength = {}\ndrop = {}\nfrom = {}\nto = {}\ndirection = \"{}\"\n",
            vec3(h.position), h.radius, h.length, h.drop, glm::degrees(h.from), glm::degrees(h.to),
            kNames[static_cast<std::size_t>(h.direction)]);
    }
    for (const Bend& b : level.bends) {
        add("\n[[bend]]\nposition = {}\nradius = {}\nangle = {}\nwidth = {}\nyaw = {}\ndrop = {}\nbank = {}\n", vec3(b.position),
            b.radius, b.angle, b.width, b.yaw, b.drop, b.bank);
        if (b.rails != RailSides::None) {
            add("rails = \"{}\"\nrail_height = {}\n", kRailSideNames[static_cast<std::size_t>(b.rails)], b.rail_height);
        }
        if (!b.holes.empty()) {
            out += holes_text(b.holes);
        }
    }
    for (const Hill& h : level.hills) {
        add("\n[[hill]]\nposition = {}\nwidth = {}\nlength = {}\nrise = {}\ndirection = \"{}\"\n", vec3(h.position), h.width,
            h.length, h.rise, kNames[static_cast<std::size_t>(h.direction)]);
    }
    for (const Twist& t : level.twists) {
        add("\n[[twist]]\nposition = {}\nwidth = {}\nlength = {}\ndrop = {}\nbank = {}\nrolls = {}\ndirection = \"{}\"\n", vec3(t.position),
            t.width, t.length, t.drop, t.bank, t.rolls, kNames[static_cast<std::size_t>(t.direction)]);
        if (!t.holes.empty()) {
            out += holes_text(t.holes);
        }
    }
    for (const Board& board : level.boards) {
        add("\n[[board]]\nposition = {}\nwidth = {}\nlength = {}\ndrop = {}\ndirection = \"{}\"\n", vec3(board.position),
            board.width, board.length, board.drop, kNames[static_cast<std::size_t>(board.direction)]);
        out += holes_text(board.holes);
    }
    for (const Loop& l : level.loops) {
        add("\n[[loop]]\nposition = {}\nradius = {}\nwidth = {}\nshift = {}\ndirection = \"{}\"\n", vec3(l.position),
            l.radius, l.width,
            l.shift, kNames[static_cast<std::size_t>(l.direction)]);
    }
    for (const WireRail& r : level.wires) {
        std::string legs;
        for (const WireLeg& leg : r.legs) {
            legs += std::format("{}[{}, {}]", legs.empty() ? "" : ", ", leg.length, leg.angle);
        }
        add("\n[[wire]]\nposition = {}\nyaw = {}\ndrop = {}\nbank = {}\nmouth = {}\nlegs = [{}]\n", vec3(r.position),
            r.yaw, r.drop, r.bank,
            r.mouth, legs);
    }
    for (const Block& b : level.blocks) {
        add("\n[[block]]\nposition = {}\nsize = {}\n", vec3(b.position), vec3(b.size));
    }
    // Without the rounding of a turn into degrees and back, so a file read and written again stays the same.
    const auto degrees = [](float radians) { return std::round(glm::degrees(radians) * 1e4f) / 1e4f; };
    for (const Rail& r : level.rails) {
        add("\n[[rail]]\nposition = {}\nlength = {}\nheight = {}\nwidth = {}\nyaw = {}\nrise = {}\n", vec3(r.position), r.length,
            r.height, r.width, degrees(r.yaw), r.rise);
    }
    for (const Mover& m : level.movers) {
        add("\n[[mover]]\nposition = {}\nsize = {}\ntravel = {}\nperiod = {}\ndwell = {}\nphase = {}\n",
            vec3(m.position), vec3(m.size), vec3(m.travel), m.period, m.dwell, m.phase);
    }
    for (const Spinner& s : level.spinners) {
        add("\n[[spinner]]\nposition = {}\nlength = {}\nwidth = {}\nheight = {}\nspeed = {}\ndirection = \"{}\"\n"
            "angle = {}\narms = {}\n",
            vec3(s.position), s.length, s.width, s.height, s.speed, s.clockwise ? "clockwise" : "counterclockwise",
            s.angle, s.arms);
    }
    for (const Peg& p : level.pegs) {
        add("\n[[peg]]\nposition = {}\nradius = {}\nheight = {}\n", vec3(p.position), p.radius, p.height);
    }
    for (const Pickup& pickup : level.pickups) {
        add("\n[[pickup]]\nposition = {}\n", vec3(pickup.position));
    }
    for (const Bumper& b : level.bumpers) {
        add("\n[[bumper]]\nposition = {}\nradius = {}\nkick = {}\n", vec3(b.position), b.radius, b.kick);
    }
    for (const View& v : level.views) {
        add("\n[[view]]\nname = \"{}\"\ncamera = {}\ntarget = {}\nmarble = {}\n", v.name, vec3(v.camera),
            vec3(v.target), vec3(v.marble));
    }
    return out;
}

std::expected<Level, std::string> load_level(const std::filesystem::path& path)
{
    auto bytes = kiln::read_file(path, kMaxLevelFileSize);
    if (!bytes) {
        return std::unexpected(std::move(bytes.error()));
    }
    // Viewing the file's bytes as characters is the intended use of reinterpret_cast here.
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
    const std::string text(reinterpret_cast<const char*>(bytes->data()), bytes->size());
    return parse_level(text, path.string());
}

std::expected<std::filesystem::path, std::string> levels_directory()
{
    auto base = kiln::base_path();
    if (!base) {
        return std::unexpected(std::move(base.error()));
    }
    return *base / "levels";
}

LevelGeometry build_level(const Level& level)
{
    Builder b{level.short_planks};
    for (const Platform& platform : level.platforms) {
        build_platform(b, platform);
    }
    for (const Ramp& ramp : level.ramps) {
        build_ramp(b, ramp);
    }
    for (const Block& block : level.blocks) {
        build_block(b, block);
    }
    for (const Rail& rail : level.rails) {
        build_rail(b, rail);
    }
    // Last: the course driver counts on the pieces before these.
    for (const Halfpipe& pipe : level.halfpipes) {
        build_halfpipe(b, pipe);
    }
    for (const Bend& bend : level.bends) {
        build_bend(b, bend);
        for (const float side : {-1.0f, 1.0f}) {
            if (bend.rails == RailSides::Both || bend.rails == (side < 0.0f ? RailSides::Left : RailSides::Right)) {
                build_bend_rail(b, bend, side);
            }
        }
    }
    for (const Hill& hill : level.hills) {
        build_hill(b, hill);
    }
    for (const Twist& twist : level.twists) {
        build_twist(b, twist);
    }
    for (const Board& board : level.boards) {
        build_board(b, board);
    }
    for (const Loop& loop : level.loops) {
        build_loop(b, loop);
    }
    b.end_shape();
    // Each mover is its own mesh and body, built like a platform at the origin in cherry.
    std::vector<MoverGeometry> movers;
    movers.reserve(level.movers.size());
    for (const Mover& mover : level.movers) {
        Builder mb;
        build_platform(mb, Platform{.position = glm::vec3{0.0f}, .size = mover.size}, WoodSpecies::Cherry);
        LevelGeometry built = mb.finish(Level{}, {}, {});
        if (is_gate(mover)) { // one piece, not planks
            built.mesh = {};
            kiln::procgen::append(built.mesh, kiln::procgen::bevelled_box(0.5f * mover.size, kBlockBevel),
                                  glm::translate(glm::mat4{1.0f}, {0.0f, -0.5f * mover.size.y, 0.0f}));
        }
        movers.push_back({.mesh = std::move(built.mesh), .shape = built.shapes.front()});
    }
    std::vector<SpinnerGeometry> spinners;
    spinners.reserve(level.spinners.size());
    for (const Spinner& spinner : level.spinners) {
        Builder sb;
        build_spinner(sb, spinner);
        LevelGeometry built = sb.finish(Level{}, {}, {});
        spinners.push_back({.mesh = std::move(built.mesh), .shapes = std::move(built.shapes)});
    }
    std::vector<PegGeometry> pegs;
    pegs.reserve(level.pegs.size());
    for (const Peg& peg : level.pegs) {
        pegs.push_back(build_peg(peg));
        const auto under = std::ranges::find_if(level.spinners, [&](const Spinner& each) {
            const glm::vec3 from = peg.position - each.position;
            return each.arms == 0 && std::abs(from.y) < kDiskThickness && glm::length(glm::vec2{from.x, from.z}) < each.length;
        });
        if (under != level.spinners.end()) {
            pegs.back().disk = static_cast<std::size_t>(under - level.spinners.begin());
        }
    }
    return b.finish(level, std::move(movers), std::move(spinners), std::move(pegs));
}

PegGeometry build_peg(const Peg& peg)
{
    const float half_height = peg.height * 0.5f;
    kiln::MeshData mesh = kiln::procgen::cylinder({.radius = peg.radius,
                                                   .height = peg.height,
                                                   .rim_radius = kPegRimRadius,
                                                   .segments = kPegSegments,
                                                   .rim_segments = 4});
    for (kiln::Vertex& v : mesh.vertices) {
        v.position.y += half_height; // the origin on the bottom face
    }
    return {.mesh = std::move(mesh),
            .shape = {.kind = CollisionShape::Kind::Cylinder,
                      .centre = peg.position + glm::vec3{0.0f, half_height, 0.0f},
                      .radius = peg.radius,
                      .half_height = half_height,
                      .convex_radius = kPegRimRadius}};
}

glm::vec3 place_on_disk(const Spinner& disk, const glm::vec3& position) noexcept
{
    return glm::conjugate(spinner_rotation(disk, 0.0)) * (position - disk.position);
}

namespace {

kiln::physics::Shape post_shape(const CollisionShape& post, const glm::vec3& centre)
{
    return {.kind = kiln::physics::Shape::Kind::Cylinder,
            .position = centre,
            .rotation = post.rotation,
            .radius = post.radius,
            .half_height = post.half_height,
            .convex_radius = post.convex_radius};
}

} // namespace

std::expected<std::optional<kiln::physics::BodyId>, std::string>
add_disk_peg_body(kiln::physics::World& world, const Spinner& disk, std::size_t index, const LevelGeometry& geometry)
{
    std::vector<kiln::physics::Shape> shapes;
    for (const PegGeometry& peg : geometry.pegs) {
        if (peg.disk == index) {
            shapes.push_back(post_shape(peg.shape, place_on_disk(disk, peg.shape.centre)));
        }
    }
    if (shapes.empty()) {
        return std::nullopt;
    }
    auto body = world.add_kinematic_body(shapes, kSteelMaterial, disk.position, spinner_rotation(disk, 0.0));
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    return *body;
}

std::expected<std::optional<kiln::physics::BodyId>, std::string> add_peg_body(kiln::physics::World& world,
                                                                             const LevelGeometry& geometry)
{
    std::vector<kiln::physics::Shape> shapes;
    shapes.reserve(geometry.pegs.size());
    for (const PegGeometry& peg : geometry.pegs) {
        if (!peg.disk) {
            shapes.push_back(post_shape(peg.shape, peg.shape.centre));
        }
    }
    if (shapes.empty()) {
        return std::nullopt;
    }
    auto body = world.add_static_body(shapes, kSteelMaterial);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    return *body;
}

std::expected<std::optional<kiln::physics::BodyId>, std::string> add_bumper_body(kiln::physics::World& world,
                                                                                const LevelGeometry& geometry)
{
    if (geometry.bumpers.empty()) {
        return std::nullopt;
    }
    std::vector<kiln::physics::Shape> shapes;
    shapes.reserve(geometry.bumpers.size());
    for (const BumperGeometry& bumper : geometry.bumpers) {
        shapes.push_back(post_shape(bumper.shape, bumper.shape.centre));
    }
    auto body = world.add_static_body(shapes, kSteelMaterial);
    if (!body) {
        return std::unexpected(std::move(body.error()));
    }
    return *body;
}

std::expected<kiln::physics::BodyId, std::string> add_level_body(kiln::physics::World& world,
                                                                 const LevelGeometry& geometry)
{
    using kiln::physics::Shape;
    // A ramp's hull points must outlive the call; load time only.
    std::vector<std::array<glm::vec3, 8>> ramp_corners;
    ramp_corners.reserve(geometry.shapes.size());
    std::vector<Shape> shapes;
    shapes.reserve(geometry.shapes.size());
    for (const CollisionShape& shape : geometry.shapes) {
        Shape body_shape{.position = shape.centre, .rotation = shape.rotation,
                               .convex_radius = shape.convex_radius};
        if (shape.kind == CollisionShape::Kind::Box) {
            body_shape.kind = Shape::Kind::Box;
            body_shape.half_extents = shape.half_extents;
        } else if (shape.kind == CollisionShape::Kind::Hull) {
            body_shape.kind = Shape::Kind::ConvexHull;
            body_shape.points = shape.corners;
        } else {
            body_shape.kind = Shape::Kind::ConvexHull;
            body_shape.points = ramp_corners.emplace_back(kiln::procgen::ramp_corners(shape.ramp));
        }
        shapes.push_back(body_shape);
    }
    return world.add_static_body(shapes, kWoodMaterial);
}

BendPlace bend_place(const Bend& bend, float angle, float side) noexcept
{
    const float turned = glm::radians(angle);
    const float right = std::copysign(1.0f, bend.angle); // the side the bend's middle point lies on
    const float reach = bend.radius - (right * side);
    // Heading along -Z, the point it turns about is `radius` to the right (or left).
    const glm::vec3 local{right * (bend.radius - (reach * std::cos(turned))), 0.0f, -reach * std::sin(turned * right)};
    const glm::quat entry = glm::angleAxis(glm::radians(bend.yaw), glm::vec3{0.0f, 1.0f, 0.0f});
    glm::vec3 position = bend.position + (entry * local);
    if (bend.drop != 0.0f || bend.bank != 0.0f) {
        constexpr float kEase = 3.5f; // m, from level to fully banked
        const float share = angle / bend.angle;
        const float length = glm::radians(std::abs(bend.angle)) * bend.radius;
        const float to_end = std::min(share, 1.0f - share) * length;
        const float banked = std::tan(glm::radians(bend.bank)) * glm::smoothstep(0.0f, std::min(kEase, length * 0.5f), to_end);
        position.y -= (bend.drop * share) + (right * side * banked);
    }
    return {.position = position, .yaw = bend.yaw - angle};
}

glm::vec3 nearest_on_bend(const Bend& bend, const glm::vec3& point) noexcept
{
    const float right = std::copysign(1.0f, bend.angle);
    const glm::quat entry = glm::angleAxis(glm::radians(bend.yaw), glm::vec3{0.0f, 1.0f, 0.0f});
    const glm::vec3 local = glm::conjugate(entry) * (point - bend.position);
    // From the point it turns about: `angle` is 0 on the near edge and grows the way the bend turns.
    const float out = bend.radius - (right * local.x);
    float angle = glm::degrees(std::atan2(-local.z, out));
    const float turn = std::abs(bend.angle);
    if (angle < (turn - 360.0f) * 0.5f) { // nearer to the far edge, the long way round
        angle += 360.0f;
    }
    const float reach = std::hypot(local.z, out);
    const float side = std::clamp(right * (bend.radius - reach), -bend.width * 0.5f, bend.width * 0.5f);
    return bend_place(bend, right * std::clamp(angle, 0.0f, turn), side).position;
}

glm::vec3 twist_place(const Twist& twist, float along, float side) noexcept
{
    const float share = along / twist.length;
    const float roll = std::sin(std::numbers::pi_v<float> * static_cast<float>(twist.rolls) * share);
    // Squared, so it starts and ends each roll without a kink.
    const float up = side * std::tan(glm::radians(twist.bank)) * roll * std::abs(roll);
    const glm::quat rotation = glm::angleAxis(yaw(twist.direction), glm::vec3{0.0f, 1.0f, 0.0f});
    return twist.position + (rotation * glm::vec3{side, up - (twist.drop * share), -along});
}

glm::vec3 nearest_on_board(const Board& board, const glm::vec3& point) noexcept
{
    const glm::quat rotation = glm::angleAxis(yaw(board.direction), glm::vec3{0.0f, 1.0f, 0.0f});
    const glm::vec3 local = glm::conjugate(rotation) * (point - board.position);
    const float ahead = std::clamp(-local.z, 0.0f, board.length);
    const float side = std::clamp(local.x, -board.width * 0.5f, board.width * 0.5f);
    return board.position + (rotation * glm::vec3{side, -board.drop * ahead / board.length, -ahead});
}

glm::vec3 loop_place(const Loop& loop, float turned, float side) noexcept
{
    const float angle = glm::radians(turned);
    // It moves over in the upper half most, and leaves as it came in: straight ahead, and level.
    const float t = std::clamp(turned / 360.0f, 0.0f, 1.0f);
    const float across = loop.shift * t * t * t * ((t * ((t * 6.0f) - 15.0f)) + 10.0f);
    const glm::quat rotation = glm::angleAxis(yaw(loop.direction), glm::vec3{0.0f, 1.0f, 0.0f});
    const glm::vec3 middle{across, loop.radius * (1.0f - std::cos(angle)), -loop.radius * std::sin(angle)};
    return loop.position + (rotation * middle) + (loop_right(loop, turned) * side);
}

glm::vec3 loop_up(const Loop& loop, float turned) noexcept
{
    // On the way up they lean the way the loop's middle bends, so the boards carry a marble over sideways by
    // themselves: nobody could steer there, as pushing takes ground underneath. More than the bend itself, as a rolling
    // ball goes along with a slope only partly. On the way down they are level: it keeps the speed sideways it has, and
    // leaning back would stop it short. Measured with marbles at 8.5 to 13 m/s in loops of 1.75 to 2.4 m: it stays
    // within 0.8 m of the middle at most speeds.
    constexpr float kLean = 1.7f;
    const float angle = glm::radians(turned);
    const float t = std::clamp(turned / 360.0f, 0.0f, 0.5f);
    constexpr float kRound = 2.0f * std::numbers::pi_v<float>;
    const float sideways = kLean * loop.shift * t * ((t * ((t * 120.0f) - 180.0f)) + 60.0f) / (kRound * kRound);
    const glm::quat rotation = glm::angleAxis(yaw(loop.direction), glm::vec3{0.0f, 1.0f, 0.0f});
    return rotation * glm::normalize(glm::vec3{sideways, loop.radius * std::cos(angle), loop.radius * std::sin(angle)});
}

glm::vec3 loop_right(const Loop& loop, float turned) noexcept
{
    const float angle = glm::radians(turned);
    const glm::quat rotation = glm::angleAxis(yaw(loop.direction), glm::vec3{0.0f, 1.0f, 0.0f});
    const glm::vec3 ahead = rotation * glm::vec3{0.0f, std::sin(angle), -std::cos(angle)};
    return glm::normalize(glm::cross(ahead, loop_up(loop, turned)));
}

glm::vec3 nearest_on_twist(const Twist& twist, const glm::vec3& point) noexcept
{
    const glm::quat rotation = glm::angleAxis(yaw(twist.direction), glm::vec3{0.0f, 1.0f, 0.0f});
    const glm::vec3 local = glm::conjugate(rotation) * (point - twist.position);
    return twist_place(twist, std::clamp(-local.z, 0.0f, twist.length),
                       std::clamp(local.x, -twist.width * 0.5f, twist.width * 0.5f));
}

float hill_height(const Hill& hill, float along) noexcept
{
    return hill.rise * 0.5f * (1.0f - std::cos(2.0f * std::numbers::pi_v<float> * along / hill.length));
}

glm::vec3 mover_offset(const Mover& mover, double seconds) noexcept
{
    const auto period = static_cast<double>(mover.period);
    const auto dwell = static_cast<double>(mover.dwell);
    const double leg = (period / 2.0) - dwell;
    // Time in the cycle, in [0, period), also for negative times and phases.
    double t = std::fmod(seconds + static_cast<double>(mover.phase), period);
    if (t < 0.0) {
        t += period;
    }
    const auto ease = [](double x) { return x * x * (3.0 - (2.0 * x)); };
    double progress = 0.0;
    if (t < dwell) {
        progress = 0.0;
    } else if (t < dwell + leg) {
        progress = ease((t - dwell) / leg);
    } else if (t < (2.0 * dwell) + leg) {
        progress = 1.0;
    } else {
        progress = 1.0 - ease((t - (2.0 * dwell) - leg) / leg);
    }
    return mover.travel * static_cast<float>(progress);
}

MoverPeaks mover_peaks(const Mover& mover) noexcept
{
    const float leg = (mover.period / 2.0f) - mover.dwell;
    const float distance = glm::length(mover.travel);
    return {.speed = 1.5f * distance / leg, .acceleration = 6.0f * distance / (leg * leg)};
}

std::expected<kiln::physics::BodyId, std::string> add_mover_body(kiln::physics::World& world, const Mover& mover,
                                                                const MoverGeometry& geometry)
{
    return world.add_kinematic_body(box_shapes(std::span{&geometry.shape, 1}), kWoodMaterial,
                                    mover.position + mover_offset(mover, 0.0), glm::quat{1.0f, 0.0f, 0.0f, 0.0f});
}

glm::quat spinner_rotation(const Spinner& spinner, double seconds) noexcept
{
    // The angle wrapped in double precision first, so a long run doesn't lose float precision. Wrapped at 720°, not
    // 360°: a quaternion's sign flips over one turn, and a jump from -q to q between ticks would read as a whole turn.
    const double speed = spinner.clockwise ? -static_cast<double>(spinner.speed) : static_cast<double>(spinner.speed);
    const double turned = static_cast<double>(spinner.angle) + (speed * seconds);
    const double degrees = std::fmod(turned, 720.0);
    return glm::angleAxis(glm::radians(static_cast<float>(degrees)), glm::vec3{0.0f, 1.0f, 0.0f});
}

SpinnerPeaks spinner_peaks(const Spinner& spinner) noexcept
{
    const float speed = spinner.speed;
    return {.tip_speed = glm::radians(speed) * spinner.length,
            .pass_interval = 360.0f / (speed * static_cast<float>(std::max(spinner.arms, 1)))};
}

std::expected<kiln::physics::BodyId, std::string> add_spinner_body(kiln::physics::World& world, const Spinner& spinner,
                                                                  const SpinnerGeometry& geometry)
{
    return world.add_kinematic_body(box_shapes(geometry.shapes), kWoodMaterial, spinner.position,
                                    spinner_rotation(spinner, 0.0));
}

kiln::MeshData line_band_mesh(const CourseLine& line, bool finish)
{
    const bool along_x = std::abs(line.across.x) > 0.5f;
    // Platforms are at least 0.2 m wide (parse_platform()), so this stays positive and inside the platform.
    const float half_length = line.half_length - kLineBandInset;
    const float half_paint = line_band_params(line, finish).x;
    const float half_width =
        std::max(half_paint, std::min(half_paint + kLineBlendRoom, line.room - kLineBandInset)); // on the platform
    const float half_thickness = kLineThickness * 0.5f;
    kiln::MeshData mesh = kiln::procgen::box(along_x ? glm::vec3{half_length, half_thickness, half_width}
                                                     : glm::vec3{half_width, half_thickness, half_length});
    for (kiln::Vertex& v : mesh.vertices) {
        v.uv = along_x ? glm::vec2{v.position.x + half_length, v.position.z}
                       : glm::vec2{v.position.z + half_length, v.position.x};
        v.position.y += half_thickness; // the origin on the bottom face
    }
    return mesh;
}

glm::vec4 line_band_params(const CourseLine& line, bool finish) noexcept
{
    if (!finish) {
        return {kCheckpointBandWidth * 0.5f, 0.0f, 0.0f, 0.0f};
    }
    const float length = 2.0f * (line.half_length - kLineBandInset);
    const float columns = std::max(std::round(length / kFinishSquare), 1.0f);
    return {0.5f * kFinishSquare * static_cast<float>(kFinishRows), kFinishSquare, length / columns, 0.0f};
}

std::array<glm::vec3, 2> line_poles(const CourseLine& line) noexcept
{
    const glm::vec3 reach = line.across * std::max(line.half_length - kLinePoleInset, 0.0f);
    return {line.position - reach, line.position + reach};
}

kiln::MeshData line_pole_mesh()
{
    constexpr float kHeight = kFlagPoleHeight - (kLineCapHeight * 0.5f); // up into the cap
    kiln::MeshData mesh = kiln::procgen::cylinder(
        {.radius = kLinePoleRadius, .height = kHeight, .rim_radius = 0.004f, .segments = 16, .rim_segments = 2});
    for (kiln::Vertex& v : mesh.vertices) {
        v.position.y += kHeight * 0.5f; // the origin on the bottom face
    }
    paint_wood(mesh, WoodSpecies::Walnut, GrainAxis::Y, 0);
    return mesh;
}

kiln::MeshData line_pole_cap_mesh()
{
    kiln::MeshData mesh = kiln::procgen::cylinder({.radius = kLineCapRadius,
                                                   .height = kLineCapHeight,
                                                   .rim_radius = 0.006f,
                                                   .segments = 16,
                                                   .rim_segments = 3});
    for (kiln::Vertex& v : mesh.vertices) {
        v.position.y += kFlagPoleHeight - (kLineCapHeight * 0.5f);
    }
    return mesh;
}

glm::quat line_flag_rotation(const CourseLine& line, const glm::vec3& base) noexcept
{
    // A turn by `angle` about +Y takes +X to (cos, 0, -sin): solve for the direction to the middle.
    const glm::vec3 inward = line.position - base;
    const float angle = std::atan2(-inward.z, inward.x);
    return glm::angleAxis(angle, glm::vec3{0.0f, 1.0f, 0.0f});
}

namespace {

// A flag's cloth: `cells` patches (columns from the pole, rows down), each in one color with its own vertices, so the
// edges between colors stay sharp, and `steps` quads long, so a ripple is smooth. `outline` gives the place in the
// flag's plane at (u, v), 0 to 1 from the pole and down, `color` a patch's.
template <class Outline, class Color>
kiln::MeshData cloth_mesh(glm::ivec2 cells, int steps, const Outline& outline, const Color& color)
{
    kiln::MeshData mesh;
    // One layer drawn from both sides: a front and a back face in the same place, each culled from behind.
    for (const float side : {1.0f, -1.0f}) {
        for (int row = 0; row < cells.y; ++row) {
            for (int column = 0; column < cells.x; ++column) {
                const std::uint32_t patch = kiln::pack_rgba8(glm::vec4{color(column, row), 1.0f});
                const auto first = static_cast<std::uint32_t>(mesh.vertices.size());
                for (int step = 0; step <= steps; ++step) {
                    const float along = static_cast<float>(step) / static_cast<float>(steps);
                    const float u = (static_cast<float>(column) + along) / static_cast<float>(cells.x);
                    for (int edge = 0; edge < 2; ++edge) {
                        const float v = static_cast<float>(row + edge) / static_cast<float>(cells.y);
                        mesh.vertices.push_back(
                            {.position = glm::vec3{outline(u, v), 0.0f}, .normal = {0.0f, 0.0f, side}, .color = patch});
                    }
                }
                for (int step = 0; step < steps; ++step) {
                    const std::uint32_t at = first + (2 * static_cast<std::uint32_t>(step)); // top, bottom, next two
                    if (side > 0.0f) {
                        mesh.indices.insert(mesh.indices.end(), {at, at + 1, at + 3, at, at + 3, at + 2});
                    } else {
                        mesh.indices.insert(mesh.indices.end(), {at, at + 3, at + 1, at, at + 2, at + 3});
                    }
                }
            }
        }
    }
    return mesh;
}

} // namespace

kiln::MeshData checkered_flag_mesh()
{
    const auto outline = [](float u, float v) {
        return glm::vec2{kLinePoleRadius + (kCheckeredFlagSize.x * u), -kFlagDrop - (kCheckeredFlagSize.y * v)};
    };
    return cloth_mesh({5, 4}, 5, outline, checker_color);
}

kiln::MeshData pennant_mesh()
{
    constexpr glm::ivec2 kCells{16, 10};
    const auto outline = [](float u, float v) {
        const float slack = 0.012f * 4.0f * v * (1.0f - v) * (1.0f - u); // tied at its corners, a little off the pole
        return glm::vec2{kLinePoleRadius + slack + ((kPennantSize.x - slack) * u),
                         -kFlagDrop - (kPennantSize.y * ((0.5f * u) + (v * (1.0f - u))))};
    };
    const auto color = [](int column, int row) {
        return glm::vec3{column == 0 || row == kCells.y - 1 ? 0.55f : 1.0f}; // the hems
    };
    return cloth_mesh(kCells, 2, outline, color);
}

float flag_ripple_clock(double seconds) noexcept
{
    // Whole turns are dropped in double precision: the shader's waves repeat every turn, so they stay smooth for hours.
    const double turns = kFlagRippleRate * seconds;
    return static_cast<float>(2.0 * std::numbers::pi * (turns - std::floor(turns)));
}

float flag_sway(double seconds, float phase) noexcept
{
    // A 0.45 Hz swing of 0.3 rad and a 1.2 Hz flutter of 0.1 rad (sums to kFlagSwayMax at most).
    constexpr double kTwoPi = 2.0 * std::numbers::pi;
    const auto offset = static_cast<double>(phase);
    const double swing = 0.3 * std::sin((kTwoPi * 0.45 * seconds) + offset);
    const double flutter = 0.1 * std::sin((kTwoPi * 1.2 * seconds) + (2.3 * offset));
    return static_cast<float>(swing + flutter);
}

} // namespace taw
