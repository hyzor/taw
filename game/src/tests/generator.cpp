// Self tests: generated courses.

#include "tests/support.hpp"

#include "course_driver.hpp"
#include "course_files.hpp"
#include "course_generator.hpp"
#include "hash.hpp"
#include "level.hpp"
#include "marble.hpp"

#include <kiln/core/log.hpp>
#include <kiln/platform/platform.hpp>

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
#include <vector>

namespace taw::tests {
namespace {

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
    constexpr std::uint32_t kPinned = 0xeeff2065;
    c.check(digest == kPinned, std::format("the pinned recipe gives the pinned course (digest {:#010x})", digest));
    c.check(course_name(recipe) == "Random 3 · 48213" && recipe_text(recipe) == "3-48213" &&
                parse_recipe("3-48213").has_value() && !parse_recipe("6-1") && !parse_recipe("3-") && !parse_recipe("3-01"),
            "a generated course is named by its recipe");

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
}

} // namespace taw::tests
