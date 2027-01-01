#pragma once

// Levels as data (PLAN Step 7, HANDBOOK G-008): a level is a TOML file of pieces (platforms, ramps, blocks, rails and
// the moving pieces) plus a start, checkpoint lines, a finish line and a kill height, loaded at start-up so it can be edited without a rebuild.
// build_level() turns the description into one merged wooden mesh (one draw) and one collision shape per piece,
// generated from the same numbers so render and collision geometry agree (Step 8 makes them Jolt bodies). Edges are
// open: rolling off one is how the marble falls.
//
// Conventions: metres, Y up, -Z forward (away from the start camera); sizes are full extents.

#include "medals.hpp"

#include "course_line.hpp"
#include "marble.hpp"
#include "wire_rail.hpp"

#include <kiln/physics/physics.hpp>
#include <kiln/procgen/rounded_prism.hpp>
#include <kiln/render/mesh.hpp>

#include <glm/gtc/quaternion.hpp>
#include <glm/vec3.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace taw {

// The way a ramp rises, along a level axis.
enum class Direction : std::uint8_t { Forward, Back, Left, Right }; // -Z, +Z, -X, +X

// A slab of maple planks. `position` is the centre of its top face. A banked platform (PLAN Step 10.2e) is tilted by
// `bank` radians about its longer horizontal axis, through `position`, so its centre line keeps its height: positive
// raises its +X side (a platform along Z) or its +Z side (along X). Its low edge lies `size across / 2 × |sin(bank)|`
// below `position`; place it that much above a surface it should join flush.
struct Platform {
    glm::vec3 position{0.0f};
    glm::vec3 size{1.0f};
    float bank = 0.0f;
};

// A walnut rail (PLAN Step 10.2e, GAME_DESIGN §6): a low lip along a track's edge that catches a slow marble, while a
// fast one can hop it. `position` is the centre of its bottom face, on the surface it stands on; it runs `length`
// along Z turned by `yaw` radians about +Y (positive turns its -Z end towards -X, like the camera's yaw). On a slope its
// -Z end is `rise` higher than the other, both ends still upright: rails that share an end make one fence.
struct Rail {
    glm::vec3 position{0.0f};
    float length = 1.0f;
    float height = 0.15f;
    float width = 0.08f;
    float yaw = 0.0f;
    float rise = 0.0f;
};

// A maple ramp. `position` is the centre of its low edge, on the surface it starts from; it rises by `rise` over
// `length` towards `direction`. `thickness` is the lip under its low edge (matching the platform it joins makes the
// joint flush underneath too).
struct Ramp {
    glm::vec3 position{0.0f};
    float width = 1.0f;
    float length = 1.0f;
    float rise = 0.5f;
    float thickness = 0.3f;
    Direction direction = Direction::Forward;
};

// A halfpipe (PLAN 17.4): maple planks laid round the inside of a pipe that runs `length` (level metres) towards
// `direction` while falling by `drop`. `position` is the bottom of the pipe at its upper end, on the surface. The
// planks span the angles `from`..`to` (radians round the pipe from its bottom, positive to the right looking along it):
// a stretch with walls but no floor is two of them.
struct Halfpipe {
    glm::vec3 position{0.0f};
    float radius = 3.0f;
    float length = 1.0f;
    float drop = 0.0f;
    float from = -1.396263f; // -80 and 80 degrees
    float to = 1.396263f;
    Direction direction = Direction::Forward;
};

// A round hole through a track, big enough to fall through: `ahead` metres from the track's near edge, along its middle, and
// `side` right of it. Holes keep 2 kHoleRim from the track's edges and from each other, seen as squares along the track.
struct Hole {
    float ahead = 0.0f;
    float side = 0.0f;
    float radius = 0.7f; // more than the marble's
};
inline constexpr float kHoleRim = 0.08f; // m
inline constexpr float kHoleBevel = 0.02f;

// A curve of maple boards laid across it, each a wedge (PLAN 15.4c). `position` is the middle of its near edge, on the
// surface; it sets off along -Z turned by `yaw` degrees about +Y (positive towards -X, like a rail's) and turns by `angle`
// degrees, positive to the right, `radius` from the middle of the track to the point it turns about. Two make an S.
// It falls evenly by `drop` on the way. With `bank` its outside is raised and its inside lowered by that many degrees, about
// the middle of the track: not at its ends, which join level track, but easing in over the first few metres and out again.
// Walnut rails `rail_height` tall may stand along its edges, each one board bent round the curve, in line with straight ones
// kRailInside from the edge.
enum class RailSides : std::uint8_t { None, Left, Right, Both };
// m, from the track's edge to a rail's middle: flush with it, their sides would flicker
inline constexpr float kRailInside = 0.08f;
inline constexpr float kBendRailWidth = 0.12f;
struct Bend {
    glm::vec3 position{0.0f};
    float radius = 6.0f;
    float angle = 90.0f;
    float width = 3.0f;
    float yaw = 0.0f;
    float drop = 0.0f;
    float bank = 0.0f;
    RailSides rails = RailSides::None;
    float rail_height = 0.7f;
    std::vector<Hole> holes;
};

// Where a bend's track is after `angle` degrees of its turn, `side` metres right of its middle, and its heading there (a
// yaw in degrees). Beyond its ends too.
struct BendPlace {
    glm::vec3 position{0.0f};
    float yaw = 0.0f;
};
[[nodiscard]] BendPlace bend_place(const Bend& bend, float angle, float side = 0.0f) noexcept;
// The other way round: the place on a bend's track nearest to `point`, seen from above.
[[nodiscard]] glm::vec3 nearest_on_bend(const Bend& bend, const glm::vec3& point) noexcept;

// A smooth hill of maple boards laid across it (PLAN 15.4c): up by `rise` and down again over `length` towards `direction`,
// level at both ends. `position` is the middle of its near edge, on the surface.
struct Hill {
    glm::vec3 position{0.0f};
    float width = 3.0f;
    float length = 8.0f;
    float rise = 1.0f;
    Direction direction = Direction::Forward;
};

// A hill's height over its ends, `along` metres from its near one.
[[nodiscard]] float hill_height(const Hill& hill, float along) noexcept;

// Straight track of boards laid across it that rolls to one side, back to level and to the other, like a stretched
// corkscrew: `rolls` times in all, up to `bank` degrees (positive raises its right side first), about the middle of the
// track. It falls evenly by `drop` over `length` towards `direction` and is level across at both ends. `position` is
// the middle of its near edge, on the surface.
struct Twist {
    glm::vec3 position{0.0f};
    float width = 3.0f;
    float length = 8.0f;
    float drop = 0.0f;
    float bank = 20.0f;
    int rolls = 2;
    Direction direction = Direction::Forward;
    std::vector<Hole> holes;
};

// A place on a twist, `along` metres from its near edge and `side` metres right of its middle, and the one nearest to
// `point`, seen from above.
[[nodiscard]] glm::vec3 twist_place(const Twist& twist, float along, float side = 0.0f) noexcept;
[[nodiscard]] glm::vec3 nearest_on_twist(const Twist& twist, const glm::vec3& point) noexcept;

// One flat or falling board of planks with holes to steer round. `position` is the middle of its near edge, on the
// surface; it falls evenly by `drop` over `length` towards `direction`.
struct Board {
    glm::vec3 position{0.0f};
    float width = 4.0f;
    float length = 8.0f;
    float drop = 0.0f;
    Direction direction = Direction::Forward;
    std::vector<Hole> holes;
};
// The place on its surface nearest to `point`, seen from above, over a hole too.
[[nodiscard]] glm::vec3 nearest_on_board(const Board& board, const glm::vec3& point) noexcept;

// A vertical loop of maple boards laid across it, to roll round on the inside: `position` is the middle of its lowest
// place, on the surface, where the marble comes in towards `direction`; it leaves there too, `shift` metres further
// right (or, negative, left), more than the loop is wide.
struct Loop {
    glm::vec3 position{0.0f};
    float radius = 2.5f;
    float width = 2.4f;
    float shift = 2.8f;
    Direction direction = Direction::Forward;
};
// A place on a loop's track, `turned` degrees round it (0 to 360) and `side` metres right of its middle.
[[nodiscard]] glm::vec3 loop_place(const Loop& loop, float turned, float side = 0.0f) noexcept;
// There, straight out of its boards, and along them to the right. They lean a little, to where it moves over.
[[nodiscard]] glm::vec3 loop_up(const Loop& loop, float turned) noexcept;
[[nodiscard]] glm::vec3 loop_right(const Loop& loop, float turned) noexcept;

inline constexpr float kCurvedThickness = 0.3f; // the boards of a bend, a hill and a twist

// A walnut box: an obstacle. `position` is the centre of its bottom face.
struct Block {
    glm::vec3 position{0.0f};
    glm::vec3 size{1.0f};
};

// A moving platform (PLAN Step 10.2b, GAME_DESIGN §6): a slab of cherry planks that travels from `position` to
// `position + travel` and back, pausing `dwell` seconds at each end, the travel in between eased (smoothstep) so
// boarding and arriving are gentle. A shuttle travels horizontally, a lift vertically; any direction works.
// `position` is the centre of its top face at the start. Its motion is a function of run time (mover_offset()).
struct Mover {
    glm::vec3 position{0.0f};
    glm::vec3 size{1.0f};
    glm::vec3 travel{0.0f};
    float period = 4.0f; // seconds for the whole cycle, there and back
    float dwell = 0.5f;  // seconds at each end, < period / 2
    float phase = 0.0f;  // seconds the cycle is advanced by, so movers can alternate
};

// Where a mover is at `seconds` of run time, relative to its start position: travel × progress. Deterministic: a pure
// function of the time, so runs replay identically and don't depend on the frame rate.
[[nodiscard]] glm::vec3 mover_offset(const Mover& mover, double seconds) noexcept;

// At least this tall a mover stands in the way; a lower one is a deck to ride.
inline constexpr float kBlockHeight = 0.6f; // m
// Whether it is a gate, a block that comes up through the track and goes down again: of enamelled steel, not cherry.
[[nodiscard]] inline bool is_gate(const Mover& mover) noexcept
{
    return mover.size.y >= kBlockHeight && std::abs(mover.travel.y) > std::max(std::abs(mover.travel.x), std::abs(mover.travel.z));
}

// The mover's peak speed and acceleration (smoothstep: 1.5 and 6 × travel / time per leg, and per leg squared).
struct MoverPeaks {
    float speed = 0.0f;
    float acceleration = 0.0f;
};
[[nodiscard]] MoverPeaks mover_peaks(const Mover& mover) noexcept;

// A spinner (PLAN Step 10.2c, GAME_DESIGN §6): a cherry arm turning at a constant speed about a vertical axis through
// `position` (the pivot, on the surface it turns over), sweeping off what lies in its path; the gap between passes is
// the timing window. One arm, or two opposite ones, reach `length` from the axis; the arm clears the surface by
// kSpinnerClearance and stands `height` tall, above the marble's centre so it sweeps the marble instead of riding
// under or over it. A walnut hub marks the axis. Its motion is a function of run time (spinner_rotation()).
// Without arms it is a turning disk to roll over instead, `length` its radius, its top flush with the surface.
struct Spinner {
    glm::vec3 position{0.0f};
    float length = 2.0f;  // from the axis to an arm's tip
    float width = 0.3f;
    float height = 0.6f;
    float speed = 60.0f;  // degrees per second, > 0
    bool clockwise = false; // seen from above; counterclockwise turns +X towards -Z
    float angle = 0.0f;   // degrees at run time 0, counterclockwise from above; 0 points the (first) arm along +X
    int arms = 1;         // 1, or 2 opposite, or 0: a disk
};

inline constexpr float kSpinnerClearance = 0.02f;
inline constexpr float kDiskThickness = 0.3f;

// A steel peg (PLAN Step 10.2d, GAME_DESIGN §6): a round post the marble rolls round or knocks off, the metal fitting
// among the wood. Steel on glass bounces livelier and grips less than wood (kSteelMaterial). `position` is the centre
// of its bottom face, on the surface it stands on. One that stands on a disk turns with it, and is there at run time 0.
struct Peg {
    glm::vec3 position{0.0f};
    float radius = 0.15f;
    float height = 0.6f;
};

// A brass bumper (PLAN Step 21): a thick, low post that throws the marble straight away from itself (bumper.hpp). `position` is
// the centre of its bottom face, as a peg's.
struct Bumper {
    glm::vec3 position{0.0f};
    float radius = 0.45f;
    float kick = 6.0f; // m/s, the speed it throws the marble away at
};
inline constexpr float kBumperHeight = 0.85f; // the marble's middle, 0.5 m up, always meets its upright side

// Something to take on the way (`[[pickup]]`, PLAN Step 19): a golden star, floating with its middle at `position` (pickup.hpp).
struct Pickup {
    glm::vec3 position{0.0f};
};
inline constexpr std::size_t kMaxPickups = 32;

// The rounding of a peg's rims (mesh and collision alike).
inline constexpr float kPegRimRadius = 0.02f;

// The spinner's rotation about +Y at `seconds` of run time. Deterministic, like mover_offset().
[[nodiscard]] glm::quat spinner_rotation(const Spinner& spinner, double seconds) noexcept;

// How fast the spinner's tip moves (m/s), and how long a point under an arm waits between passes (s).
struct SpinnerPeaks {
    float tip_speed = 0.0f;
    float pass_interval = 0.0f;
};
[[nodiscard]] SpinnerPeaks spinner_peaks(const Spinner& spinner) noexcept;

// A fixed view for benchmark runs (PLAN 10.2i, `taw --benchmark`): where the camera stands, the point it looks at, and
// where the marble rests while the view is shown (on the surface, like the start). Ignored in normal play.
struct View {
    std::string name;
    glm::vec3 camera{0.0f};
    glm::vec3 target{0.0f, 0.0f, -1.0f}; // never equal to `camera` (parse_level() checks)
    glm::vec3 marble{0.0f};
};

// Whether a camera at `camera` can be shown looking at `target` (a [[view]], or `taw --screenshot`): the points
// differ (by at most 1e6 m), and the direction is at most the fly camera's pitch limit (1.5 rad) up or down. The
// error names the problem, as "'target' must differ from its 'camera'" or "direction may be at most 85.9 degrees up
// or down".
[[nodiscard]] std::expected<void, std::string> check_view_direction(glm::vec3 camera, glm::vec3 target);

// A control the tutorial teaches (PLAN 17.4): the HUD names its keys within `radius` of `position`, the nearest prompt's
// only.
struct Prompt {
    enum class Lesson : std::uint8_t { Roll, Camera, Jump }; // `teaches` = "roll", "camera" or "jump"
    Lesson teaches = Lesson::Roll;
    glm::vec3 position{0.0f};
    float radius = 5.0f;
};

// How fast a course's track falls away behind the marble. It never waits, and the further ahead the marble gets the faster it
// comes, so being quick doesn't end the chase.
struct CollapseTuning {
    float pace = 1.0f;       // times as fast as the ways' own seconds
    float head_start = 1.0f; // s it waits when the marble sets off from the start or a checkpoint
    float lead = 1.5f;       // of the ways' seconds: this far ahead the marble may get before the track comes faster
    float catch_up = 0.8f;   // added to the pace for every second further ahead
    friend constexpr bool operator==(const CollapseTuning&, const CollapseTuning&) = default;
};
struct TimedPlace {
    glm::vec3 position{0.0f}; // on the surface
    float seconds = 0.0f;     // from the start
};
// Track that falls away behind the marble (`[collapse]`, PLAN 15.4e3): what stands nearest to a place of `ways` goes when the
// clock gets there (collapse.hpp). A course that forks has a way for each lane.
struct Collapse {
    CollapseTuning tuning;
    std::vector<std::vector<TimedPlace>> ways; // at least one, of at least two places each
};

struct Level {
    std::string name;
    // The layout's revision (`revision`, PLAN 10.9): a course bumps it when a redesign makes old times incomparable,
    // and its saved best and ghost from another revision are dropped. Positive; 1 when the file doesn't say.
    std::uint32_t revision = 1;
    // The user's rating after playtests (`difficulty`, PLAN 10.10): 1 very easy to 5 insane; none when not rated yet.
    std::optional<std::uint8_t> difficulty;
    std::optional<MedalTimes> medals; // `[medals]` (PLAN 10.5); none: the level has no medals
    // How the marble handles here (`[marble]`: `push`, `top_speed`, `assist`, `cornering`): the constants when the file
    // doesn't say, as in every hand-made course. The hardest random courses have a faster one (PLAN 15.4e1).
    MarbleTuning marble;
    std::optional<Collapse> collapse; // none: the track stays
    bool short_planks = false; // not in the file: track with holes is laid of short planks that can fall one by one
    glm::vec3 start{0.0f}; // on the surface: the marble's centre goes one radius above
    std::vector<Prompt> prompts; // `[[prompt]]`; a level with any is a tutorial: no clock, best or ghost
    CourseLine goal;       // the finish line (PLAN 10.8a), across the platform it sits on
    // The checkpoint lines (PLAN 10.8a), in course order, each across the platform it sits on. A fall respawns on the
    // last one reached.
    std::vector<CourseLine> checkpoints;
    std::optional<float> kill_height; // below it the marble has fallen off; default: kKillDepth below the lowest piece
    float camera_yaw = 0.0f; // radians: the heading the follow camera starts at (0 = looking along -Z, positive turns left)
    std::vector<Platform> platforms;
    std::vector<Ramp> ramps;
    std::vector<Halfpipe> halfpipes;
    std::vector<Bend> bends;
    std::vector<Hill> hills;
    std::vector<Twist> twists;
    std::vector<Board> boards;
    std::vector<Loop> loops;
    std::vector<WireRail> wires;
    std::vector<Block> blocks;
    std::vector<Rail> rails;
    std::vector<Mover> movers;
    std::vector<Spinner> spinners;
    std::vector<Peg> pegs;
    std::vector<Bumper> bumpers;
    std::vector<Pickup> pickups;
    std::vector<View> views; // benchmark views, in file order
};

// Parses a level from TOML text. `source` names the text in error messages ("file:line:column: ..."). Unknown keys,
// missing keys, wrong types and out-of-range values are errors, so a typo never silently does nothing.
[[nodiscard]] std::expected<Level, std::string> parse_level(std::string_view text, std::string_view source);

// The level as TOML text parse_level() reads back as the same level (a line's direction comes back as its axis), with
// `comment`'s lines at its top: generated courses are written as ordinary level files (PLAN Step 15).
[[nodiscard]] std::string serialize_level(const Level& level, std::string_view comment);

// A `difficulty` rating's name: "very easy", "easy", "intermediate", "expert" or "insane"; empty outside 1..5.
[[nodiscard]] std::string_view difficulty_name(std::uint8_t difficulty) noexcept;

// Most planks and blocks in a level, everything else counted as as many as its mesh is worth, so that they fit the
// renderer's mesh pool (kMeshPool) next to the marble (61 Ki indices) and the flags. Level 1 has 45.
// This many where the track falls away, and in generated courses, which can all be played so:
inline constexpr std::int64_t kMaxLevelPieces = 1400;
// Cut up to fall away (cut_for_collapse()) such a level has more. The pool has room for this many, and so may any other have.
inline constexpr std::int64_t kMaxCutPieces = 2900;
inline constexpr kiln::MeshPoolDesc kMeshPool{.max_vertices = 512 * 1024, .max_indices = 2 * 1024 * 1024}; // 26 MiB
// No level's meshes have more than this for each of its pieces: a plank has 112 and 612.
inline constexpr std::int64_t kPieceVertices = 170;
inline constexpr std::int64_t kPieceIndices = 660;
[[nodiscard]] std::int64_t level_pieces(const Level& level);

// Reads and parses a level file.
[[nodiscard]] std::expected<Level, std::string> load_level(const std::filesystem::path& path);

// Where level files are installed: "<base path>/levels" (copied there at build time).
[[nodiscard]] std::expected<std::filesystem::path, std::string> levels_directory();

// A static collision shape: a box, a ramp (procgen::ramp()'s shape, rising towards local -Z), a cylinder along
// local Y or the hull of eight corners (a bend's, hill's or twist's board or a strip of one, a sloping rail), rounded
// by `convex_radius`, centred on `centre` and rotated by `rotation`. Its sharp extents are exactly its render piece's.
struct CollisionShape {
    enum class Kind : std::uint8_t { Box, Ramp, Cylinder, Hull };
    Kind kind = Kind::Box;
    glm::vec3 centre{0.0f};
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    glm::vec3 half_extents{0.0f};      // Box; a sloping rail's too, where its box would be along the slope
    kiln::procgen::RampDesc ramp{};    // Ramp (its radius is convex_radius)
    float radius = 0.0f;               // Cylinder
    float half_height = 0.0f;          // Cylinder
    float convex_radius = 0.0f;
    bool walnut = false; // a walnut piece (blocks, a spinner's hub): impacts knock in walnut, not as plain wood
    std::array<glm::vec3, 8> corners{}; // a hull's, from its centre
};

struct Bounds {
    glm::vec3 min{0.0f};
    glm::vec3 max{0.0f};
};

// Bounds containing nothing: growing them by a point (glm::min / glm::max) gives that point.
inline constexpr Bounds kEmptyBounds{.min = glm::vec3{std::numeric_limits<float>::max()},
                                     .max = glm::vec3{std::numeric_limits<float>::lowest()}};

// A mover's render and collision geometry in its own space: the origin is the centre of its top face (Mover::position).
struct MoverGeometry {
    kiln::MeshData mesh;   // painted for wood.frag (cherry)
    CollisionShape shape;  // a box
};

// A spinner's render and collision geometry in its own space: the origin is its pivot (Spinner::position), the
// (first) arm along +X.
struct SpinnerGeometry {
    kiln::MeshData mesh;                  // painted for wood.frag (cherry arm, walnut hub)
    std::vector<CollisionShape> shapes;   // boxes: the arm and the hub
};

// A peg's render geometry in its own space (the origin is the centre of its bottom face, Peg::position; the axis along
// +Y, as brushed_steel.frag turns it) and its collision cylinder in level space.
struct PegGeometry {
    kiln::MeshData mesh;  // white: the draw gives the steel its color
    CollisionShape shape; // a cylinder
    std::optional<std::size_t> disk; // the disk it stands on, in Level::spinners
};

// A peg's geometry at its position (build_level() builds every peg with it).
[[nodiscard]] PegGeometry build_peg(const Peg& peg);

// A bumper's parts, each in its own space with the origin at Bumper::position, and its collision cylinder in level space: a pop
// bumper as in a pinball machine, a lamp in a brass bezel over a brass ring, on a black post and foot. The ring is as
// wide as the cylinder and as high as the marble's middle, so it is what the marble meets.
struct BumperGeometry {
    kiln::MeshData black; // the foot and the post. All white: the draws give the colors
    kiln::MeshData brass; // the foot's edge, the collars, the rods and the bezel
    kiln::MeshData ring;  // brass too: what kicks
    kiln::MeshData lamp;  // for lamp.frag
    CollisionShape shape;
};
[[nodiscard]] BumperGeometry build_bumper(const Bumper& bumper);

// Pieces of the level that belong together, one platform or board: a run of its shapes, and the triangles that show them.
struct PieceGroup {
    std::uint32_t first_index = 0;
    std::uint32_t index_count = 0;
    std::uint32_t first_shape = 0;
    std::uint32_t shape_count = 0;
    bool long_way = false; // a rail or a fence: many short shapes along it, so it can be broken up between them
    std::vector<std::uint32_t> planks; // where each of its planks starts in the indices, if they fall one by one
};

struct LevelGeometry {
    kiln::MeshData mesh;                   // every static piece, painted for wood.frag, in level space
    std::vector<MoverGeometry> movers;     // in Level::movers order
    std::vector<SpinnerGeometry> spinners; // in Level::spinners order
    std::vector<PegGeometry> pegs;         // in Level::pegs order
    std::vector<BumperGeometry> bumpers;   // in Level::bumpers order
    std::vector<kiln::MeshData> wires;     // in Level::wires order, in level space: the draw gives the steel its color
    // one per platform, ramp, block, rail and halfpipe plank row; a twisted board has a few
    std::vector<CollisionShape> shapes;
    std::vector<Bounds> piece_bounds;      // the rendered vertices' bounds of each shape's pieces, in `shapes` order
    std::vector<PieceGroup> groups;        // of `mesh` and `shapes`, in order
    Bounds bounds; // of the whole mesh, every mover's whole travel, every spinner's sweep and every peg
    float kill_height = 0.0f;              // resolved (the level's, or the default)
};

// How far below the level's lowest point the default kill height lies.
inline constexpr float kKillDepth = 5.0f;

// Generates the level's mesh and collision shapes. The level must come from parse_level() (validated values).
[[nodiscard]] LevelGeometry build_level(const Level& level);

// The finish and the checkpoints are lines (PLAN 10.8a, user decisions 2026-12-20): a thin band across the platform
// (6 mm, no collision; checkered for the finish, a thin plain line for a checkpoint) with a flag on a thin wooden pole
// at each end, pointing along the line to its middle, so they can be seen from afar. The flags look like the HUD's
// icons (PLAN 11.4): the finish's checkered, a checkpoint's a triangular pennant, red until it is taken and green
// after. The poles have no collision (user decisions 2026-12-18, 2026-12-20): the marble rolls through them, so they
// are thin and of wood, never mistaken for a steel peg. Bands and flags are drawn on their own, not merged into the
// level mesh, so their look can change during a run.
inline constexpr float kFlagPoleHeight = kLineHeight; // a hop over a line counts up to its rods' top
// The bands are kept this far inside the platform's edges (clear of their bevel). The finish's is this many rows of
// squares this big; a checkpoint's one plain line this wide along the course (user direction 2026-12-22).
inline constexpr float kLineBandInset = 0.02f;
inline constexpr float kFinishSquare = 0.1f;
inline constexpr int kFinishRows = 3;
inline constexpr float kCheckpointBandWidth = 0.05f;
// The poles stand this far inside the platform's edges, this thin, under a small matte grey cap (linear albedo).
inline constexpr float kLinePoleInset = 0.08f;
inline constexpr float kLinePoleRadius = 0.02f;
inline constexpr float kLineCapRadius = 0.027f;
inline constexpr float kLineCapHeight = 0.05f;
inline constexpr glm::vec3 kLineCapColor{0.38f, 0.38f, 0.39f};

// The most [[checkpoint]]s a level may have.
inline constexpr std::size_t kMaxCheckpoints = 16;

// The paint is filtered in the shader (line.frag), which needs room to blend over: the band's mesh is up to this much wider
// on each side than its paint, as far as the platform goes. Enough for pixels that cover 2 m of the floor.
inline constexpr float kLineBlendRoom = 1.0f;

// A line's band in its own space, for line.frag: 6 mm thick, the line's length less kLineBandInset at each end along
// `across`; the origin is the centre of its bottom face (place it at the line's position). uv: metres along the line from
// the band's start, and across it from its middle.
[[nodiscard]] kiln::MeshData line_band_mesh(const CourseLine& line, bool finish);

// MeshRenderer::params of a band's draw for line.frag: the finish is checkered like its flags, in whole squares, all
// alike; a checkpoint's line is plain, tinted like its pennants.
[[nodiscard]] glm::vec4 line_band_params(const CourseLine& line, bool finish) noexcept;

// Where a line's two poles stand, on the surface: on the line, kLinePoleInset inside each end.
[[nodiscard]] std::array<glm::vec3, 2> line_poles(const CourseLine& line) noexcept;

// A pole in its own space, painted for wood.frag, and its cap, for lit.frag (white, tinted by the draw's color:
// kLineCapColor). Together kFlagPoleHeight tall, the origin of both on the pole's axis at its foot.
[[nodiscard]] kiln::MeshData line_pole_mesh();
[[nodiscard]] kiln::MeshData line_pole_cap_mesh();

// The rest rotation (about +Y) of the flag on the pole at `base`: its +X along the line, towards the middle.
[[nodiscard]] glm::quat line_flag_rotation(const CourseLine& line, const glm::vec3& base) noexcept;

// A flag's mesh in its own space: the origin on the pole's axis at its top, the flag hanging from kFlagDrop below it along
// +X in the XY plane, from the pole's surface (kLinePoleRadius); turn it by line_flag_rotation() and let it ripple
// (kFlagRipple). One layer of cloth with a front and a back. The finish's checkered flag (5 x 4 squares) has its
// colors in its vertices; a checkpoint's pennant is white with darker hems, tinted by the draw's color (kFlagRed,
// kFlagGreen). For lit.frag.
inline constexpr float kFlagDrop = 0.07f;
inline constexpr glm::vec2 kCheckeredFlagSize{0.70f, 0.52f};
inline constexpr glm::vec2 kPennantSize{0.64f, 0.50f};
[[nodiscard]] kiln::MeshData checkered_flag_mesh();
[[nodiscard]] kiln::MeshData pennant_mesh();
inline constexpr glm::vec3 kFlagRed{0.55f, 0.03f, 0.02f};  // linear albedo: a checkpoint not yet taken
inline constexpr glm::vec3 kFlagGreen{0.04f, 0.42f, 0.07f}; // taken

// A slight wind (user request 2026-12-18): each flag swings about its pole, by this angle (radians) at `seconds` of
// game time, a slow swing plus a faster flutter so it doesn't look mechanical. `phase` (radians) differs per flag, so
// they don't move in step. At most kFlagSwayMax either way.
[[nodiscard]] float flag_sway(double seconds, float phase) noexcept;
// And its cloth ripples (user request 2026-12-22; MeshRenderer::ripple): waves run from the pole to the free end, this
// strong (metres of bend per metre from the pole), this many a second. The clock is FrameData::time.y at `seconds` of
// game time, in radians.
inline constexpr float kFlagRipple = 0.09f;
inline constexpr double kFlagRippleRate = 1.1;
[[nodiscard]] float flag_ripple_clock(double seconds) noexcept;
inline constexpr float kFlagSwayMax = 0.4f; // ≈ 23°: the two components' amplitudes together

// Varnished wood (the marble's glass gives the bounce; Jolt combines restitutions by their maximum).
inline constexpr kiln::physics::BodyMaterial kWoodMaterial{.friction = 0.5f, .restitution = 0.3f};
// Steel (HANDBOOK G-029): hard against hard, so glass knocks off it far livelier than off wood (a real glass
// marble on steel keeps most of its speed; 0.7 is a first guess for the playtest, livelier than the glass's 0.3), and
// smoother (Jolt's combined friction: sqrt(0.5 × 0.3) ≈ 0.39 against wood's 0.5), so a glancing marble slides round
// the peg more than it grips.
inline constexpr kiln::physics::BodyMaterial kSteelMaterial{.friction = 0.3f, .restitution = 0.7f};

// Adds a mover's kinematic body to `world`, at its position at run time 0.
[[nodiscard]] std::expected<kiln::physics::BodyId, std::string> add_mover_body(kiln::physics::World& world,
                                                                              const Mover& mover,
                                                                              const MoverGeometry& geometry);

// Adds a spinner's kinematic body to `world`, at its rotation at run time 0.
[[nodiscard]] std::expected<kiln::physics::BodyId, std::string> add_spinner_body(kiln::physics::World& world,
                                                                                const Spinner& spinner,
                                                                                const SpinnerGeometry& geometry);

// A place on a disk, as its body has it: seen from the disk's pivot, before it has turned at all.
[[nodiscard]] glm::vec3 place_on_disk(const Spinner& disk, const glm::vec3& position) noexcept;

// Adds the pegs on the disk Level::spinners[index] as one kinematic body of steel, to be moved exactly as the disk's own.
// None if it has none.
[[nodiscard]] std::expected<std::optional<kiln::physics::BodyId>, std::string>
add_disk_peg_body(kiln::physics::World& world, const Spinner& disk, std::size_t index, const LevelGeometry& geometry);

// Adds the level's pegs, but for those on disks, to `world` as one static body of steel (kSteelMaterial; separate from the
// wood's, whose material differs). None if there are none.
[[nodiscard]] std::expected<std::optional<kiln::physics::BodyId>, std::string>
add_peg_body(kiln::physics::World& world, const LevelGeometry& geometry);

// Adds the level's bumpers as one static body, as lively as steel; the kick is kick_off_bumpers()'s. None if there are none.
[[nodiscard]] std::expected<std::optional<kiln::physics::BodyId>, std::string>
add_bumper_body(kiln::physics::World& world, const LevelGeometry& geometry);

// Adds the level's collision shapes to `world` as one static body (HANDBOOK A-048), so the marble rolls across the
// seams between pieces without catching on them.
[[nodiscard]] std::expected<kiln::physics::BodyId, std::string> add_level_body(kiln::physics::World& world,
                                                                              const LevelGeometry& geometry);

} // namespace taw
