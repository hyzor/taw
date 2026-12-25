// Self tests: level files, the geometry built from them, checkpoint and finish lines.

#include "tests/support.hpp"

#include "course_line.hpp"
#include "courses.hpp"
#include "level.hpp"
#include "marble.hpp"
#include "run.hpp"

#include <kiln/core/file.hpp>
#include <kiln/core/log.hpp>
#include <kiln/procgen/rounded_prism.hpp>
#include <kiln/render/fly_camera.hpp>
#include <kiln/render/mesh.hpp>

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/vector_relational.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <format>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace taw::tests {
namespace {

void test_level_parsing(Checker& c)
{
    kiln::log::info("Taw self test: level files");
    auto level = parse_level(kTestLevel, "test.toml");
    if (const Level* l = c.expect(level, "a valid level parses")) {
        c.check(l->name == "Test" && l->platforms.size() == 2 && l->ramps.size() == 4 && l->blocks.size() == 1 &&
                    !l->kill_height.has_value() && l->camera_yaw == 0.0f,
                "the level's name and pieces are read, with default kill height and camera heading");
        c.check(l->goal.position == glm::vec3{10.0f, 0.5f, 0.0f} && l->goal.across == glm::vec3{0.0f, 0.0f, 1.0f} && l->platforms[1].size == glm::vec3{9.5f, 0.2f, 2.0f},
                "positions and sizes are read (integers as numbers)");
        c.check(l->ramps[0].direction == Direction::Forward && l->ramps[0].thickness == Ramp{}.thickness &&
                    l->ramps[1].direction == Direction::Right && l->ramps[1].thickness == 0.2f &&
                    l->ramps[2].direction == Direction::Left && l->ramps[3].direction == Direction::Back,
                "ramp directions and thickness are read, with defaults");
    }

    // Each broken level must fail with the file, the line of the problem and a message naming it.
    struct BadLevel {
        std::string_view what;
        std::string_view text;
        std::string_view expected; // part of the error message
    };
    constexpr std::string_view kValid = "[start]\nposition = [0, 0, 0]\n[goal]\nposition = [0, 0, 0]\n";
    const std::array bad_levels{
        BadLevel{.what = "syntax error", .text = "[start\n", .expected = "bad.toml:1:"},
        BadLevel{.what = "unknown top-level key",
                 .text = "heigth = 2\n",
                 .expected = "bad.toml:1:1: unknown key 'heigth' in the level"},
        BadLevel{.what = "unknown piece key",
                 .text = "[[platform]]\nposition = [0, 0, 0]\nsize = [1, 1, 1]\nhieght = 1\n",
                 .expected = "bad.toml:4:1: unknown key 'hieght' in a [[platform]]"},
        BadLevel{.what = "missing key",
                 .text = "[[platform]]\nposition = [0, 0, 0]\n",
                 .expected = "is missing 'size'"},
        BadLevel{.what = "wrong type",
                 .text = "[[platform]]\nposition = [0, 0, 0]\nsize = \"big\"\n",
                 .expected = "bad.toml:3:8: 'size' must be an array [x, y, z]"},
        BadLevel{.what = "short vector",
                 .text = "[[block]]\nposition = [0, 0]\nsize = [1, 1, 1]\n",
                 .expected = "'position' must be an array"},
        BadLevel{.what = "out of range",
                 .text = "[[platform]]\nposition = [0, 0, 0]\nsize = [3, 0.3, 6000]\n",
                 .expected = "'size' = 6000 is out of range"},
        BadLevel{.what = "negative size",
                 .text = "[[block]]\nposition = [0, 0, 0]\nsize = [1, -1, 1]\n",
                 .expected = "out of range"},
        BadLevel{.what = "bad direction",
                 .text = "[[platform]]\nposition = [0, 0, 0]\nsize = [1, 1, 1]\n[[ramp]]\nposition = [0, 0, 0]\n"
                         "width = 1\nlength = 2\nrise = 1\ndirection = \"up\"\n",
                 .expected = "bad.toml:9:13: 'direction' must be"},
        BadLevel{.what = "too steep",
                 .text = "[[ramp]]\nposition = [0, 0, 0]\nwidth = 1\nlength = 1\nrise = 5\n",
                 .expected = "'rise' = 5"},
        BadLevel{.what = "single table for pieces",
                 .text = "[platform]\nposition = [0, 0, 0]\nsize = [1, 1, 1]\n",
                 .expected = "must be written as [[platform]] tables"},
        BadLevel{.what = "no platforms", .text = "", .expected = "needs at least one [[platform]]"},
        BadLevel{.what = "camera heading out of range",
                 .text = "camera_yaw = 400\n[[platform]]\nposition = [0, 0, 0]\nsize = [1, 1, 1]\n",
                 .expected = "bad.toml:1:14: 'camera_yaw' = 400 is out of range"},
        BadLevel{.what = "view without a camera",
                 .text = "[[view]]\nname = \"v\"\ntarget = [0, 0, -1]\nmarble = [0, 0, 0]\n",
                 .expected = "a [[view]] is missing 'camera'"},
        BadLevel{.what = "view without a name",
                 .text = "[[view]]\ncamera = [0, 1, 0]\ntarget = [0, 0, -1]\nmarble = [0, 0, 0]\n",
                 .expected = "a [[view]] is missing 'name'"},
        BadLevel{.what = "view with an empty name",
                 .text = "[[view]]\nname = \"\"\ncamera = [0, 1, 0]\ntarget = [0, 0, -1]\nmarble = [0, 0, 0]\n",
                 .expected = "bad.toml:2:8: 'name' must be a non-empty string"},
        BadLevel{.what = "view looking at its own camera",
                 .text = "[[view]]\nname = \"v\"\ncamera = [0, 1, 0]\ntarget = [0, 1, 0]\nmarble = [0, 0, 0]\n",
                 .expected = "'target' must differ from its 'camera'"},
        BadLevel{.what = "view name that would split a table cell",
                 .text = "[[view]]\nname = \"a | b\"\ncamera = [0, 1, 0]\ntarget = [0, 0, -1]\nmarble = [0, 0, 0]\n",
                 .expected = "bad.toml:2:8: 'name' may only use letters, digits"},
        BadLevel{.what = "view looking straight down",
                 .text = "[[view]]\nname = \"v\"\ncamera = [0, 10, 0]\ntarget = [0, 0, 0]\nmarble = [0, 0, 0]\n",
                 .expected = "a [[view]]'s direction may be at most 85.9 degrees up or down"},
        BadLevel{.what = "two views with one name",
                 .text = "[[view]]\nname = \"v\"\ncamera = [0, 1, 3]\ntarget = [0, 0, 0]\nmarble = [0, 0, 0]\n"
                         "[[view]]\nname = \"v\"\ncamera = [0, 1, 3]\ntarget = [0, 0, 0]\nmarble = [0, 0, 0]\n",
                 .expected = "bad.toml:6:1: a second [[view]] named 'v'"},
        BadLevel{.what = "too large",
                 .text = "[[platform]]\nposition = [0, 0, 0]\nsize = [200, 0.3, 200]\n",
                 .expected = "the level is too large"},
    };
    for (const BadLevel& bad : bad_levels) {
        // The valid start/goal go last, so the broken part keeps its line numbers.
        const std::string text = std::string{bad.text} + std::string{kValid};
        auto parsed = parse_level(text, "bad.toml");
        const bool ok = !parsed && parsed.error().starts_with("bad.toml:") &&
                        parsed.error().find(bad.expected) != std::string::npos;
        c.check(ok, std::format("rejected with a clear error: {}", bad.what));
        if (!ok) {
            kiln::log::error("         got: {}", parsed ? std::string{"(parsed)"} : parsed.error());
        }
    }
    // --screenshot passes any finite floats: a direction past float range must not slip through as horizontal.
    c.check(!check_view_direction(glm::vec3{0.0f}, glm::vec3{0.0f, 1e30f, 0.0f}) &&
                !check_view_direction(glm::vec3{0.0f}, glm::vec3{1e30f, 0.0f, 0.0f}) &&
                check_view_direction(glm::vec3{0.0f, 2.0f, 6.0f}, glm::vec3{0.0f, 0.5f, 0.0f}),
            "a view direction out of float range is rejected, an ordinary one accepted");
    // F12 logs whatever the fly camera shows, up to its pitch limit: that pose, rounded as logged, must be accepted.
    const float limit = kiln::FlySettings{}.max_pitch;
    const auto ahead = [](float pitch) { return glm::vec3{0.0f, std::sin(pitch), -std::cos(pitch)} * 10.0f; };
    const glm::vec3 logged = glm::round(ahead(limit) * 1000.0f) / 1000.0f;
    c.check(check_view_direction(glm::vec3{0.0f}, logged) && check_view_direction(glm::vec3{0.0f}, -logged) &&
                !check_view_direction(glm::vec3{0.0f}, ahead(limit + 0.01f)),
            "a view at the fly camera's pitch limit is accepted (as logged), a steeper one rejected");
    auto missing = parse_level("[start]\nposition = [0, 0, 0]\n[[platform]]\nposition = [0,0,0]\nsize = [1,1,1]\n",
                               "bad.toml");
    c.check(!missing && missing.error().find("[goal]") == std::string::npos &&
                missing.error().find("missing 'goal'") != std::string::npos,
            "rejected with a clear error: missing [goal]");
    auto turned = parse_level("camera_yaw = -90\n[[platform]]\nposition = [0, 0, 0]\nsize = [1, 1, 1]\n"
                              "[start]\nposition = [0, 0, 0]\n[goal]\nposition = [0, 0, 0]\n",
                              "turned.toml");
    c.check(turned && std::abs(turned->camera_yaw + (std::numbers::pi_v<float> / 2.0f)) < 1e-6f,
            "camera_yaw is read in degrees");
    c.check(turned && turned->views.empty(), "a level without [[view]]s has none");
    auto viewed = parse_level("[[platform]]\nposition = [0, 0, 0]\nsize = [1, 1, 1]\n"
                              "[start]\nposition = [0, 0, 0]\n[goal]\nposition = [0, 0, 0]\n"
                              "[[view]]\nname = \"first\"\ncamera = [0, 2, 3]\ntarget = [0, 0, -1]\nmarble = [1, 0, 0]\n"
                              "[[view]]\nname = \"second\"\ncamera = [4, 1, 0]\ntarget = [0, 1, 0]\nmarble = [0, 0, 0]\n",
                              "viewed.toml");
    c.check(viewed && viewed->views.size() == 2 && viewed->views[0].name == "first" &&
                viewed->views[0].camera == glm::vec3{0.0f, 2.0f, 3.0f} &&
                viewed->views[0].target == glm::vec3{0.0f, 0.0f, -1.0f} &&
                viewed->views[0].marble == glm::vec3{1.0f, 0.0f, 0.0f} && viewed->views[1].name == "second",
            "[[view]]s are read in file order: name, camera, target, marble");
    std::string crowded{"[[platform]]\nposition = [0, 0, 0]\nsize = [1, 1, 1]\n"
                        "[start]\nposition = [0, 0, 0]\n[goal]\nposition = [0, 0, 0]\n"};
    for (int i = 0; i < 65; ++i) {
        crowded += std::format("[[view]]\nname = \"v{}\"\n", i);
        crowded += "camera = [0, 1, 3]\ntarget = [0, 0, 0]\nmarble = [0, 0, 0]\n";
    }
    const auto revised = [](std::string_view value) {
        return parse_level(std::format("revision = {}\n{}", value, kTestLevel), "revision.toml");
    };
    auto revision_seven = revised("7");
    auto default_revision = parse_level(kTestLevel, "test.toml");
    c.check(revision_seven && revision_seven->revision == 7 && default_revision && default_revision->revision == 1,
            "a level's revision parses, and is 1 when absent");
    c.check(!revised("0") && !revised("2.0") && !revised("true") && !revised("\"3\"") && !revised("4294967296"),
            "a revision that isn't a positive 32-bit integer is rejected");
    // Difficulty and medals (PLAN 10.10, 10.5).
    const auto rated = [](std::string_view value) {
        return parse_level(std::format("difficulty = {}\n{}", value, kTestLevel), "rated.toml");
    };
    auto rated_five = rated("5");
    c.check(rated_five && rated_five->difficulty == std::uint8_t{5} && default_revision && !default_revision->difficulty &&
                !rated("0") && !rated("6") && !rated("2.0") && !rated("\"easy\""),
            "a difficulty is an integer from 1 to 5, and absent when not rated");
    c.check(difficulty_name(1) == "very easy" && difficulty_name(5) == "insane" && difficulty_name(0).empty() &&
                difficulty_name(6).empty(),
            "difficulties 1 to 5 have names");
    const auto with_medals = [](std::string_view keys) {
        return parse_level(std::format("{}\n[medals]\n{}\n", kTestLevel, keys), "medals.toml");
    };
    auto medals = with_medals("gold = 9\nsilver = 10.0\nbronze = 16.5\ncreator = 8.458");
    c.check(medals && medals->medals && medals->medals->gold == 9.0 && medals->medals->silver == 10.0 &&
                medals->medals->bronze == 16.5 && medals->medals->creator == 8.458 && !default_revision->medals,
            "[medals] parses, and is absent when not stated");
    c.check(!with_medals("gold = 9\nsilver = 10\nbronze = 16.5") &&
                !with_medals("gold = 9\nsilver = 9\nbronze = 16.5\ncreator = 8") &&
                !with_medals("gold = 9\nsilver = 10\nbronze = 16.5\ncreator = 9.5") &&
                !with_medals("gold = 9\nsilver = 10\nbronze = 16.5\ncreator = 0") &&
                !with_medals("gold = 9\nsilver = 10\nbronze = inf\ncreator = 8") &&
                !with_medals("gold = 9\nsilver = 10\nbronze = 16.5\ncreator = 8\nplatinum = 7"),
            "medal times missing, out of order, not positive, not finite or unknown are rejected");
    c.check(with_medals("creator = 8\ngold = 9\nsilver = 10\nbronze = 3600") &&
                !with_medals("creator = 8\ngold = 9\nsilver = 10\nbronze = 3600.5"),
            "a medal time is at most an hour");
    auto too_many = parse_level(crowded, "crowded.toml");
    c.check(!too_many && too_many.error().find("at most 64 [[view]]s") != std::string::npos,
            "a level with more than 64 [[view]]s is rejected (the frame tag holds the view index)");

    // The shipped levels must load (they're copied next to the executable).
    auto directory = levels_directory();
    if (const std::filesystem::path* dir = c.expect(directory, "the levels directory is found")) {
        auto shipped1 = load_level(*dir / "level1.toml");
        c.expect(shipped1, "level1.toml loads");
        auto shipped2 = load_level(*dir / "level2.toml");
        c.expect(shipped2, "level2.toml loads");
        auto shipped3 = load_level(*dir / "level3.toml");
        c.expect(shipped3, "level3.toml loads");
        auto shipped4 = load_level(*dir / "level4.toml");
        c.expect(shipped4, "level4.toml loads");
        auto shipped5 = load_level(*dir / "level5.toml");
        c.expect(shipped5, "level5.toml loads");
        // Every course states its revision (PLAN 10.9): the default of 1 would silently wipe nothing or everything.
        const CourseRevisions revisions = read_course_revisions(*dir);
        for (std::size_t i = 0; i < kCourses.size(); ++i) {
            const auto text = kiln::read_file(*dir / kCourses[i].file, std::size_t{1} << 20);
            const std::string_view view = text ? std::string_view{reinterpret_cast<const char*>(text->data()),
                                                                  text->size()}
                                               : std::string_view{};
            const bool declared = view.starts_with("revision = ") || view.find("\nrevision = ") != std::string_view::npos;
            const auto loaded = load_level(*dir / kCourses[i].file);
            c.check(declared && loaded && revisions[i] == loaded->revision,
                    std::format("{} declares its revision, and read_course_revisions reads it", kCourses[i].id));
            c.check(loaded && loaded->difficulty, std::format("{} has a difficulty", kCourses[i].id));
        }
        auto benchmark = load_level(*dir / "benchmark.toml");
        if (const Level* b = c.expect(benchmark, "benchmark.toml loads")) {
            c.check(!b->views.empty() && !b->pegs.empty() && !b->movers.empty() && !b->spinners.empty() &&
                        !b->ramps.empty() && !b->blocks.empty(),
                    "benchmark.toml has views and every piece type");
        }
        auto playground = load_level(*dir / "playground.toml");
        if (c.expect(playground, "playground.toml loads")) {
            const LevelGeometry g = build_level(*playground);
            c.check(g.shapes.size() == playground->platforms.size() + playground->ramps.size() +
                                           playground->blocks.size() + playground->rails.size(),
                    "the playground builds one collision shape per piece");
        }
    }
}

// The level writer: every shipped level and one with every kind of piece read back from their text as the same level.
void test_level_writing(Checker& c)
{
    kiln::log::info("Taw self test: writing level files");
    auto directory = levels_directory();
    if (!c.expect(directory, "levels directory found")) {
        return;
    }
    for (const std::string_view file : {"level1.toml", "level2.toml", "level3.toml", "level4.toml", "level5.toml",
                                        "playground.toml", "benchmark.toml"}) {
        auto level = load_level(*directory / file);
        if (!c.expect(level, std::format("{} loads", file))) {
            continue;
        }
        const std::string text = serialize_level(*level, "a comment\nof two lines");
        auto read = parse_level(text, "written.toml");
        if (!c.expect(read, std::format("{} reads back", file))) {
            continue;
        }
        const LevelGeometry before = build_level(*level);
        const LevelGeometry after = build_level(*read);
        bool same = text.starts_with("# a comment\n# of two lines\nname") && read->name == level->name &&
                    read->revision == level->revision && read->difficulty == level->difficulty &&
                    read->medals.has_value() == level->medals.has_value() && close(read->start, level->start, 0.0f) &&
                    close(read->goal.position, level->goal.position, 0.0f) && read->goal.across == level->goal.across &&
                    read->checkpoints.size() == level->checkpoints.size() && read->views.size() == level->views.size() &&
                    read->pegs.size() == level->pegs.size() && read->movers.size() == level->movers.size() &&
                    read->spinners.size() == level->spinners.size() && before.kill_height == after.kill_height &&
                    before.shapes.size() == after.shapes.size();
        const auto same_line = [](const CourseLine& x, const CourseLine& y) {
            return x.position == y.position && x.across == y.across && x.half_length == y.half_length && x.room == y.room;
        };
        same = same && std::abs(read->camera_yaw - level->camera_yaw) < 1e-6f && same_line(read->goal, level->goal) &&
               std::ranges::equal(read->checkpoints, level->checkpoints, same_line) &&
               std::ranges::equal(read->views, level->views, [](const View& x, const View& y) {
                   return x.name == y.name && x.camera == y.camera && x.target == y.target && x.marble == y.marble;
               });
        if (same && level->medals) {
            same = read->medals && read->medals->gold == level->medals->gold &&
                   read->medals->silver == level->medals->silver && read->medals->bronze == level->medals->bronze &&
                   read->medals->creator == level->medals->creator;
        }
        for (std::size_t i = 0; same && i < before.shapes.size(); ++i) {
            // Banks and yaws pass through degrees, so turned pieces may differ in the last digits.
            same = close(before.piece_bounds[i].min, after.piece_bounds[i].min, 1e-4f) &&
                   close(before.piece_bounds[i].max, after.piece_bounds[i].max, 1e-4f);
        }
        for (std::size_t i = 0; same && i < level->movers.size(); ++i) {
            const Mover& a = level->movers[i];
            const Mover& b = read->movers[i];
            same = a.position == b.position && a.size == b.size && a.travel == b.travel && a.period == b.period &&
                   a.dwell == b.dwell && a.phase == b.phase;
        }
        for (std::size_t i = 0; same && i < level->spinners.size(); ++i) {
            const Spinner& a = level->spinners[i];
            const Spinner& b = read->spinners[i];
            same = a.position == b.position && a.length == b.length && a.width == b.width && a.height == b.height &&
                   a.speed == b.speed && a.clockwise == b.clockwise && a.angle == b.angle && a.arms == b.arms;
        }
        for (std::size_t i = 0; same && i < level->pegs.size(); ++i) {
            same = level->pegs[i].position == read->pegs[i].position && level->pegs[i].radius == read->pegs[i].radius &&
                   level->pegs[i].height == read->pegs[i].height;
        }
        c.check(same, std::format("{} is the same level after writing and reading it", file));
    }
    auto quoted = parse_level(kTestLevel, "test.toml");
    if (c.expect(quoted, "the test level parses")) {
        quoted->name = "a \"quoted\" \\ name\nof two lines";
        auto read = parse_level(serialize_level(*quoted, ""), "quoted.toml");
        c.check(read && read->name == quoted->name, "a name with quotes, a backslash and a line break reads back");
    }
}

void test_level_building(Checker& c)
{
    kiln::log::info("Taw self test: level geometry");
    auto level = parse_level(kTestLevel, "test.toml");
    if (!level) {
        c.check(false, "the test level parses");
        return;
    }
    const LevelGeometry g = build_level(*level);
    c.check(g.shapes.size() == 7 && g.piece_bounds.size() == g.shapes.size(),
            "one collision shape per platform, ramp and block");
    const kiln::MeshData& mesh = g.mesh;
    const auto vertex_count = static_cast<std::uint32_t>(mesh.vertices.size());
    c.check(!mesh.indices.empty() && mesh.indices.size() % 3 == 0 &&
                std::ranges::all_of(mesh.indices, [&](std::uint32_t i) { return i < vertex_count; }),
            "the merged mesh is one valid triangle list");
    c.check(std::ranges::all_of(mesh.vertices,
                                [](const kiln::Vertex& v) { return std::abs(glm::length(v.normal) - 1.0f) < 1e-4f; }),
            "merged normals are unit length");

    // Render pieces and collision shapes come from the same numbers: their bounds agree. A ramp's rounded high edge
    // dips below the sharp shape's top (procgen::ramp()), by less than its radius.
    bool bounds_ok = true;
    for (std::size_t i = 0; i < g.shapes.size(); ++i) {
        const CollisionShape& shape = g.shapes[i];
        const Bounds sharp = sharp_bounds(shape);
        const Bounds& rendered = g.piece_bounds[i];
        const bool ramp = shape.kind == CollisionShape::Kind::Ramp;
        const float top_tolerance = ramp ? shape.convex_radius : 1e-4f;
        const bool ok = glm::all(glm::lessThan(glm::abs(rendered.min - sharp.min), glm::vec3{1e-4f})) &&
                        std::abs(rendered.max.x - sharp.max.x) < 1e-4f &&
                        std::abs(rendered.max.z - sharp.max.z) < 1e-4f && rendered.max.y <= sharp.max.y + 1e-4f &&
                        rendered.max.y >= sharp.max.y - top_tolerance;
        if (!ok) {
            kiln::log::error("         shape {}: rendered ({:.4f} {:.4f} {:.4f})..({:.4f} {:.4f} {:.4f}), sharp "
                             "({:.4f} {:.4f} {:.4f})..({:.4f} {:.4f} {:.4f})",
                             i, rendered.min.x, rendered.min.y, rendered.min.z, rendered.max.x, rendered.max.y,
                             rendered.max.z, sharp.min.x, sharp.min.y, sharp.min.z, sharp.max.x, sharp.max.y,
                             sharp.max.z);
        }
        bounds_ok = bounds_ok && ok;
    }
    c.check(bounds_ok, "each collision shape's bounds match its render pieces");

    // Placement: platforms hang below their top face, blocks stand on their bottom face, and each ramp's low edge
    // starts at its position (top surface there) and rises towards its direction.
    c.check(std::abs(g.piece_bounds[0].max.y - 0.0f) < 1e-4f && std::abs(g.piece_bounds[0].min.y + 0.3f) < 1e-4f &&
                std::abs(g.piece_bounds[6].min.y - 1.0f) < 1e-4f && std::abs(g.piece_bounds[6].max.y - 1.8f) < 1e-4f,
            "platforms are placed by their top face, blocks by their bottom face");
    bool ramps_ok = true;
    for (std::size_t r = 0; r < level->ramps.size(); ++r) {
        const Ramp& ramp = level->ramps[r];
        const Bounds& rendered = g.piece_bounds[level->platforms.size() + r];
        const float radius = g.shapes[level->platforms.size() + r].convex_radius;
        constexpr std::array<glm::vec3, 4> kAxes{{{0, 0, -1}, {0, 0, 1}, {-1, 0, 0}, {1, 0, 0}}};
        const glm::vec3 axis = kAxes[static_cast<std::size_t>(ramp.direction)];
        // The rendered ramp's extent along its direction: from its position (low edge) to `length` further on.
        const float low = std::min(glm::dot(rendered.min, axis), glm::dot(rendered.max, axis));
        const float high = std::max(glm::dot(rendered.min, axis), glm::dot(rendered.max, axis));
        const float start = glm::dot(ramp.position, axis);
        ramps_ok = ramps_ok && std::abs(low - start) < 1e-4f && std::abs(high - (start + ramp.length)) < 1e-4f &&
                   std::abs(rendered.min.y - (ramp.position.y - ramp.thickness)) < 1e-4f &&
                   rendered.max.y > ramp.position.y + ramp.rise - (2.0f * radius);
        // The highest vertex lies at the far end, so it rises towards the direction rather than away from it.
        float top = std::numeric_limits<float>::lowest();
        glm::vec3 top_position{0.0f};
        for (const kiln::Vertex& v : mesh.vertices) {
            if (v.position.y > top && glm::all(glm::greaterThanEqual(v.position, rendered.min - 1e-5f)) &&
                glm::all(glm::lessThanEqual(v.position, rendered.max + 1e-5f))) {
                top = v.position.y;
                top_position = v.position;
            }
        }
        ramps_ok = ramps_ok && glm::dot(top_position, axis) > start + (0.5f * ramp.length);
    }
    c.check(ramps_ok, "ramps start at their position and rise towards their direction");
    c.check(std::abs(g.kill_height - (g.bounds.min.y - kKillDepth)) < 1e-5f,
            "the default kill height lies below the level's lowest point");

    // A length whose float cuts used to leave a sliver of a plank (0.1 mm, below the bevel's minimum; PR #34 review):
    // plank cuts are whole thirds of a plank, and the last one ends exactly at the platform's end.
    auto long_level = parse_level("[start]\nposition = [0, 0, 0]\n[goal]\nposition = [0, 0, 0]\n[[platform]]\n"
                                  "position = [0, 0, 0]\nsize = [0.5, 0.3, 159.01]\n",
                                  "long.toml");
    if (const Level* l = c.expect(long_level, "a long platform parses")) {
        const LevelGeometry long_geometry = build_level(*l);
        const Bounds sharp = sharp_bounds(long_geometry.shapes[0]);
        const Bounds& rendered = long_geometry.piece_bounds[0];
        // 54 planks of 2.94 m: the mesh is exactly 54 bevelled boxes (the finish line is drawn on its own).
        const std::size_t box_vertices =
            kiln::procgen::bevelled_box(glm::vec3{0.25f, 0.15f, 1.0f}, 0.015f).vertices.size();
        c.check(glm::all(glm::lessThan(glm::abs(rendered.min - sharp.min), glm::vec3{1e-3f})) &&
                    glm::all(glm::lessThan(glm::abs(rendered.max - sharp.max), glm::vec3{1e-3f})) &&
                    long_geometry.mesh.vertices.size() == 54 * box_vertices,
                "a long platform is laid from whole planks, without a sliver at its end");
    }
}

void test_checkpoints(Checker& c)
{
    kiln::log::info("Taw self test: checkpoint lines (PLAN 10.3a, 10.8a)");
    // A floor (x -5..5, z -20..2) with a checkpoint across it, then a 2 m wide arm heading left (x -11..-5,
    // z -13..-11) with the second, and the goal on the floor beyond them.
    constexpr std::string_view kText = "[start]\nposition = [0, 0, 0]\n[goal]\nposition = [0, 0, -18]\n"
                                       "[[platform]]\nposition = [0, 0, -9]\nsize = [10, 0.3, 22]\n"
                                       "[[platform]]\nposition = [-8, 0, -12]\nsize = [6, 0.3, 2]\n"
                                       "[[checkpoint]]\nposition = [0, 0, -6]\n"
                                       "[[checkpoint]]\nposition = [-8, 0.005, -12]\ndirection = \"left\"\n";
    auto level = parse_level(kText, "checkpoints.toml");
    const Level* l = c.expect(level, "a level with checkpoints parses");
    if (l == nullptr) {
        return;
    }
    c.check(l->checkpoints.size() == 2 && l->checkpoints[0].position == glm::vec3{0.0f, 0.0f, -6.0f} &&
                l->checkpoints[0].across == glm::vec3{1.0f, 0.0f, 0.0f} && l->checkpoints[0].half_length == 5.0f &&
                l->checkpoints[1].position == glm::vec3{-8.0f, 0.005f, -12.0f} &&
                l->checkpoints[1].across == glm::vec3{0.0f, 0.0f, 1.0f} && l->checkpoints[1].half_length == 1.0f,
            "checkpoints are read in file (course) order, each a line across its platform's whole width");

    std::string too_many;
    for (std::size_t i = 0; i <= kMaxCheckpoints; ++i) {
        too_many += "[[checkpoint]]\nposition = [0, 0, 0]\n";
    }
    for (const auto& [what, text, expected] :
         {std::tuple{"a checkpoint without a position", std::string{"[[checkpoint]]\n"},
                     std::string{"a [[checkpoint]] is missing 'position'"}},
          std::tuple{"a checkpoint with a size", std::string{"[[checkpoint]]\nposition = [0, 0, 0]\nsize = 2\n"},
                     std::string{"unknown key 'size' in a [[checkpoint]]"}},
          std::tuple{"a checkpoint with a wrong direction",
                     std::string{"[[checkpoint]]\nposition = [0, 0, 0]\ndirection = \"up\"\n"},
                     std::string{R"('direction' must be "forward", "back", "left" or "right")"}},
          std::tuple{"a checkpoint off every platform", std::string{"[[checkpoint]]\nposition = [0, 0, 3]\n"},
                     std::string{"a [[checkpoint]] must stand on the top face of a flat (unbanked) [[platform]]"}},
          std::tuple{"a checkpoint above a platform", std::string{"[[checkpoint]]\nposition = [0, 0.05, 0]\n"},
                     std::string{"a [[checkpoint]] must stand on the top face of a flat (unbanked) [[platform]]"}},
          std::tuple{"a checkpoint on a banked platform",
                     std::string{"[[checkpoint]]\nposition = [10, 0, 0]\n"
                                 "[[platform]]\nposition = [10, 0, 0]\nsize = [2, 0.3, 2]\nbank = 10\n"},
                     std::string{"a [[checkpoint]] must stand on the top face of a flat (unbanked) [[platform]]"}},
          std::tuple{"a checkpoint off its platform's centre", std::string{"[[checkpoint]]\nposition = [0.3, 0, 0]\n"},
                     std::string{"a [[checkpoint]] must be centred across its platform: it is 0.300 m off x = 0.000"}},
          std::tuple{"a checkpoint heading left, off centre",
                     std::string{"[[checkpoint]]\nposition = [0, 0, -0.2]\ndirection = \"left\"\n"},
                     std::string{"it is -0.200 m off z = 0.000"}},
          std::tuple{"too many checkpoints", too_many,
                     std::format("a level may have at most {} [[checkpoint]]s", kMaxCheckpoints)}}) {
        const std::string bad = text + "[[platform]]\nposition = [0, 0, 0]\nsize = [1, 1, 1]\n" +
                                "[start]\nposition = [0, 0, 0]\n[goal]\nposition = [0, 0, 0]\n";
        auto parsed = parse_level(bad, "bad.toml");
        const bool ok = !parsed && parsed.error().find(expected) != std::string::npos;
        c.check(ok, std::format("rejected with a clear error: {}", what));
        if (!ok) {
            kiln::log::error("         got: {}", parsed ? std::string{"(parsed)"} : parsed.error());
        }
    }

    // The crossing: swept between two ticks' centres, so no speed skips it; either way; the whole width.
    const CourseLine& across_x = l->checkpoints[0];
    const CourseLine& across_z = l->checkpoints[1];
    constexpr float kR = kMarbleRadius;
    const auto at = [](float x, float y, float z) { return glm::vec3{x, y, z}; };
    const float edge = across_x.half_length + kR; // the marble's side touching the line's end
    const float top = kLineHeight + kR;     // its underside touching the poles' top
    c.check(crosses_line(across_x, at(0, kR, -5.99f), at(0, kR, -6.01f), kR) &&
                crosses_line(across_x, at(0, kR, -5.9f), at(0, kR, -6.025f), kR) && // 30 m/s, one tick
                crosses_line(across_x, at(0, kR, 0.0f), at(0, kR, -12.0f), kR) &&   // a whole run in one tick
                crosses_line(across_x, at(0, kR, -6.1f), at(0, kR, -5.9f), kR) &&   // backwards
                crosses_line(across_x, at(0, kR, -5.9f), at(0, kR, -6.0f), kR) &&   // ending on it
                crosses_line(across_x, at(edge - 0.001f, kR, -5.9f), at(edge - 0.001f, kR, -6.1f), kR) &&
                crosses_line(across_x, at(-(edge - 0.001f), kR, -5.9f), at(-(edge - 0.001f), kR, -6.1f), kR) &&
                crosses_line(across_x, at(0, top - 0.001f, -5.9f), at(0, top - 0.001f, -6.1f), kR) && // a hop
                crosses_line(across_x, at(3, kR, -5.0f), at(-3, 1.0f, -7.0f), kR) && // diagonal, in the air
                crosses_line(across_z, at(-7.9f, kR, -12.0f), at(-8.1f, kR, -12.0f), kR) &&
                crosses_line(across_z, at(-7.9f, kR, -13.49f), at(-8.1f, kR, -13.49f), kR),
            "a checkpoint line is crossed at any speed, either way, across the platform's whole width and on a hop");
    c.check(!crosses_line(across_x, at(0, kR, -5.0f), at(0, kR, -5.9f), kR) &&  // short of it
                !crosses_line(across_x, at(0, kR, -6.0f), at(0, kR, -6.1f), kR) && // starting on it
                !crosses_line(across_x, at(0, kR, -6.1f), at(0, kR, -7.0f), kR) && // beyond it
                !crosses_line(across_x, at(edge + 0.01f, kR, -5.9f), at(edge + 0.01f, kR, -6.1f), kR) &&
                !crosses_line(across_x, at(0, top + 0.01f, -5.9f), at(0, top + 0.01f, -6.1f), kR) &&
                !crosses_line(across_x, at(0, -kR - 0.01f, -5.9f), at(0, -kR - 0.01f, -6.1f), kR) &&
                !crosses_line(across_z, at(-7.9f, kR, -13.51f), at(-8.1f, kR, -13.51f), kR) &&
                !crosses_line(across_z, at(-7.0f, kR, -11.0f), at(-7.0f, kR, -13.0f), kR), // along it
            "not beside the platform, above the poles, under the surface, short of the line, along it or starting on it");

    // The finish is a line like the checkpoints, read from [goal] with the same rules.
    c.check(l->goal.position == glm::vec3{0.0f, 0.0f, -18.0f} && l->goal.across == glm::vec3{1.0f, 0.0f, 0.0f} &&
                l->goal.half_length == 5.0f && crosses_line(l->goal, at(0, kR, -17.9f), at(0, kR, -18.1f), kR) &&
                !crosses_line(l->goal, at(5.6f, kR, -17.9f), at(5.6f, kR, -18.1f), kR),
            "the finish is a line across its platform, crossed like a checkpoint's");
    for (const auto& [what, text, expected] :
         {std::tuple{"a finish off every platform", std::string{"[goal]\nposition = [0, 0, 3]\n"},
                     std::string{"the [goal] must stand on the top face of a flat (unbanked) [[platform]]"}},
          std::tuple{"a finish off its platform's centre", std::string{"[goal]\nposition = [0.3, 0, 0]\n"},
                     std::string{"the [goal] must be centred across its platform: it is 0.300 m off x = 0.000"}},
          std::tuple{"a finish with a size", std::string{"[goal]\nposition = [0, 0, 0]\nsize = 2\n"},
                     std::string{"unknown key 'size' in the [goal]"}}}) {
        const std::string bad =
            text + "[[platform]]\nposition = [0, 0, 0]\nsize = [1, 1, 1]\n[start]\nposition = [0, 0, 0]\n";
        auto parsed = parse_level(bad, "bad.toml");
        const bool ok = !parsed && parsed.error().find(expected) != std::string::npos;
        c.check(ok, std::format("rejected with a clear error: {}", what));
        if (!ok) {
            kiln::log::error("         got: {}", parsed ? std::string{"(parsed)"} : parsed.error());
        }
    }

    // The bands are drawn on their own (so their look can change): not in the merged level mesh, no collision shape.
    // A band is 6 mm thin and its platform's width less the inset across it.
    const LevelGeometry g = build_level(*l);
    const bool merged = std::ranges::any_of(g.mesh.vertices, [](const kiln::Vertex& v) { return v.position.y > 1e-4f; });
    const auto bounds_of = [](const kiln::MeshData& mesh) {
        Bounds b = kEmptyBounds;
        for (const kiln::Vertex& v : mesh.vertices) {
            b.min = glm::min(b.min, v.position);
            b.max = glm::max(b.max, v.position);
        }
        return b;
    };
    const kiln::MeshData finish_band = line_band_mesh(l->goal, true);
    const Bounds finish_bounds = bounds_of(finish_band);
    const Bounds band_x = bounds_of(line_band_mesh(across_x, false));
    const Bounds band_z = bounds_of(line_band_mesh(across_z, false));
    const auto near = [](float a, float b) { return std::abs(a - b) < 1e-4f; };
    // The mesh reaches past the paint by the filter's room, but not past the platform's edges, however near they are.
    CourseLine at_edge = across_x;
    at_edge.room = 0.1f;
    CourseLine roomy = across_x;
    roomy.room = 5.0f;
    const float half_stripe = kCheckpointBandWidth * 0.5f;
    c.check(near(bounds_of(line_band_mesh(at_edge, false)).max.z, 0.1f - kLineBandInset) &&
                near(bounds_of(line_band_mesh(roomy, false)).max.z, half_stripe + kLineBlendRoom),
            "a line's mesh has room to blend its paint, but stays on its platform");
    const auto half_band = [&](const CourseLine& line) {
        return std::min(half_stripe + kLineBlendRoom, line.room - kLineBandInset);
    };
    c.check(!merged && g.shapes.size() == 2 && g.pegs.empty() && near(band_x.min.y, 0.0f) &&
                near(band_x.max.y, 0.006f) && near(band_x.max.x, 5.0f - kLineBandInset) &&
                near(band_x.min.x, -(5.0f - kLineBandInset)) && near(band_x.max.z, half_band(across_x)) &&
                near(band_z.max.z, 1.0f - kLineBandInset) && near(band_z.max.x, half_band(across_z)),
            "a checkpoint's line is 6 mm thin across its platform, drawn on its own without collision; no line "
            "adds a peg");
    const bool finish_along_x = std::abs(l->goal.across.x) > 0.5f;
    const float finish_length = finish_along_x ? finish_bounds.max.x : finish_bounds.max.z;
    const float finish_width = finish_along_x ? finish_bounds.max.z : finish_bounds.max.x;
    // The paint itself is line.frag's, from the uv (metres along and across the line) and the params.
    const glm::vec4 paint = line_band_params(l->goal, true);
    const glm::vec4 stripe = line_band_params(across_x, false);
    const float painted_length = 2.0f * (l->goal.half_length - kLineBandInset);
    const float columns = painted_length / paint.z;
    const bool uv_in_metres = std::ranges::all_of(finish_band.vertices, [&](const kiln::Vertex& v) {
        const float along = finish_along_x ? v.position.x : v.position.z;
        const float across = finish_along_x ? v.position.z : v.position.x;
        return near(v.uv.x, along + (0.5f * painted_length)) && near(v.uv.y, across);
    });
    c.check(near(finish_bounds.min.y, 0.0f) && near(finish_bounds.max.y, 0.006f) &&
                near(finish_length, l->goal.half_length - kLineBandInset) &&
                near(finish_width, std::min(paint.x + kLineBlendRoom, l->goal.room - kLineBandInset)) && uv_in_metres &&
                near(paint.x, 0.5f * kFinishSquare * static_cast<float>(kFinishRows)) && near(paint.y, kFinishSquare) &&
                std::abs(columns - std::round(columns)) < 1e-3f && std::abs(paint.z - kFinishSquare) < 0.03f &&
                near(stripe.x, kCheckpointBandWidth * 0.5f) && stripe.y == 0.0f,
            "the finish line is checkered in whole squares across its platform, a checkpoint's line plain");

    // Flags: two on thin poles near each line's ends, only drawn (no peg, no collision).
    const std::array<glm::vec3, 2> poles = line_poles(across_x);
    const float reach = 5.0f - kLinePoleInset;
    const Bounds rod = bounds_of(line_pole_mesh());
    const Bounds cap = bounds_of(line_pole_cap_mesh());
    c.check(poles[0] == glm::vec3{-reach, 0.0f, -6.0f} && poles[1] == glm::vec3{reach, 0.0f, -6.0f} &&
                line_poles(across_z)[1] == glm::vec3{-8.0f, 0.005f, -12.0f + 1.0f - kLinePoleInset} &&
                near(rod.min.y, 0.0f) && near(rod.max.x, kLinePoleRadius) && near(cap.max.y, kFlagPoleHeight) &&
                rod.max.y > cap.min.y && rod.max.y < cap.max.y && near(cap.max.x, kLineCapRadius),
            "a line's capped poles stand on it inside both ends, thin, as tall as a hop that still counts");
    // Each flag points along its line, towards the middle, whatever way the line runs.
    bool inward = true;
    for (const CourseLine* line : {&across_x, &across_z, &l->goal}) {
        for (const glm::vec3& base : line_poles(*line)) {
            const glm::vec3 pointing = line_flag_rotation(*line, base) * glm::vec3{1.0f, 0.0f, 0.0f};
            inward = inward && glm::dot(pointing, glm::normalize(line->position - base)) > 0.9999f;
        }
    }
    c.check(inward, "a line's flags point along it towards its middle");
    const auto flag_ok = [](const kiln::MeshData& flag, glm::vec2 size) {
        Bounds b = kEmptyBounds;
        for (const kiln::Vertex& v : flag.vertices) {
            b.min = glm::min(b.min, v.position);
            b.max = glm::max(b.max, v.position);
        }
        // Every triangle's winding agrees with its normals, or culling would drop the wrong side.
        bool wound = !flag.indices.empty();
        for (std::size_t i = 0; i + 2 < flag.indices.size(); i += 3) {
            const kiln::Vertex& first = flag.vertices[flag.indices[i]];
            const glm::vec3 face = glm::cross(flag.vertices[flag.indices[i + 1]].position - first.position,
                                              flag.vertices[flag.indices[i + 2]].position - first.position);
            wound = wound && glm::dot(face, first.normal) > -1e-7f; // the pennant's tip: no area
        }
        return wound && std::abs(b.min.x - kLinePoleRadius) < 1e-3f &&
               std::abs(b.max.x - (kLinePoleRadius + size.x)) < 1e-3f && std::abs(b.max.y + kFlagDrop) < 1e-3f &&
               std::abs(b.min.y + kFlagDrop + size.y) < 1e-3f && b.min.z == 0.0f && b.max.z == 0.0f;
    };
    const kiln::MeshData checkered = checkered_flag_mesh();
    const auto dark = std::ranges::count_if(checkered.vertices, [](const kiln::Vertex& v) {
        return v.color == kiln::pack_rgba8(glm::vec4{0.02f, 0.02f, 0.02f, 1.0f});
    });
    c.check(flag_ok(checkered, kCheckeredFlagSize) && flag_ok(pennant_mesh(), kPennantSize) &&
                dark * 2 == static_cast<std::ptrdiff_t>(checkered.vertices.size()),
            "flags hang below the pole's cap towards +X, flat; the checkered one is half black, half cream");
    float widest = 0.0f;
    float apart = 0.0f;
    for (int i = 0; i < 2400; ++i) { // 10 s at 240 Hz
        const double t = i / 240.0;
        widest = std::max(widest, std::abs(flag_sway(t, 0.0f)));
        apart = std::max(apart, std::abs(flag_sway(t, 0.0f) - flag_sway(t, 1.7f)));
    }
    c.check(widest <= kFlagSwayMax && widest > 0.5f * kFlagSwayMax && apart > 0.05f,
            std::format("flags sway slightly (at most {:.2f} rad, {:.2f} seen) and not in step", kFlagSwayMax, widest));

    const double period = 1.0 / kFlagRippleRate;
    c.check(flag_ripple_clock(0.0) == 0.0f &&
                std::abs(flag_ripple_clock(period * 0.5) - std::numbers::pi_v<float>) < 1e-4f &&
                std::abs(flag_ripple_clock((36000.0 * period) + (period * 0.25)) -
                         flag_ripple_clock(period * 0.25)) < 1e-4f,
            "the flags' ripple clock turns once a wave and stays exact after hours");

    // The run: which checkpoint a fall respawns on.
    const glm::vec3 start = l->start;
    constexpr double kDt = 1.0 / 240.0;
    Run run;
    run.pushed();
    const glm::vec3 before = respawn_point(start, l->checkpoints, run);
    const bool took_second = run.reach_checkpoint(1);
    const bool took_first = run.reach_checkpoint(0); // rolled back over the first line
    const bool again = run.reach_checkpoint(1);      // still on the second
    c.check(before == start && took_second && !took_first && !again && run.checkpoint() == 1u,
            "only a later checkpoint moves the respawn point (rolling back over an earlier line doesn't)");
    for (int i = 0; i < 480; ++i) {
        run.tick(kDt);
    }
    run.fell();
    c.check(respawn_point(start, l->checkpoints, run) == l->checkpoints[1].position && run.falls() == 1 &&
                std::abs(run.seconds() - 2.0) < 1e-9 && run.state() == RunState::Running,
            "a fall after a checkpoint respawns on its line's middle: a fall counted, the clock still running");
    Run fresh;
    const bool first_of_fresh = fresh.reach_checkpoint(0);
    run.restart();
    c.check(first_of_fresh && fresh.checkpoint() == 0u && !run.checkpoint().has_value() &&
                respawn_point(start, l->checkpoints, run) == start,
            "a checkpoint counts before the first push too; a restart (R) clears it: back to the start");
    run.pushed();
    (void)run.finish();
    c.check(!run.reach_checkpoint(0) && !run.checkpoint().has_value(), "after the goal, checkpoints are ignored");
    Run stale;
    (void)stale.reach_checkpoint(5);
    c.check(respawn_point(start, l->checkpoints, stale) == start,
            "a checkpoint index beyond the level's checkpoints respawns at the start");
}

} // namespace

void levels_tests(Checker& c)
{
    test_level_parsing(c);
    test_level_writing(c);
    test_level_building(c);
    test_checkpoints(c);
}

} // namespace taw::tests
