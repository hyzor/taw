#include "level.hpp"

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
#include <initializer_list>
#include <iterator>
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

std::expected<Bend, std::string> parse_bend(const Parser& p, const toml::table& t)
{
    constexpr std::string_view kWhat = "a [[bend]]";
    if (auto ok = p.check_keys(t, {"position", "radius", "angle", "width", "yaw", "drop", "bank"}, kWhat); !ok) {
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
                                               std::tuple{std::string_view{"bank"}, 0.0, kMaxBank, &bend.bank}}) {
        if (const toml::node* node = t.get(key); node != nullptr) {
            auto number = p.number(*node, key, min, max);
            if (!number) {
                return std::unexpected(std::move(number.error()));
            }
            *value = *number;
        }
    }
    return bend;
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
        if (count != 1 && count != 2) {
            return std::unexpected(p.error_at(arms->source(), "'arms' must be 1 or 2"));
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

    // Starts a collision shape; the pieces added until the next begin_shape()/finish() are its render pieces.
    void begin_shape(const CollisionShape& shape)
    {
        close_shape();
        geometry_.shapes.push_back(shape);
        shape_first_vertex_ = geometry_.mesh.vertices.size();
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
            geometry_.piece_bounds.push_back(
                vertex_bounds(std::span{geometry_.mesh.vertices}.subspan(shape_first_vertex_)));
            open_ = false;
        }
    }

    LevelGeometry geometry_;
    std::uint32_t next_seed_ = 0;
    std::size_t shape_first_vertex_ = 0;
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

// Neighbours of a bend's or hill's boards collide as one surface: each hull reaches past the seam by its rounding, so the
// marble doesn't feel the grooves. Not where a hill bends down: the end of one board would stand up over the next.
void build_bend(Builder& b, const Bend& bend)
{
    const int count = bend_board_count(bend);
    const float step = bend.angle / static_cast<float>(count);
    const float half_width = bend.width * 0.5f;
    const float inside = bend.radius - half_width;
    // `metres` on the inside of the bend, in degrees of its turn, the way it turns.
    const auto degrees_of = [&](float metres) { return std::copysign(glm::degrees(metres / inside), bend.angle); };
    for (int i = 0; i < count; ++i) {
        const float from = step * static_cast<float>(i);
        const float to = i + 1 == count ? bend.angle : step * static_cast<float>(i + 1);
        const BendPlace middle = bend_place(bend, (from + to) * 0.5f);
        const glm::vec3 half_down{0.0f, kCurvedThickness * 0.5f, 0.0f};
        const glm::vec3 centre = middle.position - half_down;
        // Left and right at the near end, then right and left at the far one, reaching `metres` past the seams.
        const auto outline = [&](float metres) {
            // Never past the bend's ends, however short its inside is.
            const float low = std::min(bend.angle, 0.0f);
            const float high = std::max(bend.angle, 0.0f);
            const float near = i > 0 ? std::clamp(from - degrees_of(metres), low, high) : from;
            const float far = i + 1 < count ? std::clamp(to + degrees_of(metres), low, high) : to;
            std::array<glm::vec3, 4> out{bend_place(bend, near, -half_width).position, bend_place(bend, near, half_width).position,
                                         bend_place(bend, far, half_width).position, bend_place(bend, far, -half_width).position};
            for (glm::vec3& corner : out) {
                corner -= middle.position;
            }
            return out;
        };
        CollisionShape shape{.kind = CollisionShape::Kind::Hull, .centre = centre, .convex_radius = kPlankBevel};
        const std::array<glm::vec3, 4> hull = outline(kPlankBevel);
        for (std::size_t corner = 0; corner < hull.size(); ++corner) {
            shape.corners[corner] = hull[corner] - half_down;
            shape.corners[corner + hull.size()] = hull[corner] + half_down;
        }
        b.begin_shape(shape);
        // The outline as the prism's profile, then turned to lie down, (x, y, z) to (x, z, -y), and every vertex moved up or
        // down to where a falling or banked track is there.
        std::array<glm::vec2, 4> profile{};
        std::ranges::transform(outline(kSeamOverlap), profile.begin(), [](const glm::vec3& v) { return glm::vec2{v.x, -v.z}; });
        kiln::MeshData board =
            kiln::procgen::rounded_prism(profile, kCurvedThickness, kPlankBevel, kiln::procgen::kDefaultBevelSegments);
        for (kiln::Vertex& v : board.vertices) {
            v.position = {v.position.x, v.position.z, -v.position.y};
            v.normal = {v.normal.x, v.normal.z, -v.normal.y};
            if (bend.drop != 0.0f || bend.bank != 0.0f) {
                constexpr float kNear = 0.05f; // m, to measure the slope over
                const auto height = [&](float x, float z) {
                    return nearest_on_bend(bend, middle.position + v.position + glm::vec3{x, 0.0f, z}).y - middle.position.y;
                };
                const glm::vec2 slope{(height(kNear, 0.0f) - height(-kNear, 0.0f)) / (2.0f * kNear),
                                      (height(0.0f, kNear) - height(0.0f, -kNear)) / (2.0f * kNear)};
                v.position.y += height(0.0f, 0.0f);
                v.normal = glm::normalize(v.normal - (glm::vec3{slope.x, 0.0f, slope.y} * v.normal.y));
            }
        }
        b.add(std::move(board), WoodSpecies::Maple, GrainAxis::X, glm::translate(glm::mat4{1.0f}, centre), glm::radians(middle.yaw));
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

// A rail: one walnut board along its length, standing on its bottom face's centre, turned by its yaw. On a slope it is that
// board pushed up at one end, not tilted.
void build_rail(Builder& b, const Rail& rail)
{
    const glm::vec3 half{rail.width * 0.5f, rail.height * 0.5f, rail.length * 0.5f};
    const glm::quat rotation = glm::angleAxis(rail.yaw, glm::vec3{0.0f, 1.0f, 0.0f});
    const glm::vec3 centre = rail.position + glm::vec3{0.0f, half.y, 0.0f};
    if (rail.rise != 0.0f) {
        const float up = rail.rise * 0.5f;
        const float along = std::hypot(half.z, up); // half its length, up the slope
        CollisionShape shape{.kind = CollisionShape::Kind::Hull, .centre = centre,
                             .rotation = rotation * glm::angleAxis(std::atan2(up, half.z), kAxisX),
                             .half_extents = {half.x, half.y * half.z / along, along}, .convex_radius = kRailBevel, .walnut = true};
        // Its side, x ahead and y up from its middle.
        const std::array<glm::vec2, 4> side{glm::vec2{-half.z, -up - half.y}, glm::vec2{half.z, up - half.y},
                                            glm::vec2{half.z, up + half.y}, glm::vec2{-half.z, -up + half.y}};
        const glm::quat to_shape = glm::conjugate(shape.rotation) * rotation;
        for (std::size_t corner = 0; corner < side.size(); ++corner) {
            shape.corners[corner] = to_shape * glm::vec3{-half.x, side[corner].y, -side[corner].x};
            shape.corners[corner + side.size()] = to_shape * glm::vec3{half.x, side[corner].y, -side[corner].x};
        }
        b.begin_shape(shape);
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

// A spinner at the origin: a cherry arm along +X (both ways with two arms) on a taller walnut hub, both clearing the
// surface by kSpinnerClearance.
void build_spinner(Builder& b, const Spinner& spinner)
{
    const float arm_length = spinner.arms == 2 ? 2.0f * spinner.length : spinner.length;
    const glm::vec3 arm_half{arm_length * 0.5f, spinner.height * 0.5f, spinner.width * 0.5f};
    const glm::vec3 arm_centre{spinner.arms == 2 ? 0.0f : spinner.length * 0.5f, kSpinnerClearance + arm_half.y, 0.0f};
    b.begin_shape({.kind = CollisionShape::Kind::Box, .centre = arm_centre, .half_extents = arm_half,
                   .convex_radius = kBlockBevel});
    b.add(kiln::procgen::bevelled_box(arm_half, kBlockBevel), WoodSpecies::Cherry, GrainAxis::X,
          glm::translate(glm::mat4{1.0f}, arm_centre));
    // The hub stands a little wider and taller than the arm, so the axis reads.
    constexpr float kHubRise = 0.1f;
    const float hub_half_width = std::max(spinner.width * 0.8f, 0.15f);
    const glm::vec3 hub_half{hub_half_width, (spinner.height + kHubRise) * 0.5f, hub_half_width};
    const glm::vec3 hub_centre{0.0f, kSpinnerClearance + hub_half.y, 0.0f};
    b.begin_shape({.kind = CollisionShape::Kind::Box, .centre = hub_centre, .half_extents = hub_half,
                   .convex_radius = kBlockBevel, .walnut = true});
    b.add(kiln::procgen::bevelled_box(hub_half, kBlockBevel), WoodSpecies::Walnut, GrainAxis::Y,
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
        out.push_back({.kind = kiln::physics::Shape::Kind::Box,
                       .position = shape.centre,
                       .rotation = shape.rotation,
                       .half_extents = shape.half_extents,
                       .convex_radius = shape.convex_radius});
    }
    return out;
}

// An hour: far beyond any course, and well inside what medal_for() can compare as shown hundredths.
constexpr double kMaxMedalSeconds = 3600.0;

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
                               {"name", "revision", "difficulty", "medals", "kill_height", "camera_yaw",
                                "start", "prompt", "goal", "checkpoint",
                                "platform", "ramp", "halfpipe", "bend", "hill", "block", "rail", "mover", "spinner", "peg",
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
    // A spinner is two pieces (arm and hub); a peg's mesh is about as large as four planks.
    const std::int64_t pieces = level_pieces(level);
    if (pieces > kMaxLevelPieces) {
        return std::unexpected(
            p.error_at(root.source(), std::format("the level is too large: {} planks, blocks, rails and pegs "
                                                  "(at most {})",
                                                  pieces, kMaxLevelPieces)));
    }
    return level;
}

std::int64_t level_pieces(const Level& level)
{
    auto pieces = static_cast<std::int64_t>(level.blocks.size() + level.rails.size() + (2 * level.spinners.size()) +
                                            (4 * level.pegs.size()));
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
        pieces += bend_board_count(bend);
    }
    for (const Hill& hill : level.hills) {
        pieces += hill_board_count(hill);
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
    }
    for (const Hill& h : level.hills) {
        add("\n[[hill]]\nposition = {}\nwidth = {}\nlength = {}\nrise = {}\ndirection = \"{}\"\n", vec3(h.position), h.width,
            h.length, h.rise, kNames[static_cast<std::size_t>(h.direction)]);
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
    Builder b;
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
    }
    for (const Hill& hill : level.hills) {
        build_hill(b, hill);
    }
    b.end_shape();
    // Each mover is its own mesh and body, built like a platform at the origin in cherry.
    std::vector<MoverGeometry> movers;
    movers.reserve(level.movers.size());
    for (const Mover& mover : level.movers) {
        Builder mb;
        build_platform(mb, Platform{.position = glm::vec3{0.0f}, .size = mover.size}, WoodSpecies::Cherry);
        LevelGeometry built = mb.finish(Level{}, {}, {});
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

std::expected<std::optional<kiln::physics::BodyId>, std::string> add_peg_body(kiln::physics::World& world,
                                                                             const LevelGeometry& geometry)
{
    if (geometry.pegs.empty()) {
        return std::nullopt;
    }
    using kiln::physics::Shape;
    std::vector<Shape> shapes;
    shapes.reserve(geometry.pegs.size());
    for (const PegGeometry& peg : geometry.pegs) {
        shapes.push_back({.kind = Shape::Kind::Cylinder,
                          .position = peg.shape.centre,
                          .rotation = peg.shape.rotation,
                          .radius = peg.shape.radius,
                          .half_height = peg.shape.half_height,
                          .convex_radius = peg.shape.convex_radius});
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
            .pass_interval = 360.0f / (speed * static_cast<float>(spinner.arms))};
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
