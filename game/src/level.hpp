#pragma once

// Levels as data (PLAN Step 7, HANDBOOK G-008): a level is a TOML file of pieces (platforms, ramps, blocks, rails and
// the moving pieces) plus a start, checkpoints, a goal and a kill height, loaded at start-up so it can be edited without a rebuild.
// build_level() turns the description into one merged wooden mesh (one draw) and one collision shape per piece,
// generated from the same numbers so render and collision geometry agree (Step 8 makes them Jolt bodies). Edges are
// open: rolling off one is how the marble falls.
//
// Conventions: metres, Y up, -Z forward (away from the start camera); sizes are full extents.

#include "checkpoint.hpp"

#include <kiln/physics/physics.hpp>
#include <kiln/procgen/rounded_prism.hpp>
#include <kiln/render/mesh.hpp>

#include <glm/gtc/quaternion.hpp>
#include <glm/vec3.hpp>

#include <array>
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
// along Z turned by `yaw` radians about +Y (positive turns its -Z end towards -X, like the camera's yaw).
struct Rail {
    glm::vec3 position{0.0f};
    float length = 1.0f;
    float height = 0.15f;
    float width = 0.08f;
    float yaw = 0.0f;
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
struct Spinner {
    glm::vec3 position{0.0f};
    float length = 2.0f;  // from the axis to an arm's tip
    float width = 0.3f;
    float height = 0.6f;
    float speed = 60.0f;  // degrees per second, > 0
    bool clockwise = false; // seen from above; counterclockwise turns +X towards -Z
    float angle = 0.0f;   // degrees at run time 0, counterclockwise from above; 0 points the (first) arm along +X
    int arms = 1;         // 1, or 2 opposite
};

inline constexpr float kSpinnerClearance = 0.02f;

// A steel peg (PLAN Step 10.2d, GAME_DESIGN §6): a round post the marble rolls round or knocks off, the metal fitting
// among the wood. Steel on glass bounces livelier and grips less than wood (kSteelMaterial). `position` is the centre
// of its bottom face, on the surface it stands on.
struct Peg {
    glm::vec3 position{0.0f};
    float radius = 0.15f;
    float height = 0.6f;
};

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

struct Level {
    std::string name;
    glm::vec3 start{0.0f}; // on the surface: the marble's centre goes one radius above
    glm::vec3 goal{0.0f};  // centre of the goal pad, on the surface
    // Checkpoint lines (PLAN 10.8a), in course order, each across the platform it sits on. A fall respawns on the
    // last one reached.
    std::vector<Checkpoint> checkpoints;
    std::optional<float> kill_height; // below it the marble has fallen off; default: kKillDepth below the lowest piece
    float camera_yaw = 0.0f; // radians: the follow camera's fixed heading (0 = looking along -Z, positive turns left)
    std::vector<Platform> platforms;
    std::vector<Ramp> ramps;
    std::vector<Block> blocks;
    std::vector<Rail> rails;
    std::vector<Mover> movers;
    std::vector<Spinner> spinners;
    std::vector<Peg> pegs;
    std::vector<View> views; // benchmark views, in file order
};

// Parses a level from TOML text. `source` names the text in error messages ("file:line:column: ..."). Unknown keys,
// missing keys, wrong types and out-of-range values are errors, so a typo never silently does nothing.
[[nodiscard]] std::expected<Level, std::string> parse_level(std::string_view text, std::string_view source);

// Reads and parses a level file.
[[nodiscard]] std::expected<Level, std::string> load_level(const std::filesystem::path& path);

// Where level files are installed: "<base path>/levels" (copied there at build time).
[[nodiscard]] std::expected<std::filesystem::path, std::string> levels_directory();

// A static collision shape: a box, a ramp (procgen::ramp()'s shape, rising towards local -Z) or a cylinder along
// local Y, rounded by `convex_radius`, centred on `centre` and rotated by `rotation`. Its sharp extents are exactly its
// render piece's.
struct CollisionShape {
    enum class Kind : std::uint8_t { Box, Ramp, Cylinder };
    Kind kind = Kind::Box;
    glm::vec3 centre{0.0f};
    glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
    glm::vec3 half_extents{0.0f};      // Box
    kiln::procgen::RampDesc ramp{};    // Ramp (its radius is convex_radius)
    float radius = 0.0f;               // Cylinder
    float half_height = 0.0f;          // Cylinder
    float convex_radius = 0.0f;
    bool walnut = false; // a walnut piece (blocks, a spinner's hub): impacts knock in walnut, not as plain wood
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
// +Y, as metal.frag turns it) and its collision cylinder in level space.
struct PegGeometry {
    kiln::MeshData mesh;  // white: metal.frag gives the steel its color
    CollisionShape shape; // a cylinder
};

// A peg's geometry at its position (build_level() builds every peg with it).
[[nodiscard]] PegGeometry build_peg(const Peg& peg);

struct LevelGeometry {
    kiln::MeshData mesh;                   // every static piece, painted for wood.frag, in level space
    std::vector<MoverGeometry> movers;     // in Level::movers order
    std::vector<SpinnerGeometry> spinners; // in Level::spinners order
    std::vector<PegGeometry> pegs;         // in Level::pegs order
    std::vector<CollisionShape> shapes;    // one per platform, ramp, block and rail (the goal pad has none)
    std::vector<Bounds> piece_bounds;      // the rendered vertices' bounds of each shape's pieces, in `shapes` order
    Bounds bounds; // of the whole mesh, every mover's whole travel, every spinner's sweep and every peg
    float kill_height = 0.0f;              // resolved (the level's, or the default)
};

// How far below the level's lowest point the default kill height lies.
inline constexpr float kKillDepth = 5.0f;

// Generates the level's mesh and collision shapes. The level must come from parse_level() (validated values).
[[nodiscard]] LevelGeometry build_level(const Level& level);

// The goal's pad (PLAN 10.3a): a thin walnut disc on the surface (6 mm, no collision) with a black-and-white checkered
// flag on a steel pole in its middle, so it can be seen from afar. The pole is a steel peg (flag_pole()): it collides,
// knocks and reflects like one. A checkpoint (PLAN 10.8a) is a line instead, so the two read apart at a glance: a thin
// cherry band across its platform with a plain triangular pennant on a thin painted rod at each end, red until it is
// taken and green after, each pointing along the line to its middle. The rods have no collision (user decisions
// 2026-12-18, 2026-12-20): the marble rolls through them, so they are thin and matte (lit.frag, no metal), never
// mistaken for a steel peg, and cheap to draw. Pads,
// bands and flags are drawn on their own, not merged into the level mesh, so their look can change during a run.
inline constexpr float kPadRadius = 0.75f;
inline constexpr float kFlagPoleRadius = 0.035f;
inline constexpr float kFlagPoleHeight = kCheckpointHeight; // a hop over a checkpoint counts up to its poles' top
// A checkpoint band: this wide along the course, and kept this far inside the platform's edges (clear of their bevel).
inline constexpr float kCheckpointBandWidth = 0.15f;
inline constexpr float kCheckpointBandInset = 0.02f;
// A checkpoint's rods stand this far inside the platform's edges, this thin, painted this colour (linear albedo).
inline constexpr float kCheckpointPoleInset = 0.08f;
inline constexpr float kCheckpointPoleRadius = 0.012f;
inline constexpr glm::vec3 kCheckpointPoleColor{0.06f, 0.05f, 0.045f};

// The most [[checkpoint]]s a level may have.
inline constexpr std::size_t kMaxCheckpoints = 16;

// Whether a marble sphere of `radius` with its centre at `centre` intersects the goal pad's trigger cylinder whose
// surface centre is `pad`: the cylinder enclosing the pad's circle and the flag up to the pole's
// top (radius kPadRadius, height kFlagPoleHeight), so any part of the marble overlapping it counts, including
// touching the pole anywhere or passing through above the pad.
[[nodiscard]] bool on_pad(const glm::vec3& pad, const glm::vec3& centre, float radius) noexcept;

// The goal pad's walnut disc in its own space, painted for wood.frag: the origin is the centre of its bottom face.
[[nodiscard]] kiln::MeshData pad_mesh();

// A checkpoint's cherry band in its own space, painted for wood.frag: as thick as the goal pad, kCheckpointBandWidth
// along the course and the line's length less kCheckpointBandInset at each end, along `across`; the origin is the
// centre of its bottom face (place it at the checkpoint's position).
[[nodiscard]] kiln::MeshData checkpoint_band_mesh(const Checkpoint& checkpoint);

// Where a checkpoint's two rods stand, on the surface: on the line, kCheckpointPoleInset inside each end.
[[nodiscard]] std::array<glm::vec3, 2> checkpoint_poles(const Checkpoint& checkpoint) noexcept;

// A checkpoint rod in its own space, for lit.frag (white, tinted by the draw's color: kCheckpointPoleColor): radius
// kCheckpointPoleRadius, kFlagPoleHeight tall, the origin on its axis at the bottom.
[[nodiscard]] kiln::MeshData checkpoint_pole_mesh();

// The rest rotation (about +Y) of the pennant on the rod at `base`: its +X along the line, towards the middle.
[[nodiscard]] glm::quat checkpoint_flag_rotation(const Checkpoint& checkpoint, const glm::vec3& base) noexcept;

// The goal's steel pole, standing at `base` (on the surface, the pad's middle), as a peg. The game adds it to the
// level's pegs before building it, so it gets a peg's mesh, collision and sound.
[[nodiscard]] Peg flag_pole(const glm::vec3& base) noexcept;

// A flag's mesh in its own space: the origin on the pole's axis at the pole's top, the flag hanging from the top along
// +X in the XY plane, from the pole's surface. The goal's checkered flag (on kFlagPoleRadius) is turned by the camera's
// yaw about +Y, so it faces the camera, and is black and white in its vertex colors; a checkpoint's pennant (on
// kCheckpointPoleRadius) by checkpoint_flag_rotation(), white, tinted by the draw's color (kFlagRed, kFlagGreen). For
// lit.frag.
[[nodiscard]] kiln::MeshData checkered_flag_mesh();
[[nodiscard]] kiln::MeshData pennant_mesh();
inline constexpr glm::vec3 kFlagRed{0.55f, 0.03f, 0.02f};  // linear albedo: a checkpoint not yet taken
inline constexpr glm::vec3 kFlagGreen{0.04f, 0.42f, 0.07f}; // taken

// A slight wind (user request 2026-12-18): each flag swings about its pole, by this angle (radians) at `seconds` of
// game time, a slow swing plus a faster flutter so it doesn't look mechanical. `phase` (radians) differs per flag, so
// they don't move in step. At most kFlagSwayMax either way. A cloth ripple through the flag is PLAN Later.
[[nodiscard]] float flag_sway(double seconds, float phase) noexcept;
inline constexpr float kFlagSwayMax = 0.4f; // ≈ 23°: the two components' amplitudes together

// The finish cue: how brightly the goal pad glows green (wood.frag's emission, params.w). 0 until the run finishes; then a
// flash that settles within about a second to a steady glow. `seconds_since_finish`: none while not finished.
[[nodiscard]] float goal_glow(std::optional<double> seconds_since_finish) noexcept;
inline constexpr float kGoalGlowSteady = 1.0f;
inline constexpr float kGoalGlowFlash = 2.5f;    // added at the finish, decaying
inline constexpr double kGoalFlashSeconds = 0.25; // the flash's decay time constant

// Varnished wood (the marble's glass gives the bounce; Jolt combines restitutions by their maximum).
inline constexpr kiln::physics::BodyMaterial kWoodMaterial{.friction = 0.5f, .restitution = 0.3f};
// Polished steel (HANDBOOK G-029): hard against hard, so glass knocks off it far livelier than off wood (a real glass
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

// Adds the level's pegs to `world` as one static body of steel (kSteelMaterial; separate from the wood's, whose material
// differs). None if the level has no pegs.
[[nodiscard]] std::expected<std::optional<kiln::physics::BodyId>, std::string>
add_peg_body(kiln::physics::World& world, const LevelGeometry& geometry);

// Adds the level's collision shapes to `world` as one static body (HANDBOOK A-048), so the marble rolls across the
// seams between pieces without catching on them.
[[nodiscard]] std::expected<kiln::physics::BodyId, std::string> add_level_body(kiln::physics::World& world,
                                                                              const LevelGeometry& geometry);

} // namespace taw
