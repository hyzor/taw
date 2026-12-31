#pragma once

// The course generator (PLAN Step 15): a course built from a difficulty and a seed, as a Level like any level file's
// (HANDBOOK G-008). A pure function: the same recipe gives the same course on every machine. Sections (each one move from
// the hand-made courses) are laid one after another, turning between them, over and under each other; a fork's hole
// drops onto a shorter path below. The routes through it come along for the test driver (course_driver.hpp).

#include "level.hpp"

#include <glm/vec3.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace taw {

// Bump it when a change makes the same recipe give another course.
inline constexpr std::uint32_t kGeneratorVersion = 10;
// From this version on no fall or jump gets past a checkpoint, so all of them must be taken (HANDBOOK G-124).
inline constexpr std::uint32_t kCheckpointsKeptVersion = 3;

// From this version on a course of difficulty 3 has a theme.
inline constexpr std::uint32_t kThemesVersion = 6;
// And one of them may be Height.
inline constexpr std::uint32_t kHeightVersion = 7;
// From this one on courses of every difficulty are made of runs and have a theme, not only difficulty 3's.
inline constexpr std::uint32_t kRunsVersion = 8;

inline constexpr std::uint8_t kMaxCourseDifficulty = 5; // 1 to 5, as difficulty_name()

struct CourseRecipe {
    std::uint8_t difficulty = 2;
    std::uint32_t seed = 0;
};

enum class SectionKind : std::uint8_t {
    Start,
    Checkpoint,
    Ferry,   // rides sideways
    Lift,    // rides up
    Spinner,
    SpinnerRow, // one-armed ones, one after another
    Sliders,    // blocks that sweep across a lane
    Gates,      // walls that rise out of a lane and sink again
    Disks,      // turning ones, to roll over
    Labyrinth,  // a wide board with holes and pegs
    Loop,       // a vertical one, at speed
    Wires,      // steel rails that carry the marble down
    // Rolled and jumped at speed (PLAN 15.4c).
    LongDescent,
    Pipe,    // a halfpipe, with a stretch without a floor now and then
    Kicker,  // a short ramp up and a wide gap
    Hole,    // right across the track: jump it
    Hurdles, // low beams right across
    Pads,    // small platforms with gaps between
    Weave,  // stretches of track with pieces missing or pegs on them
    Hills,   // smooth ones
    Chute,  // a V of banked planks
    Curve,   // a few turns, one after another
    ShuttleHop,   // a deck sliding aside in a gap too wide to jump: onto it and off again
    SkippingRope, // low arms coming along a lane: hop them
    PlankRun,     // planks narrower than the marble, at speed
    NarrowS,
    Walls,        // tall, from one side and then the other
    PegField,     // rows of pegs, each with one way through
    RollingClimb, // crests, each higher than the last
    Spiral,       // up, over the way in
    BigDrop,      // off an edge onto a wide pad far below
    WideFork,     // a short hard lane, or the long way round
    Finish,
};

// What to wait for at a route point before going on; `piece` is the mover's or spinner's index in the level.
enum class Wait : std::uint8_t {
    None,
    Cross, // the shuttle stays under, or the spinner's arm clear of, the way to the next point
    Board, // the ride is at its start and stays a moment
    Leave, // the ride is at its end and stays a moment
};

// A point of the way through a course, on the surface, and the speed to pass it at.
struct RoutePoint {
    glm::vec3 position{0.0f};
    float speed = 0.0f; // m/s
    SectionKind section = SectionKind::Start;
    float fastest = 0.0f; // m/s, the most a marble can have here along the course: after a descent more than on the flat
    Wait wait = Wait::None;
    std::uint32_t piece = 0;
    std::uint32_t pieces = 1; // how many from that one on: a row of spinners, blocks or walls
    bool jump = false; // press the jump button there
    bool looped = false; // round the level's loop `piece` to get there
};

struct GeneratedCourse {
    Level level;
    std::vector<RoutePoint> safe_route; // from the start to past the finish line, the long way round at every fork
    std::vector<RoutePoint> bold_route; // the same, through every hole
    // The section each platform, ramp and halfpipe of the level belongs to, counted from the start; a checkpoint and the turns round
    // it belong to the section before it.
    std::vector<std::uint32_t> platform_sections;
    std::vector<std::uint32_t> ramp_sections;
    std::vector<std::uint32_t> pipe_sections;
    // How many checkpoints come before each (a checkpoint's own platform isn't behind it).
    std::vector<std::uint32_t> platform_legs;
    std::vector<std::uint32_t> ramp_legs;
    std::vector<std::uint32_t> pipe_legs;
    std::vector<std::uint32_t> bend_sections;
    std::vector<std::uint32_t> bend_legs;
    std::vector<std::uint32_t> hill_sections;
    std::vector<std::uint32_t> hill_legs;
    std::vector<std::uint32_t> twist_sections;
    std::vector<std::uint32_t> twist_legs;
    std::vector<std::uint32_t> board_sections;
    std::vector<std::uint32_t> board_legs;
    std::vector<std::uint32_t> wire_sections;
    std::vector<std::uint32_t> wire_legs;
    std::vector<SectionKind> sections;  // in order, without the start, checkpoints and finish
    float seconds = 0.0f;               // about how long the test driver takes the safe way
    std::uint32_t layouts = 1;          // how many were tried until one fitted
    std::uint32_t dropped = 0;          // sections left out to make it fit
};

[[nodiscard]] GeneratedCourse generate_course(const CourseRecipe& recipe);

// How many whole sections a fall may skip to land on section `section` of a course of `sections` (the finish is the
// last): a few, but none near the finish (HANDBOOK G-116).
[[nodiscard]] std::uint32_t most_skipped(std::uint32_t section, std::uint32_t sections) noexcept;

// "<difficulty>-<seed>", as `--generate` takes it, and back.
[[nodiscard]] std::string recipe_text(const CourseRecipe& recipe);
[[nodiscard]] std::optional<CourseRecipe> parse_recipe(std::string_view text);
[[nodiscard]] std::string_view section_name(SectionKind section) noexcept;

// What most runs of a course are about (PLAN 15.4d).
enum class CourseTheme : std::uint8_t { Speed, Jumps, Timing, Precision, Height };
// As generator `version` draws it; none for a difficulty that had no runs then.
[[nodiscard]] std::optional<CourseTheme> course_theme(const CourseRecipe& recipe, std::uint32_t version = kGeneratorVersion);
[[nodiscard]] std::string_view theme_name(CourseTheme theme) noexcept;

// The course's name in the game, as generator `version` makes it: "Random 3 · Speed · 48213", or "Random 4 · 48213" without
// a theme (older versions).
[[nodiscard]] std::string course_name(const CourseRecipe& recipe, std::uint32_t version = kGeneratorVersion);

} // namespace taw
