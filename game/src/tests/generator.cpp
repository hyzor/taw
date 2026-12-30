// Self tests: generated courses.

#include "tests/support.hpp"

#include "course_driver.hpp"
#include "course_files.hpp"
#include "course_generator.hpp"
#include "hash.hpp"
#include "level.hpp"
#include "marble.hpp"

#include <kiln/core/log.hpp>
#include <kiln/physics/physics.hpp>
#include <kiln/platform/platform.hpp>
#include <kiln/render/renderer.hpp>

#include <glm/geometric.hpp>
#include <glm/vec2.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

namespace taw::tests {
namespace {

// Whether a marble that rolls over the last of a ramp at `from` towards `way` at `speed`, pushing on and not jumping, comes
// down beyond the gap.
bool rolls_across(kiln::physics::World& world, kiln::physics::BodyId marble, const glm::vec3& from, const glm::vec3& way, float speed)
{
    world.reset(marble, from + glm::vec3{0.0f, kMarbleRadius + 0.02f, 0.0f}, {1.0f, 0.0f, 0.0f, 0.0f});
    const glm::vec3 along = glm::normalize(way);
    world.set_linear_velocity(marble, along * speed);
    world.set_angular_velocity(marble, glm::cross(glm::vec3{0.0f, 1.0f, 0.0f}, along) * (speed / kMarbleRadius));
    const glm::vec2 ahead = glm::normalize(glm::vec2{along.x, along.z});
    const float mass = world.mass(marble);
    constexpr float kDt = 1.0f / 240.0f;
    for (int tick = 0; tick < 480; ++tick) {
        const std::optional<Ground> ground = ground_contact(world, marble);
        const glm::vec3 position = world.position(marble);
        if (position.y < from.y - 1.0f) { // lower than any landing: other track may pass under the gap
            return false;
        }
        if (ground && glm::dot(glm::vec2{position.x - from.x, position.z - from.z}, ahead) > 3.0f) {
            return true;
        }
        const Push p = push(ahead, mass, world.linear_velocity(marble), world.angular_velocity(marble), ground.has_value());
        world.add_force(marble, p.force);
        world.add_torque(marble, p.torque);
        world.step(kDt);
    }
    return false;
}

// The pegs that stand partly on nothing, and those that nearly touch another (both seen by the user, 2026-12-29). `world`
// holds the course's track, without its pegs.
std::string misplaced_pegs(const kiln::physics::World& world, const Level& level)
{
    std::string result;
    for (std::size_t i = 0; i < level.pegs.size(); ++i) {
        const Peg& peg = level.pegs[i];
        const auto close = [&](const Peg& other) { return glm::distance(peg.position, other.position) < 0.9f; };
        if (std::ranges::any_of(level.pegs.begin(), level.pegs.begin() + static_cast<std::ptrdiff_t>(i), close)) {
            result += std::format(" two at {:.1f}, {:.1f}, {:.1f}", peg.position.x, peg.position.y, peg.position.z);
        }
        const auto on = [&](const Spinner& each) { return glm::distance(peg.position, each.position) < each.length; };
        if (std::ranges::any_of(level.spinners, on)) {
            continue; // on a disk, which isn't in `world`
        }
        // Not straight along the track: a ray right down the seam of a chute's two boards would meet neither.
        for (const glm::vec2 rim : {glm::vec2{0.8f, 0.6f}, {-0.6f, 0.8f}, {-0.8f, -0.6f}, {0.6f, -0.8f}}) {
            const glm::vec3 above = peg.position + glm::vec3{rim.x * peg.radius, 0.5f, rim.y * peg.radius};
            if (!world.cast_ray(above, {0.0f, -0.53f, 0.0f})) {
                result += std::format(" floating at {:.1f}, {:.1f}, {:.1f}", peg.position.x, peg.position.y, peg.position.z);
                break;
            }
        }
    }
    return result;
}

// No marble gets over a kicker's gap without the jump button, however fast the track before it made it (user, 2026-12-28);
// and every peg stands on the track, clear of the others.
void test_kickers_and_pegs(Checker& c)
{
    struct Found {
        int kickers = 0;
        std::string crossed;
        std::string misplaced;
        bool built = true;
        std::string oversized;
    };
    std::vector<Found> found(100);
    const auto test = [](std::uint32_t seed) -> Found {
        const CourseRecipe recipe{.difficulty = static_cast<std::uint8_t>(2 + (seed % 4)), .seed = seed}; // 1 has none
        const GeneratedCourse course = generate_course(recipe);
        // As the game does it: written to a file and read again, with all of a level's limits.
        if (!parse_level(serialize_level(course.level, ""), recipe_text(recipe))) {
            return {.built = false};
        }
        const LevelGeometry geometry = build_level(course.level);
        auto world = kiln::physics::World::create();
        if (!world || !add_level_body(*world, geometry)) {
            return {.built = false};
        }
        Found result;
        std::size_t vertices = geometry.mesh.vertices.size();
        std::size_t indices = geometry.mesh.indices.size();
        const auto count = [&](const kiln::MeshData& mesh) {
            vertices += mesh.vertices.size();
            indices += mesh.indices.size();
        };
        std::ranges::for_each(geometry.movers, count, &MoverGeometry::mesh);
        std::ranges::for_each(geometry.spinners, count, &SpinnerGeometry::mesh);
        std::ranges::for_each(geometry.pegs, count, &PegGeometry::mesh);
        std::ranges::for_each(geometry.wires, count);
        const auto pieces = static_cast<std::size_t>(level_pieces(course.level));
        if (vertices > pieces * kPieceVertices || indices > pieces * kPieceIndices) {
            result.oversized = std::format(" {} ({} pieces, {} vertices, {} indices)", recipe_text(recipe), pieces, vertices, indices);
        }
        if (const std::string pegs = misplaced_pegs(*world, course.level); !pegs.empty()) {
            result.misplaced = std::format(" {}:{}", recipe_text(recipe), pegs);
        }
        auto marble = add_marble(*world, course.level.start);
        if (!marble) {
            return {.built = false};
        }
        for (std::size_t i = 1; i < course.safe_route.size(); ++i) {
            const RoutePoint& lip = course.safe_route[i];
            if (lip.section != SectionKind::Kicker || !lip.jump) {
                continue;
            }
            ++result.kickers;
            for (const float speed : {5.0f, 8.0f, lip.fastest, lip.fastest + 0.5f}) { // the last to spare
                const glm::vec3 way = lip.position - course.safe_route[i - 1].position;
                if (rolls_across(*world, *marble, lip.position, way, speed)) {
                    result.crossed += std::format(" {} at {:.1f} m/s", recipe_text(recipe), speed);
                }
            }
        }
        return result;
    };
    // On every core, as the sweep: generating them takes most of the time.
    std::atomic<std::uint32_t> next{0};
    const auto work = [&] {
        for (std::uint32_t i = next++; i < found.size(); i = next++) {
            found[i] = test(i + 1);
        }
    };
    {
        std::vector<std::jthread> threads;
        for (unsigned i = 1; i < std::thread::hardware_concurrency(); ++i) {
            threads.emplace_back(work);
        }
        work();
    }
    int kickers = 0;
    std::string crossed;
    std::string misplaced;
    std::string oversized;
    bool built = true;
    for (const Found& one : found) {
        kickers += one.kickers;
        crossed += one.crossed;
        misplaced += one.misplaced;
        oversized += one.oversized;
        built = built && one.built;
    }
    c.check(built, "generated courses can be read as levels, and their physics built");
    c.check(kickers > 5 && crossed.empty(), std::format("{} kickers' gaps take a jump; rolled over:{}", kickers, crossed));
    // Or a course within the limit might not load.
    constexpr std::int64_t kBesides = (20 * 1024 * 3) + 8192; // indices of the marble, and of flags and lines
    const kiln::MeshPoolDesc pool = kiln::RendererDesc{}.mesh_pool;
    c.check(oversized.empty() && (kMaxLevelPieces * kPieceIndices) + kBesides < pool.max_indices &&
                (kMaxLevelPieces * kPieceVertices) + (kBesides / 5) < pool.max_vertices,
            "a course's meshes are no larger than its pieces count for, and the most of those fit the mesh pool;" + oversized);
    c.check(misplaced.empty(), "every peg stands on the track, clear of the others;" + misplaced);
}

// Generated courses (PLAN Step 15): the same everywhere, finishable by the test driver, kept as a few temporary files.
void test_course_generator(Checker& c)
{
    kiln::log::info("Taw self test: generated courses");
    const auto text_of = [](const CourseRecipe& recipe) { return serialize_level(generate_course(recipe).level, ""); };
    const CourseRecipe recipe{.difficulty = 3, .seed = 48213};
    const std::string text = text_of(recipe);
    c.check(text == text_of(recipe) && text != text_of({.difficulty = 3, .seed = 48214}) &&
                text != text_of({.difficulty = 4, .seed = 48213}),
            "a recipe always gives the same course; another seed or difficulty another");
    // The course itself, pinned: it fails when Linux and Windows disagree, and when a change to the generator alters
    // the courses players' seeds name, which must bump kGeneratorVersion (then update the number here).
    std::uint32_t digest = kGeneratorVersion;
    for (const char ch : text) {
        digest = hash32(digest ^ static_cast<unsigned char>(ch));
    }
    constexpr std::uint32_t kPinned = 0xc6e9877f;
    c.check(digest == kPinned, std::format("the pinned recipe gives the pinned course (digest {:#010x})", digest));
    c.check(course_name(recipe, 5) == "Random 3 · 48213" && course_name({.difficulty = 4, .seed = 7}, 7) == "Random 4 · 7" &&
                course_name({.difficulty = 3, .seed = 1}, 6) == "Random 3 · Speed · 1" &&
                course_name({.difficulty = 3, .seed = 1}, 7) == "Random 3 · Height · 1" &&
                course_name({.difficulty = 4, .seed = 7}, 8) == "Random 4 · Height · 7" && recipe_text(recipe) == "3-48213" &&
                parse_recipe("3-48213").has_value() && !parse_recipe("6-1") && !parse_recipe("3-") && !parse_recipe("3-01"),
            "a generated course is named by its recipe, and by the theme its version gives it");

    // Two of every difficulty, both ways through, on seeds of their own (--generator-sweep runs as many as asked).
    c.check(sweep_courses(1, 10), "the test driver finishes every generated course, read back from its file");
    // The driver must be able to fail: without the track after the start pad it falls.
    GeneratedCourse broken = generate_course(recipe);
    broken.level.platforms.resize(1);
    broken.level.ramps.clear();
    const auto fallen = drive_course(broken.level, broken.safe_route);
    c.check(fallen && !fallen->finished && fallen->seconds < 30.0, "the test driver falls where the track is missing");
    // Falling never skips a section (sweep_courses() probes for it above); the probe must be able to find one: a last
    // section moved to just below the start.
    GeneratedCourse folded = generate_course(recipe);
    const auto none = find_skip(folded);
    folded.level.platforms.back().position = folded.level.start + glm::vec3{4.0f, -3.0f, 0.0f};
    const auto skip = find_skip(folded);
    c.check(none && !*none && skip && *skip && (*skip)->from_section == 0 &&
                (*skip)->to_section == folded.platform_sections.back(),
            "a fall onto a later section below is found, and the generator leaves none");

    // Jumping (PLAN 15.4b): the driver clears a gap it can't roll over where the route says so.
    auto gap = parse_level("[[platform]]\nposition = [0, 0, -6]\nsize = [3, 0.3, 16]\n"
                                 "[[platform]]\nposition = [0, 0, -22.5]\nsize = [3, 0.3, 10]\n"
                                 "[start]\nposition = [0, 0, 0]\n[goal]\nposition = [0, 0, -25]\n",
                                 "gap.toml");
    if (c.expect(gap, "a level with a wide gap parses")) {
        std::vector<RoutePoint> route{{.position = {0.0f, 0.0f, 0.0f}, .speed = 7.0f},
                                      {.position = {0.0f, 0.0f, -13.6f}, .speed = 7.0f},
                                      {.position = {0.0f, 0.0f, -27.0f}, .speed = 7.0f}};
        const auto rolled = drive_course(*gap, route);
        route[1].jump = true;
        const auto jumped = drive_course(*gap, route);
        c.check(rolled && !rolled->finished && jumped && jumped->finished,
                "the test driver jumps a gap it can't roll over");
    }
    // A platform level with the first and 4 m beside it, on from a checkpoint: only a jump gets there past the line.
    auto beside = parse_level("[[platform]]\nposition = [0, 0, -2]\nsize = [3, 0.3, 10]\n"
                                    "[[platform]]\nposition = [0, 0, -9]\nsize = [3, 0.3, 4]\n"
                                    "[[platform]]\nposition = [7, 0, 0]\nsize = [3, 0.3, 8]\n"
                                    "[[checkpoint]]\nposition = [0, 0, -9]\ndirection = \"forward\"\n"
                                    "[start]\nposition = [0, 0, 0]\n[goal]\nposition = [7, 0, 2]\n",
                                    "beside.toml");
    if (c.expect(beside, "a level with a checkpoint to jump round parses")) {
        GeneratedCourse course;
        course.level = *beside;
        course.safe_route = {{.position = {0.0f, 0.0f, 0.0f}, .speed = 4.0f, .fastest = kPushTopSpeed}};
        course.platform_sections = {0, 0, 1};
        course.platform_legs = {0, 0, 1};
        const auto past = find_skip(course);
        c.check(past && *past && (*past)->checkpoint && (*past)->jumped, "a jump past a checkpoint is found");
    }
    // The same platform out of reach of the track, but not of a deck that slides towards it.
    auto deck = parse_level("[[platform]]\nposition = [0, 0, -2]\nsize = [3, 0.3, 10]\n"
                            "[[platform]]\nposition = [0, 0, -9]\nsize = [3, 0.3, 4]\n"
                            "[[platform]]\nposition = [20, 0, 0]\nsize = [3, 0.3, 8]\n"
                            "[[mover]]\nposition = [4, 0, 0]\nsize = [2.4, 0.3, 2.4]\ntravel = [10, 0, 0]\nperiod = 20\n"
                            "[[checkpoint]]\nposition = [0, 0, -9]\ndirection = \"forward\"\n"
                            "[start]\nposition = [0, 0, 0]\n[goal]\nposition = [20, 0, 2]\n",
                            "deck.toml");
    if (c.expect(deck, "a level with a deck to jump off parses")) {
        GeneratedCourse course;
        course.level = *deck;
        course.safe_route = {{.position = {0.0f, 0.0f, 0.0f}, .speed = 4.0f, .fastest = kPushTopSpeed}};
        course.platform_sections = {0, 0, 1};
        course.platform_legs = {0, 0, 1};
        const auto from_track = find_skip(course);
        course.safe_route.front().wait = Wait::Cross;
        course.safe_route.front().section = SectionKind::ShuttleHop;
        const auto from_deck = find_skip(course);
        c.check(from_track && !*from_track && from_deck && *from_deck && (*from_deck)->checkpoint,
                "a jump past a checkpoint off a moving deck is found");
    }

    const std::filesystem::path root =
        std::filesystem::temp_directory_path() /
        std::format("taw-generated-test-{}", std::chrono::steady_clock::now().time_since_epoch().count());
    std::error_code ignored;
    std::filesystem::create_directories(root, ignored);
    const std::filesystem::path foreign = root / "random-3-mine.toml";
    std::ofstream{foreign} << "# the user's\n";
    std::filesystem::path oldest;
    std::filesystem::path newest;
    bool written = true;
    for (std::uint32_t seed = 0; seed < kGeneratedCoursesKept + 2; ++seed) {
        auto file = write_generated_course(root, {.difficulty = 1, .seed = seed});
        written = written && file.has_value();
        if (!file) {
            break;
        }
        // An hour apart in order, whatever the filesystem's time resolution.
        std::filesystem::last_write_time(
            *file, std::filesystem::file_time_type::clock::now() - std::chrono::hours{100 - static_cast<int>(seed)}, ignored);
        oldest = seed == 0 ? *file : oldest;
        newest = *file;
    }
    std::size_t kept = 0;
    for (const auto& entry : std::filesystem::directory_iterator{root, ignored}) {
        kept += is_generated_file_name(kiln::to_utf8(entry.path().filename())) ? 1U : 0U;
    }
    c.check(written && kept == kGeneratedCoursesKept && !std::filesystem::exists(oldest) &&
                std::filesystem::exists(foreign) && load_level(newest).has_value(),
            "the newest generated courses are kept, older ones deleted, other files left alone");
    // Saving: a copy in a directory of its own, never written over.
    const auto kept_file = written ? keep_course(newest, root / "courses") : std::unexpected(std::string{});
    bool saved = kept_file && load_level(*kept_file).has_value();
    if (saved) {
        std::ofstream{*kept_file} << "# edited\n";
        const auto size = std::filesystem::file_size(*kept_file, ignored);
        saved = keep_course(newest, root / "courses").has_value() && std::filesystem::file_size(*kept_file, ignored) == size;
    }
    c.check(saved, "saving a course copies it, and never over one already there");
    std::filesystem::remove_all(root, ignored);
}

} // namespace

void generator_tests(Checker& c)
{
    test_course_generator(c);
    test_kickers_and_pegs(c);
}

} // namespace taw::tests
