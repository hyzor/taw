#pragma once

// Taw's game state and per-tick logic. Driven by kiln::run_game_loop().

#include "benchmark.hpp"
#include "camera_turn.hpp"
#include "collapse.hpp"
#include "course_generator.hpp"
#include "courses.hpp"
#include "debug_panel.hpp"
#include "ghost.hpp"
#include "hud.hpp"
#include "level.hpp"
#include "menu.hpp"
#include "pickup.hpp"
#include "probe_anchor.hpp"
#include "progress.hpp"
#include "settings.hpp"
#include "rumble.hpp"
#include "run.hpp"
#include "sounds.hpp"
#include "ui_preview.hpp"

#include <kiln/audio/audio.hpp>
#include <kiln/core/action_map.hpp>
#include <kiln/core/game_loop.hpp>
#include <kiln/debug_ui/debug_ui.hpp>
#include <kiln/physics/physics.hpp>
#include <kiln/render/camera.hpp>
#include <kiln/render/fly_camera.hpp>
#include <kiln/render/follow_camera.hpp>
#include <kiln/render/particles.hpp>
#include <kiln/render/renderer.hpp>
#include <kiln/render/scene_draws.hpp>
#include <kiln/scene/scene.hpp>
#include <kiln/ui/ui.hpp>

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace kiln {
class UploadBatch;
namespace testing {
class Checker;
}
class Window;
} // namespace kiln

namespace taw {

enum class Action {
    RollForward,
    RollBack,
    RollLeft,
    RollRight,
    Jump,
    Reset,
    NewCourse, // on a random course: another one of its difficulty
    TurnLeft, // the camera round the marble while held (camera_turn.hpp); the right stick and the mouse too, in tick()
    TurnRight,
    LookUp, // tilts the camera while held; the right stick too
    LookDown,
    Recentre, // the camera back to the course's heading and its own pitch
    // Fly camera (debug aid, `F` toggles): WASD moves, Q/E down/up, arrows turn, Shift is faster.
    ToggleFly,
    FlyForward,
    FlyBack,
    FlyLeft,
    FlyRight,
    FlyDown,
    FlyUp,
    FlyTurnLeft, // actions of their own: WASD rolls the marble too
    FlyTurnRight,
    FlyLookUp,
    FlyLookDown,
    FlyFast,
    ToggleFullscreen, // F11; Alt+Enter is checked as a chord in tick() (the action map binds single keys)
    Screenshot,       // F12: the current frame to screenshots/manual/ (shots.hpp)
    ToggleDebug,      // F1: the debug panel (debug_panel.hpp)
    Menu,     // Esc, or the controller's Start: opens the menu (a view run quits); Start closes it from any screen
    MenuUp,
    MenuDown,
    MenuPreviousTab,
    MenuNextTab,
    MenuLeft, // the marbles' grid, from the stick (the keys and the D-pad change tabs there too)
    MenuRight,
    MenuDelete, // asks whether to delete the selected saved course
    MenuBack, // one screen back in the menu, and out of it from the main one
    Confirm,  // the menu's selected entry; after the finish, the next course
    Count,
};

// `taw --screenshot`: one ad-hoc view (an agent's or a reproduced F12 pose) instead of the level's [[view]]s.
struct ShotRequest {
    glm::vec3 camera{0.0f};
    glm::vec3 target{0.0f, 0.0f, -1.0f}; // check_view_direction() holds (main checks)
    std::optional<glm::vec3> marble;     // where the marble rests; none: at the level's start
    double at = 1.0;                     // seconds the view runs before its capture (probe settled, movers then)
};

struct GameOptions {
    std::optional<std::uint32_t> marble_seed; // --marble-seed: a look (marble_look.hpp) instead of the marble picked
    std::filesystem::path level_path;  // the level file to load; empty = `shipped_level` from the levels directory
    std::string shipped_level = "level1.toml"; // a file in the levels directory (level_path empty)
    CourseRecipe recipe;               // --generate's, then the last random course's
    bool generate = false;             // --generate: start on `recipe`'s course instead of a level file
    bool test_scene = false;           // the lighting test scene instead of a level (tests and debugging)
    bool fullscreen = false;           // start fullscreen (--fullscreen); F11 / Alt+Enter toggles at runtime
    bool ambient_occlusion = true;     // --no-occlusion turns it off, to compare looks and cost (PLAN 12.2)
    bool benchmark = false;            // show the level's [[view]]s in turn, log their timings and quit (PLAN 10.2i)
    bool screenshots = false;          // show the level's [[view]]s (or `shot`), save one PNG each and quit
    std::string only_view;             // --view: of the level's [[view]]s, run only this one
    std::optional<ShotRequest> shot;   // --screenshot: this one view instead of the level's (`screenshots` set too)
    std::optional<UiPreview> ui_preview; // --ui: draw this piece of the UI, with sample data, over a view run
    std::filesystem::path shots_root = "screenshots"; // --shots: where screenshots go (shots.hpp)
    bool debug_menu = false; // --debug-menu: start with the debug panel open (not in a benchmark: it costs GPU time)
    bool mouse_camera = false; // the mouse turns the camera, captured in play (main: not in a timed run)
    bool tutorial = false; // a plain start may open the tutorial, if nothing was ever played (main: not in a timed run)
    std::filesystem::path progress_dir; // where progress.toml lives; empty = the preference directory (tests: a temp dir)
};

namespace tests {
struct GameTests;
} // namespace tests

class TawGame {
    friend struct tests::GameTests;

public:
    // `window` shows the run's time and falls in its title bar.
    TawGame(kiln::Renderer& renderer, kiln::Window& window, GameOptions options);

    // Loads the level (or builds the test scene), generates and uploads the meshes. Call once before the loop starts.
    [[nodiscard]] std::expected<void, std::string> load();

    void tick(const kiln::TickContext& ctx);
    bool render(const kiln::FrameContext& ctx); // false when no frame was drawn
    // The loop asks before each due frame (PLAN 10.2l): false while a FIFO swapchain has no free image yet.
    [[nodiscard]] bool frame_ready() noexcept { return renderer_.frame_ready(); }

    // A --benchmark or --screenshots run that stopped (Quit, window closed, --run-for, a renderer failure) before the
    // end, or a --screenshots run that ended with an image missing: the process should exit 1.
    [[nodiscard]] bool view_run_failed() const noexcept
    {
        return (benchmark_ && !benchmark_->finished()) || (options_.screenshots && shots_missing_ > 0);
    }

private:
    static constexpr float kBumperHitSeconds = 0.25f; // a bumper's ring, out and back
    // Sets the marble's glass params from marble_seed_ and logs its look.
    void apply_marble_seed();
    // The materials the scenes draw with (Renderer::add_material() indices).
    struct Materials {
        std::uint32_t wood = 0;
        std::uint32_t brushed_steel = 0;
        std::uint32_t polished_metal = 0;
        std::uint32_t lamp = 0;
        std::uint32_t enamel = 0;
        std::uint32_t ghost = 0;
        std::uint32_t line = 0;
    };
    // Scene contents, after the materials exist: the level file's merged mesh, or the lighting test scene.
    [[nodiscard]] std::expected<void, std::string> load_level_scene(kiln::UploadBatch& upload,
                                                                    const Materials& materials);
    // A course parsed and built on the CPU, ready to upload: prepared before any teardown (PLAN 10.3d).
    struct PreparedCourse {
        Level level;
        LevelGeometry geometry;
        std::filesystem::path file;
    };
    [[nodiscard]] static std::expected<PreparedCourse, std::string> prepare_course(
        const std::filesystem::path& path);
    // Builds `prepared` into the scene and physics world (the marble body is added by rebuild_course()/load()).
    [[nodiscard]] std::expected<void, std::string> build_course_scene(kiln::UploadBatch& upload,
                                                                      PreparedCourse& prepared);
    // Course switching (PLAN 10.3d): tears the current course down and builds `prepared` in its place. On failure
    // after teardown, the previous course is built back; only a double failure quits (through `control`).
    bool rebuild_course(PreparedCourse& prepared, std::string& error);
    // Loads course `index` (kCourses) in-process through prepare_course + rebuild_course. A prepare failure shows
    // in the menu and keeps the current course untouched. Returns true on success.
    bool change_course(std::size_t index, kiln::LoopControl& control);
    // Loads the level file `file` in place of the current course, as change_course() does.
    bool load_course_file(const std::filesystem::path& file, kiln::LoopControl& control);
    // Generates a course of the menu's difficulty with a new seed and loads it ("Random course", Enter after its finish).
    bool generate_new_course(kiln::LoopControl& control);
    // The same, of the difficulty of the generated course being played.
    bool generate_another_course(kiln::LoopControl& control);
    // Whether the course being played is a generated one, saved or not.
    [[nodiscard]] bool on_generated_course() const;
    [[nodiscard]] bool on_tutorial() const noexcept { return !prompts_.empty(); }
    // A random course saved from an older generator may let a fall skip a checkpoint (HANDBOOK G-124), and the tutorial
    // never holds anyone up; every other course is played in full.
    [[nodiscard]] bool may_skip_checkpoints() const
    {
        return (on_generated_course() && generated_version_ < kCheckpointsKeptVersion) || on_tutorial();
    }
    void draw_tutorial(glm::vec3 marble); // its HUD
    // Lists the saved courses for the menu, and whether the one being played can be saved. Call as the menu opens.
    void refresh_menu(kiln::LoopControl& control);
    void save_course(kiln::LoopControl& control); // "Save this course"
    // A saved course's picture (PLAN 18.2) is the scene soon after the course was loaded: write_course_picture() saves it
    // beside the file `course` if that has none, load_saved_picture() gives the menu the selected course's.
    void write_course_picture(const std::filesystem::path& course) const;
    void load_saved_picture(kiln::LoopControl& control);
    void delete_saved_course(std::size_t index, kiln::LoopControl& control); // of saved_courses_
    void pick_marble(std::size_t index); // of kNamedMarbles; saved
    // Where generated courses are written: `generated` in the preference directory, or in the system's temporary one
    // when there is none; empty without either (write_generated_course() then fails).
    [[nodiscard]] std::filesystem::path generated_directory() const;
    [[nodiscard]] std::filesystem::path saved_directory() const; // `courses` beside it
    // After a finish: there is a next course and it is unlocked (a tuned finish unlocks nothing, G-108).
    [[nodiscard]] bool next_course_open() const noexcept;
    // The course names for the menu (from the level files; the stem when one can't be read).
    void load_menu_courses();
    // A full restart: back to the start, checkpoints cleared, movers reset (R, and the menu's Restart course).
    void restart_run();
    // Saved progress (PLAN 10.3e): loads progress.toml at start (and points a shipped-course start at the last
    // course played), and writes it on a finish and whenever a shipped course is entered.
    void load_progress();
    // Saves progress (merged with the file) and takes the merged result as progress_; false when nothing was saved.
    bool save_progress_now();
    // The race ghost (PLAN 10.7): the setting flipped and saved; the course's ghost loaded on entry; the
    // finished run saved as the ghost when it set the best; the ghost's pose for this tick.
    void toggle_ghost();
    void toggle_animations();
    void toggle_rumble(); // turning it on gives a thump
    void save_settings();
    void load_ghost();
    // After a progress save: keeps the ghost only if it is the saved best's run (else the file's, else none).
    void reconcile_ghost();
    void restart_ghost(); // a new run: recording empty, the ghost back at its start
    void save_ghost();
    void update_ghost(double dt);
    [[nodiscard]] std::optional<std::filesystem::path> ghost_path() const;
    // The ghost's draw for this frame, if it shows: a faded copy of the marble's (glass.frag's opacity).
    [[nodiscard]] std::optional<kiln::MeshDraw> ghost_draw(float alpha);
    [[nodiscard]] std::expected<void, std::string> load_test_scene(kiln::UploadBatch& upload,
                                                                   const Materials& materials);
    // The level's (or test scene's) steel pegs: one entity per peg, as brushed_steel.frag turns its marks around each
    // peg's own axis, and one body.
    [[nodiscard]] std::expected<void, std::string> load_pegs(kiln::UploadBatch& upload, const Level& level,
                                                             const LevelGeometry& geometry, std::uint32_t steel,
                                                             const FallTimes* times = nullptr);
    // The level's wire rails: an entity each, and one body.
    [[nodiscard]] std::expected<void, std::string> load_wires(kiln::UploadBatch& upload, const Level& level,
                                                              const LevelGeometry& geometry, const FallTimes* times);
    // The level's bumpers: their parts, the ring and the lamp on their own as the ring shoots out and
    // the lamp flares when hit, and one body.
    [[nodiscard]] std::expected<void, std::string> load_bumpers(kiln::UploadBatch& upload, const Level& level,
                                                                const LevelGeometry& geometry);
    [[nodiscard]] std::expected<void, std::string> load_pickups(kiln::UploadBatch& upload, const Level& level);
    void update_pickups(double dt); // turning, and glittering
    // How one looks: gold, or as the race ghost does once it was found in an earlier run.
    [[nodiscard]] kiln::MeshRenderer star_look(bool found) const noexcept;
    void reset_pickups();           // all there again, from the start of their clock, and no particle left in the air
    [[nodiscard]] HudStars hud_stars() const noexcept;
    [[nodiscard]] std::uint32_t taken_stars() const noexcept; // as CourseProgress::stars
    void keep_pickups() noexcept; // at a checkpoint: those taken so far
    void lose_pickups();          // after a fall: the others are back in their places
    // Takes those the marble touched on its way here from its last centre.
    void take_pickups(const glm::vec3& marble);
    void update_bumpers(float dt); // springing back, and calming down
    // The test scene's floor, blocks, ramp and spheres as one static body (its pegs are their own, steel).
    [[nodiscard]] std::expected<void, std::string> add_test_scene_body();
    // The physics world (exists after load()).
    [[nodiscard]] kiln::physics::World& physics() noexcept;
    // Puts the marble at rest at `position` (its centre), without interpolating across the level.
    void respawn(const glm::vec3& position);
    // Where a fall respawns the marble: on the run's last checkpoint, else at the start.
    [[nodiscard]] glm::vec3 respawn_position() const noexcept;
    // Copies the marble body's pose into its scene transform (after a step).
    void sync_marble();
    // Moves every mover and spinner to where it is at the end of the coming tick (call before the physics step), and
    // its entity.
    void move_movers(double dt);
    // Puts every mover and spinner back at its run-time-0 pose at rest (R restarts the run, and them with it).
    void reset_movers();
    void draw_movers_in_place(); // where their bodies are, at once
    // Shows the run in the title bar if its text changed.
    void update_title();
    // Which device the on-screen hints name: the one used last.
    void update_input_hints(const kiln::Input& input) noexcept;
    // Adds the finish's and checkpoints' bands, rods and flags to the scene (PLAN 10.8a; none of them collides).
    [[nodiscard]] std::expected<void, std::string> load_lines(kiln::UploadBatch& upload, const Level& level,
                                                              const Materials& materials);
    // Turns taken checkpoints' lines and flags green (and back to red on a restart).
    void update_lines(double dt);
    // Turns every flag to its sway at the wind's clock.
    void sway_flags();
    // Opens the audio device and the rolling loop. Without them (no device, a missing clip) the game runs silent.
    void load_audio();
    // Sets the rolling loop's volume and playback rate from the marble's rolling speed over the ground — its travel
    // and its rotation, relative to the surface (after a step).
    void update_rolling_sound(float dt);
    void face_course() noexcept; // the camera, at once: the way on from where the marble respawns
    // Runs `gamepad`'s motors (if any) from the last impact.
    void update_rumble(kiln::Gamepad* gamepad, float dt);
    // Knocks, heard and felt, if the step from `velocity_before` changed the marble's velocity like an impact (after a step).
    void update_impact(const glm::vec3& velocity_before, bool kicked, float dt);
    // --benchmark / --screenshots: picks the views (the level's, one of them, or --screenshot's), prepares the
    // screenshot directory and creates the runner.
    [[nodiscard]] std::expected<void, std::string> start_view_run();
    // The HUD's split table (PLAN 10.8b, 11.1), written into `buffer`: each checkpoint, then the finish.
    [[nodiscard]] std::span<const HudSplit>
    hud_splits(std::span<HudSplit, kGhostMaxCheckpoints + 1> buffer) const noexcept;
    // Benchmark mode: cuts to `view` (fly camera placed, marble at rest on its spot, movers restarted, probe
    // recaptured), so every run of a view starts from the same state.
    void show_view(const View& view);
    // View runs (--benchmark, --screenshots): one rendered frame's bookkeeping; switches views, asks for each view's
    // capture and quits after the last one.
    void step_benchmark(Benchmark& benchmark, const kiln::FrameContext& ctx, const kiln::GpuFrameTimes* gpu);
    // After begin_frame(): saves a capture that has arrived (a view's or an F12 shot), or gives up on one that
    // doesn't come; asks for an F12 shot of `camera`'s frame. True when it did that one-off work (a file written,
    // a pose logged), whose allocations the loop then reports apart from steady state.
    [[nodiscard]] bool handle_captures(const kiln::Camera& camera, glm::vec3 marble_centre);
    // render()'s body; render() then reports the renderer's capture work, on every return path.
    [[nodiscard]] bool render_frame(const kiln::FrameContext& ctx);
    // A restarted view run no longer awaits its view's capture (one still in flight is dropped when it arrives) and
    // counts its images from zero (each view's image is written again, over the old one).
    void drop_view_capture() noexcept;
    [[nodiscard]] std::string_view run_label() const noexcept
    {
        return options_.benchmark ? "Benchmark" : "Screenshots";
    }
    // Logs an F12 shot's pose in the forms that reproduce it: --screenshot flags and a [[view]] block.
    void log_shot_pose(const kiln::Camera& camera, glm::vec3 marble_centre) const;
    // While the debug panel is open: builds it for this frame and returns its overlay for end_frame(), else nothing.
    [[nodiscard]] std::span<const kiln::OverlayDraw> build_debug_panel(const kiln::FrameContext& ctx,
                                                                       glm::vec3 marble_centre);

    kiln::Renderer& renderer_;
    kiln::Window& window_;
    kiln::ActionMap<Action> actions_;
    kiln::Scene scene_;
    kiln::Entity marble_;
    kiln::MeshRenderer marble_renderer_; // set at load; its params carry the seed
    GameOptions options_;
    std::uint32_t marble_seed_ = 1;
    glm::vec3 marble_tint_{1.0f};     // the look's glass transmittance, for its sun occluder
    glm::vec3 marble_contents_{0.0f}; // the look's average swirl colour, for the ambient light through it
    glm::vec3 spawn_position_{0.0f};
    kiln::ShadowBounds shadow_bounds_{};
    // The reflection probe's fixed parallax box (PLAN 10.2g): the level geometry's bounds centre and
    // per-axis half extents (test-scene constants there), set at load. Frame data carries them every frame.
    glm::vec3 probe_box_centre_{0.0f};
    glm::vec3 probe_box_half_extents_{0.0f};
    // The probe capture anchor (probe_anchor.hpp): spring-smoothed, snapped on respawn. Captures run at
    // the probe desc's cadence (every 3rd frame by default, main.cpp); probe_force_capture_ makes the next rendered
    // frame capture regardless (level load, respawn/teleport, marble look change).
    ProbeAnchor probe_anchor_;
    std::uint32_t frames_since_probe_capture_ = 0;
    bool probe_force_capture_ = true; // the first frame captures: level load
    // Temporal anti-aliasing (PLAN 10.2k): the jitter sequence's next frame, the last rendered frame's unjittered
    // view-projection (the next frame reprojects its history from it), and a pending history reset, set with
    // probe_force_capture_ on camera cuts and applied by the next rendered frame.
    std::uint32_t taa_frame_ = 0;
    std::optional<glm::mat4> previous_view_projection_;
    std::optional<float> previous_ripple_clock_; // the flags' ripple as last rendered (FrameData::time.z)
    std::optional<glm::vec2> previous_jitter_; // the last rendered frame's jitter (its motion vectors')
    // Each mesh renderer's model as last rendered, for the dynamic draws' motion vectors (slice 3); reset with
    // the history, committed only after a submitted frame.
    kiln::MotionHistory motion_history_;
    bool taa_reset_ = true;
    float kill_height_ = 0.0f; // below it the marble has fallen off: respawn
    std::string level_name_;
    std::optional<CourseLine> goal_; // the finish line; none in the test scene
    std::vector<CourseLine> checkpoints_; // the checkpoint lines, in course order (PLAN 10.8a)
    // The marble's centre after the last tick, for the checkpoints' swept crossing test: a respawn sets it to the
    // respawn point (the teleport never crosses a line, the next tick is swept); none for a held view marble.
    std::optional<glm::vec3> last_marble_centre_;
    // A draw whose look changes during a run (a checkpoint's colors), kept to update it.
    struct ChangingDraw {
        kiln::Entity entity;
        kiln::MeshRenderer renderer;
    };
    // Red until taken, then green: each checkpoint's line and two flags (kCheckpointDraws), in course order.
    static constexpr std::size_t kCheckpointDraws = 3;
    std::vector<ChangingDraw> checkpoint_draws_;
    double finish_seconds_ = 0.0;                 // since the run finished (the card's entrance)
    // Every flag, swaying in a slight wind (flag_sway()) about its pole from its rest facing.
    struct SwayingFlag {
        kiln::Entity entity;
        glm::quat facing;
        float phase = 0.0f;
    };
    std::vector<SwayingFlag> flags_;
    double flag_seconds_ = 0.0; // the wind's clock: game time, restarted with each benchmark or screenshot view
    Run run_;
    // The title bar's text, kept to skip unchanged updates (SDL copies the title on every change, HANDBOOK F-032).
    std::array<char, 128> title_{};
    std::size_t title_length_ = 0;
    // The game's own UI (PLAN 10.3c): the HUD overlay, created at load from the shipped font.
    [[nodiscard]] std::expected<void, std::string> load_ui();
    std::unique_ptr<kiln::Ui> ui_;
    bool hud_visible_ = true; // the debug panel toggles it; off in benchmark and screenshot runs
    // The course menu and switching (PLAN 10.3d): the menu's state, the shipped courses as it lists them, the course
    // being played (none for --playground/--test-scene/benchmark views), and the materials the scenes draw with.
    Menu menu_;
    std::vector<std::filesystem::path> saved_courses_; // the files of the menu's saved courses, in its order
    InputHints input_hints_;     // named after the device used last
    InputHints pad_hints_ = kAnyPadHints; // the connected controller's names, for the Controls screen
    bool pad_used_last_ = false; // that device is a controller
    std::vector<MenuCourse> menu_courses_;
    std::optional<std::size_t> course_index_;
    Materials materials_{};
    // Saved progress (PLAN 10.3e): none saved without a preference directory or outside the shipped courses.
    Progress progress_;
    std::optional<std::filesystem::path> progress_path_;
    Settings settings_;                                   // settings.toml (PLAN 10.7)
    std::optional<std::filesystem::path> settings_path_; // none: settings aren't saved
    bool new_best_ = false; // the finish this run set a new best (the finish card's "New record!")
    // The marble's dynamics differed from the shipped tuning at some tick of this run (debug panel, G-108): its finish
    // saves no best, ghost or unlock. Cleared by a restart or course load; set again next tick while still tuned.
    bool run_tuned_ = false;
    // The loaded course's file has another revision than at startup (edited while running): its runs save nothing.
    bool layout_changed_ = false;
    HudStars finish_stars_;     // what the finish card says of the stars
    std::size_t new_stars_ = 0; // of them, those this run found first
    std::optional<double> previous_best_; // the course's best before this run's finish (the card's "(Best ...)")
    // The race ghost (PLAN 10.7): this run's recording, the course's saved best run, the ghost's own clock (the run's
    // while it runs, going on after the finish so the ghost completes its line), its pose at the last two ticks
    // (interpolated per frame like the scene's entities).
    GhostRecorder ghost_recorder_;
    std::optional<GhostRun> ghost_;
    double ghost_seconds_ = 0.0;
    GhostPose ghost_previous_pose_;
    GhostPose ghost_pose_;
    std::optional<kiln::physics::World> physics_; // created at load
    kiln::physics::BodyId marble_body_;
    float marble_mass_ = 0.0f;
    // Moving platforms (Step 10.2b): each its own entity and kinematic body, driven by mover_ticks_.
    struct ActiveMover {
        Mover mover;
        kiln::Entity entity;
        kiln::physics::BodyId body;
        CollisionShape shape;
    };
    std::vector<ActiveMover> movers_;
    // Spinners (Step 10.2c): the same, turning instead of travelling.
    struct ActiveSpinner {
        Spinner spinner;
        kiln::Entity entity;
        kiln::physics::BodyId body;
        std::vector<CollisionShape> shapes; // body space: the arm(s) and the hub, for impact sounds
        // On a disk: the pegs that turn with it, one body for all.
        struct RidingPeg {
            kiln::Entity entity;
            glm::vec3 place{0.0f}; // its foot in the disk's body space
            std::size_t index = 0; // in pegs_
        };
        std::vector<RidingPeg> pegs;
        std::optional<kiln::physics::BodyId> peg_body;
    };
    // Where a disk's peg is with the disk turned by `rotation`.
    [[nodiscard]] static kiln::Transform riding_pose(const ActiveSpinner& disk, const ActiveSpinner::RidingPeg& peg,
                                                     const glm::quat& rotation) noexcept
    {
        return {.position = disk.spinner.position + (rotation * peg.place), .rotation = rotation};
    }
    std::vector<ActiveSpinner> spinners_;
    // The track falling away behind the marble (PLAN 15.4e3, collapse.hpp); empty on a course that stays. The boards' mesh,
    // then the wire rails'.
    struct FallingTrack {
        BrokenMesh broken;
        kiln::MeshRenderer renderer; // the whole mesh
        kiln::Entity standing;       // draws what hasn't stirred yet, the end of the mesh
        std::vector<kiln::Entity> pieces; // each draws its own part from when it shakes until it is out of sight
        std::vector<float> fallen;        // s since each went
        kiln::physics::BodyId body;
        // Pieces before these have stirred, gone and are out of sight.
        std::size_t stirred = 0;
        std::size_t gone = 0;
        std::size_t hidden = 0;
    };
    std::vector<FallingTrack> falling_tracks_;
    // What stands on the track or moves over it goes with it: pegs, spinners, disks, shuttles.
    struct FallingObject {
        float falls = kNeverFalls;
        kiln::Entity entity;
        kiln::MeshRenderer renderer;
        kiln::physics::BodyId body;
        std::uint32_t first_shape = 0; // of the body's
        std::uint32_t shape_count = 1;
        std::optional<glm::vec3> stands; // where, unless move_movers() places its entity every tick
        float middle = 0.0f; // m from its place up to its middle, for one that isn't a spinner
        std::optional<std::uint32_t> spinner; // of spinners_: this one, or the disk it rides on, which it falls with
        std::optional<float> fallen; // s since it went
        kiln::Transform from;          // how it was then
        glm::vec3 velocity{0.0f};      // and how fast, unless it is a spinner, which only turned
    };
    std::vector<FallingObject> falling_objects_;
    std::optional<FallTimes> fall_times_;
    std::vector<float> checkpoint_falls_;  // the clock at each checkpoint
    std::vector<Bounds> collapse_rests_;   // where the clock waits while the marble is there: the start, then each checkpoint
    CollapseClock collapse_clock_;
    CollapseTuning collapse_tuning_;
    CollapseTuning level_collapse_; // the level's own
    float crack_wait_ = 0.0f;       // s until the next piece may be heard to go
    std::array<Rattle, 32> rattling_{}; // knocks still to come of pieces that went; the first rattles_ of them
    std::size_t rattles_ = 0;
    [[nodiscard]] bool collapses() const noexcept { return !falling_tracks_.empty(); }
    // Breaks `mesh` up and adds it to the scene; `shapes` are the bounds of those of `body`.
    [[nodiscard]] std::expected<void, std::string> load_falling_track(kiln::UploadBatch& upload, kiln::MeshData mesh,
                                                                      std::span<const PieceGroup> groups,
                                                                      std::span<const Bounds> shapes, const FallTimes& times,
                                                                      kiln::MeshRenderer look, kiln::physics::BodyId body);
    // The course as it is at the run's last checkpoint: all before it gone, all after it standing.
    void reset_collapse();
    // After move_movers(), before the step.
    void update_collapse(float dt);
    void show_standing(FallingTrack& track);
    std::uint64_t mover_ticks_ = 0; // ticks of mover and spinner time: reset by R, not by a fall
    // Physics step time, logged every kStepReportTicks ticks.
    std::chrono::steady_clock::duration step_time_total_{};
    std::chrono::steady_clock::duration step_time_max_{};
    std::uint32_t step_count_ = 0;
    double time_ = 0.0; // seconds of rendered time, for shaders
    kiln::FollowCamera follow_camera_; // set up at load, from the level's camera heading
    CameraTurn camera_turn_;           // the player turning it: sets its heading each tick
    kiln::FlyCamera fly_camera_;
    bool flying_ = false; // the fly camera is active: arrows turn it, the marble stays put
    // Sound (PLAN Track A): none if the device or a clip is missing. The voice lives as long as the device.
    std::optional<kiln::AudioDevice> audio_;
    kiln::LoopVoice* rolling_sound_ = nullptr;
    kiln::LoopVoice* rolling_steel_sound_ = nullptr; // on the wires of a rail; without it the other plays there too
    std::array<kiln::LoopVoice*, kWindLayers.size()> wind_sounds_{};
    std::array<kiln::LoopVoice*, kSpinnerVoices> spinner_sounds_{};
    std::array<kiln::LoopVoice*, kDiskVoices> disk_sounds_{};
    double wind_seconds_ = 0.0;
    void update_wind(double dt) noexcept;
    void update_creaks(double dt) noexcept; // not while the menu is open
    void update_turning_sounds(double dt) noexcept;
    void update_whooshes(double dt) noexcept;
    // The marble as it last rolled on something, and how long ago (s): long, before it has.
    struct Rolling {
        RollingMotion motion;
        std::optional<float> tie; // m to the nearest tie, on the wires of a rail
        float air = 1.0f;
        float angle = 0.0f; // of its turn, radians
        float heard_turning = 0.0f; // motion.turning, following it over kTurningHeard
    };
    Rolling rolling_;
    void mute_loops() noexcept;
    // A surface's knock takes (those found), picked per knock by next_take(). Steel and floor without any fall back to
    // the block takes.
    struct KnockTakes {
        std::vector<kiln::SoundId> sounds;
        std::uint32_t knocks = 0; // knocks played, to pick each one's take
        std::uint32_t last = 0;   // the take the last knock played
        [[nodiscard]] std::optional<kiln::SoundId> next() noexcept;
    };
    KnockTakes impact_block_sounds_;
    KnockTakes impact_steel_sounds_;
    KnockTakes impact_floor_sounds_;
    KnockTakes impact_brass_sounds_;
    KnockTakes impact_beam_sounds_;
    KnockTakes impact_plate_sounds_;
    KnockTakes impact_wire_sounds_;
    KnockTakes block_sounds_;
    KnockTakes creak_sounds_;
    std::uint32_t creaks_ = 0; // which one is next
    float creak_wait_ = 0.0f;  // s until then
    KnockTakes collapse_sounds_;
    KnockTakes collapse_steel_sounds_;
    std::optional<kiln::SoundId> short_deck_sound_;
    std::optional<kiln::SoundId> long_deck_sound_;
    std::optional<kiln::SoundId> checkpoint_sound_; // the cues (A.3); none if the clip is missing
    std::optional<kiln::SoundId> finish_sound_;
    // Plays a cue once; nothing without a device or its clip.
    void play_cue(std::optional<kiln::SoundId> cue, float gain, float rate = 1.0f) noexcept;
    ImpactDetector impact_detector_;
    std::vector<WireRail> wires_; // the level's, for the same
    std::vector<Bumper> bumpers_; // the level's
    struct BumperDraw {
        kiln::Entity ring;
        kiln::Entity lamp;
        kiln::MeshRenderer lamp_look; // as it waits
        float radius = 0.0f;
        float since_hit = kBumperHitSeconds; // s
    };
    std::vector<BumperDraw> bumper_draws_; // in bumpers_ order
    struct ActivePickup {
        Pickup pickup;
        kiln::Entity entity;
        bool taken = false;
        bool found = false; // in an earlier finished run: a ghost of itself, without glitter
        bool kept = false; // a checkpoint was reached with it: a fall no longer loses it
    };
    std::vector<ActivePickup> pickups_;
    kiln::MeshRange star_mesh_; // all of them draw it
    double pickup_seconds_ = 0.0; // their clock
    float glitter_due_ = 0.0f;    // glitters each star still has to give off, below 1
    kiln::ParticleSystem particles_{2048};
    std::vector<Peg> pegs_; // the level's (or test scene's) steel pegs: an impact against one knocks in steel
    // Walnut an impact knocks on, not floor: the level's blocks, then each spinner's boxes posed every tick (the
    // capacity is reserved at load, so the per-tick refill doesn't allocate).
    std::vector<WalnutBox> walnut_;
    std::size_t walnut_blocks_ = 0; // the first walnut_blocks_ boxes are the static ones: blocks and rails
    std::vector<View> views_;            // the level's benchmark views
    std::optional<Benchmark> benchmark_; // benchmark mode (GameOptions::benchmark), created at load
    std::optional<glm::vec3> held_marble_; // benchmark mode: the marble's centre, put back there every tick
    // After the finish, a fall parks the marble where it crossed the kill height, put back there every tick (no
    // respawn until R or Enter); cleared by respawn() and course loads.
    std::optional<glm::vec3> parked_marble_;
    glm::uvec2 benchmark_size_{0};         // benchmark mode: the render size the current view is measured at
    bool benchmark_interrupted_ = false;   // benchmark mode: a frame refused since the last frame
    bool benchmark_restarting_ = false;    // benchmark mode: in a burst of restarts (logged once)
    double benchmark_last_restart_ = 0.0;  // benchmark mode: time_ of the last restart
    std::uint32_t last_width_ = 0;       // the last frame's size, for the benchmark's report
    std::uint32_t last_height_ = 0;
    // Screenshots (shots.hpp): what the capture in flight is for, and how many frames it has been awaited.
    enum class CaptureFor : std::uint8_t { None, View, Manual, Course };
    CaptureFor capture_for_ = CaptureFor::None;
    std::uint32_t capture_wait_frames_ = 0;
    std::uint64_t capture_tag_ = 0; // the frame tag a view capture was requested with (CapturedImage::tag)
    std::uint32_t course_shot_wait_ = 0; // frames until the course just loaded is captured; 0: not due
    std::optional<kiln::CapturedImage> course_shot_; // that capture, full size: shrinking it waits for the menu
    bool course_shot_new_ = false;                   // since the menu last looked: opened too soon, it looks again
    std::filesystem::path pictured_course_;          // the saved course load_saved_picture() last looked at
    bool manual_shot_wanted_ = false;       // F12 pressed: ask for a capture in the next frame
    std::filesystem::path level_file_;      // the level file loaded (empty in the test scene), for the pose log
    bool generated_file_ = false; // level_file_ has a random course's name; asked every frame, so kept
    std::string level_id_;                  // the shots directory name: shot_directory_name(level stem), or "test-scene"
    std::filesystem::path view_shots_dir_;  // view runs: <root>/<level>/latest/, or <root>/<level>/ for `shot`
    std::uint32_t shots_written_ = 0;
    std::uint32_t shots_missing_ = 0;
    // The debug panel (F1, PLAN 10.3b): none if ImGui couldn't start (logged; the game runs without it). What it
    // tunes is read by the tick from here; camera_defaults_ is the level's follow camera as loaded.
    std::unique_ptr<kiln::DebugUi> debug_ui_;
    std::array<kiln::OverlayDraw, 1> overlays_{};
    MarbleTuning marble_tuning_;
    MarbleTuning level_marble_; // the level's own, which marble_tuning_ is unless the debug panel changed it
    JumpControl jump_;
    std::uint32_t generated_version_ = 0; // of the generator that made the course file, 0 for made courses
    LessonsDone lessons_;         // this run
    std::vector<Prompt> prompts_; // the level's
    SoundTuning sound_tuning_;
    RumbleTuning rumble_tuning_;
    MarbleRumble rumble_;
    ImpactDetector rumble_detector_;
    AirTime air_time_;
    kiln::FollowSettings camera_defaults_;
};

} // namespace taw
