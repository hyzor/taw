// Self tests: the whole game: switching courses, split times, race ghosts, generated courses and their pictures.

#include "tests/game_tests.hpp"

#include "course_line.hpp"
#include "courses.hpp"
#include "ghost.hpp"
#include "hud.hpp"
#include "marble.hpp"
#include "menu.hpp"
#include "pickup.hpp"
#include "progress.hpp"
#include "settings.hpp"
#include "run.hpp"
#include "taw_game.hpp"
#include "tests/support.hpp"

#include <kiln/core/file.hpp>
#include <kiln/core/frame_arena.hpp>
#include <kiln/core/frame_stats.hpp>
#include <kiln/core/game_loop.hpp>
#include <kiln/core/log.hpp>
#include <kiln/platform/events.hpp>
#include <kiln/platform/virtual_gamepad.hpp>
#include <kiln/platform/window.hpp>
#include <kiln/physics/physics.hpp>
#include <kiln/platform/image.hpp>
#include <kiln/render/environment.hpp>
#include <kiln/render/gpu_context.hpp>
#include <kiln/render/gpu_memory.hpp>
#include <kiln/render/mesh.hpp>
#include <kiln/render/mesh_draw.hpp>
#include <kiln/render/pipeline.hpp>
#include <kiln/render/renderer.hpp>
#include <kiln/render/scene_color.hpp>
#include <kiln/render/shadow.hpp>
#include <kiln/render/swapchain.hpp>
#include <kiln/render/upload.hpp>

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace taw::tests {

void with_game(kiln::GpuContext& gpu, kiln::Window& window, Checker& c, void (*run)(GameTests&))
{
    // The game's progress goes to a temp directory from the start: load() reads it and saves on course entry, and the
    // tests must never read, rename or write the user's real progress.toml.
    const std::filesystem::path root =
        std::filesystem::temp_directory_path() /
        std::format("taw-game-test-{}", std::chrono::steady_clock::now().time_since_epoch().count());
    std::error_code ignored;
    std::filesystem::create_directories(root, ignored);
    auto renderer = kiln::Renderer::create(gpu, window, {.present_mode = kiln::PresentMode::Fifo, .mesh_pool = kMeshPool, .taa_samples = 1});
    if (c.expect(renderer, "the game's renderer created") != nullptr) {
        TawGame game{**renderer, window, GameOptions{.progress_dir = root}};
        const auto loaded = game.load();
        if (c.expect(loaded, "course 1 loads")) {
            GameTests tests{.c = c, .renderer = **renderer, .window = window, .game = game, .root = root};
            run(tests);
        }
    }
    std::filesystem::remove_all(root, ignored);
}

void GameTests::run_ticks(int count)
{
    for (int i = 0; i < count; ++i) {
        game.tick(kiln::TickContext{.keyboard = keyboard, .dt = 1.0 / 240.0, .tick = now++, .control = control});
    }
}

// On the line, as if it rolled there from just before it: the next tick crosses it.
void GameTests::place_on(const CourseLine& line)
{
    const glm::vec3 on_line = line.position + glm::vec3{0.0f, kMarbleRadius, 0.0f};
    game.respawn(on_line);
    game.last_marble_centre_ = on_line + (0.1f * glm::vec3{-line.across.z, 0.0f, line.across.x});
}

void GameTests::cross_finish()
{
    if (game.goal_) {
        place_on(*game.goal_);
        for (int i = 0; i < 4 && game.run_.state() != RunState::Finished; ++i) {
            run_ticks(1);
        }
    }
}

std::size_t GameTests::ghost_samples() const
{
    return game.ghost_ ? game.ghost_->samples.size() : 0;
}

// Course switching (PLAN 10.3d): every shipped course loads in turn, twice, in one process; a course that can't be
// prepared leaves the current one untouched; the open menu pauses the clock and the movers.
void GameTests::test_switching()
{
    kiln::log::info("Taw self test: switching courses");
    bool switched = game.course_index_.has_value(); // course 1: a fresh progress directory
    for (int round = 0; round < 2 && switched; ++round) {
        for (std::size_t i = 0; i < kCourses.size(); ++i) {
            switched = game.change_course(i, control) && game.course_index_.has_value() &&
                       game.course_index_ == i && game.scene_.size() > 0 && game.physics().active(game.marble_body_);
            if (!switched) {
                break;
            }
        }
    }
    c.check(switched && !control.quit_requested(),
            "every course loads in turn in one process, twice (validation and leak checks cover it)");

    auto bad = TawGame::prepare_course(std::filesystem::path{"/nonexistent-taw-course.toml"});
    c.check(!bad && game.course_index_ == kCourses.size() - 1 &&
                game.physics().active(game.marble_body_),
            "a course that can't be prepared keeps the current one untouched");

    game.menu_.open_menu();
    const double flag_before = game.flag_seconds_;
    const std::uint64_t movers_before = game.mover_ticks_;
    run_ticks(60);
    const bool paused = game.flag_seconds_ == flag_before && game.mover_ticks_ == movers_before;
    game.menu_.close();
    run_ticks(60);
    c.check(paused && game.flag_seconds_ > flag_before && game.mover_ticks_ > movers_before &&
                !control.quit_requested(),
            "the open menu pauses the clock and movers; closing it resumes");
}

void GameTests::test_splits()
{
    kiln::log::info("Taw self test: split times");
    // The HUD's split table (PLAN 10.8b, 11.1): the ghost's checkpoint time and the best time are there from
    // the start, and this run's own time joins once it crosses the checkpoint's line.
    bool splits_ok = game.change_course(2, control) && !game.checkpoints_.empty();
    if (splits_ok) {
        std::array<HudSplit, kGhostMaxCheckpoints + 1> buffer{};
        const std::size_t lines = game.checkpoints_.size();
        const auto without_best = game.hud_splits(buffer);
        splits_ok = without_best.size() == lines + 1 && !without_best[0].best && !without_best[0].run &&
                    !without_best[lines].best;
        GhostRun best_run{.seconds = 20.0};
        best_run.checkpoint_seconds.assign(lines, 5.0);
        game.ghost_ = best_run;
        (void)game.progress_.record_finish(2, 20.0, 0);
        game.restart_run();
        game.run_.pushed();
        const auto before = game.hud_splits(buffer);
        splits_ok = splits_ok && before[0].best == 5.0 && !before[0].run && !before[0].taken && before[lines].best == 20.0;
        place_on(game.checkpoints_[0]);
        // Well past the 4 s a split used to show for: it stays.
        run_ticks(1200);
        const auto after = game.hud_splits(buffer);
        splits_ok = splits_ok && after[0].best == 5.0 && after[0].taken && after[0].run.value_or(0.0) > 0.0 &&
                    after[0].run.value_or(1.0) < 1.0 && !after[lines].run;
    }
    c.check(splits_ok,
            "the HUD lists the best run's times from the start and keeps a crossed checkpoint's split");
    // Outside the shipped courses (a random one) there is no best, but the checkpoints are listed all the same.
    const auto course = std::exchange(game.course_index_, std::nullopt);
    std::array<HudSplit, kGhostMaxCheckpoints + 1> unlisted{};
    const auto random = game.hud_splits(unlisted);
    c.check(random.size() == game.checkpoints_.size() + 1 && random[0].taken && random[0].run && !random[0].best &&
                !random.back().best,
            "without a best the HUD still shows which checkpoints are taken");
    game.course_index_ = course;

    game.restart_run();
    game.run_.pushed();
    cross_finish();
    const bool refused = game.run_.state() == RunState::Running && game.run_.missed_checkpoint();
    for (const CourseLine& line : game.checkpoints_) {
        place_on(line);
        run_ticks(4);
    }
    cross_finish();
    c.check(refused && game.run_.state() == RunState::Finished, "the finish counts once every checkpoint is taken");
}

// Where the camera looks after a fall: along the course from where the marble respawns, wherever the player had turned it.
void GameTests::test_view_after_fall()
{
    kiln::log::info("Taw self test: the view after a fall");
    if (!game.change_course(1, control) || game.checkpoints_.empty()) {
        c.check(false, "course 2 has a checkpoint");
        return;
    }
    const auto after_fall = [&] {
        game.camera_turn_.update({.look_right = 2.0f, .look_up = 0.3f}, 1.0f / 240.0f);
        game.respawn({0.0f, game.kill_height_ - 1.0f, 0.0f});
        run_ticks(1);
        const glm::vec2 ahead = camera_relative({0.0f, 1.0f}, game.follow_camera_.settings().yaw);
        return glm::vec3{ahead.x, game.follow_camera_.settings().tilt, ahead.y};
    };
    game.restart_run();
    game.run_.pushed();
    const glm::vec3 at_start = after_fall();
    place_on(game.checkpoints_[0]);
    run_ticks(1);
    const glm::vec3 at_checkpoint = after_fall(); // the course heads right over it
    game.restart_run();
    const float restarted = game.follow_camera_.settings().yaw;
    c.check(glm::distance(at_start, {0.0f, 0.0f, -1.0f}) < 1e-3f && glm::distance(at_checkpoint, {1.0f, 0.0f, 0.0f}) < 1e-3f &&
                restarted == game.camera_defaults_.yaw,
            std::format("a fall turns the camera along the course: at the start ({:.2f}, {:.2f}), at a checkpoint ({:.2f}, {:.2f})",
                        at_start.x, at_start.z, at_checkpoint.x, at_checkpoint.z));
}

// Stars (PLAN 19.1a): read and written, never skipped however fast the marble, taken once, lost in a fall before the next
// checkpoint, and back on a restart.
void GameTests::test_pickups()
{
    kiln::log::info("Taw self test: pickups");
    constexpr std::string_view kStars = "[[platform]]\nposition = [0, 0, 0]\nsize = [8, 0.3, 40]\n"
                                        "[[pickup]]\nposition = [0, 0.6, -2]\n[[pickup]]\nposition = [3, 0.6, -2]\n"
                                        "[start]\nposition = [0, 0, 2]\n[[checkpoint]]\nposition = [0, 0, -12]\n[goal]\nposition = [0, 0, -18]\n";
    auto level = parse_level(kStars, "stars.toml");
    if (c.expect(level, "a level with pickups parses") == nullptr) {
        return;
    }
    const auto again = parse_level(serialize_level(*level, ""), "again.toml");
    c.check(level->pickups.size() == 2 && again && again->pickups.size() == 2 &&
                again->pickups[1].position == level->pickups[1].position,
            "pickups are read, and written back the same");
    Level without = *level;
    without.pickups.clear();
    const std::int64_t counted = level_pieces(*level) - level_pieces(without);
    const kiln::MeshData star = build_star();
    c.check(std::cmp_less_equal(star.vertices.size(), counted * kPieceVertices) &&
                std::cmp_less_equal(star.indices.size(), counted * kPieceIndices),
            "the star's mesh fits what a level counts for it");

    const Pickup& pickup = level->pickups[0];
    const auto past = [&](float aside) {
        return takes_pickup(pickup, pickup.position + glm::vec3{aside, 0.0f, 5.0f}, pickup.position + glm::vec3{aside, 0.0f, -5.0f});
    };
    c.check(past(0.0f) && past(kMarbleRadius + kPickupReach - 0.01f) && !past(kMarbleRadius + kPickupReach + 0.01f) &&
                !takes_pickup(pickup, pickup.position + glm::vec3{0.0f, 0.0f, 5.0f}, pickup.position + glm::vec3{0.0f, 0.0f, 2.0f}),
            "a marble takes a star it passes through in one tick, not one it passes by or hasn't reached");

    const std::filesystem::path file = root / "stars.toml";
    if (!kiln::write_file_atomic(file, std::as_bytes(std::span{kStars})) || !game.load_course_file(file, control) || game.pickups_.size() != 2) {
        c.check(false, "the level with pickups loads");
        return;
    }
    const auto roll_through = [&] {
        game.physics().set_linear_velocity(game.marble_body_, {0.0f, 0.0f, -12.0f});
        run_ticks(120);
        game.respawn(game.spawn_position_); // not a fall
    };
    run_ticks(60);
    const bool glitters = !game.particles_.sprites().empty();
    roll_through();
    const bool taken = game.pickups_[0].taken && !game.pickups_[1].taken && game.hud_stars().taken == 1 && game.hud_stars().total == 2;
    run_ticks(360); // the burst is over; only the other one still glitters
    const std::size_t left = game.particles_.size();
    roll_through(); // where it was
    c.check(glitters && taken && game.particles_.size() <= left + 10, "the marble takes the star in its way, once, and not the other");
    game.restart_run();
    const bool back = !game.pickups_[0].taken && game.hud_stars().taken == 0 && game.particles_.size() == 0 &&
                      game.scene_.transform(game.pickups_[0].entity).scale == glm::vec3{1.0f};
    roll_through();
    c.check(back && game.pickups_[0].taken, "a restart brings it back, to be taken again");

    const auto fall = [&] {
        game.respawn({0.0f, game.kill_height_ - 1.0f, 0.0f});
        run_ticks(1);
    };
    fall();
    const bool lost = game.hud_stars().taken == 0;
    roll_through();
    place_on(game.checkpoints_[0]);
    run_ticks(1);
    fall();
    c.check(lost && game.hud_stars().taken == 1, "a fall loses a star, unless a checkpoint was reached with it");

    game.restart_run();
    place_on(game.checkpoints_[0]);
    game.last_marble_centre_ = glm::vec3{0.0f, 0.5f, 0.0f}; // fast enough to pass both in one tick
    run_ticks(1);
    fall();
    c.check(game.hud_stars().taken == 1, "a star taken in the same tick as the checkpoint after it is kept");
}

void GameTests::test_found_stars()
{
    kiln::log::info("Taw self test: stars found on a course");
    if (!game.change_course(1, control) || game.pickups_.empty() || !game.goal_) {
        c.check(false, "course 2 loads, with a star");
        return;
    }
    const std::size_t total = game.pickups_.size();
    const auto finish = [&](bool with_star) {
        game.restart_run();
        game.pickups_[0].taken = with_star;
        game.run_.pushed();
        for (const CourseLine& line : game.checkpoints_) {
            place_on(line);
            run_ticks(1);
        }
        cross_finish();
        return game.run_.state() == RunState::Finished;
    };
    const bool none = finish(false) && game.new_stars_ == 0 && game.finish_stars_.taken == 0 && !game.pickups_[0].found;
    const bool first = finish(true) && game.new_stars_ == 1 && game.finish_stars_.taken == 1 && game.finish_stars_.total == total;
    const auto saved = load_progress_file(root / "progress.toml", game.progress_.revisions());
    c.check(none && first && saved && saved->course(1).stars == 1, "a star counts as new and is saved once its run finishes");
    game.restart_run();
    const bool kept = game.hud_stars().taken == 1;
    const bool without = finish(false) && game.pickups_[0].found && game.new_stars_ == 0 && game.finish_stars_.taken == 1;
    const bool again = finish(true) && game.new_stars_ == 0 && game.finish_stars_.taken == 1;
    c.check(kept && without && again, "a star found before is a ghost from the next run on, still counts, and isn't new again");

    Progress other{game.progress_.revisions()}; // another instance's
    other.record_stars(2, 0b10);
    const bool written = save_progress_file(root / "progress.toml", other).has_value();
    c.check(written && game.change_course(2, control) && game.pickups_.size() == 2 && !game.pickups_[0].found && game.pickups_[1].found,
            "stars another instance found are there on entering the course");
}

void GameTests::test_ghosts()
{
    kiln::log::info("Taw self test: race ghosts in the game");
    std::error_code ignored;
    // Course 1's revision as the game read it from level1.toml, and its ghost file, named by it (PLAN 10.9).
    const std::uint32_t revision0 = game.progress_.revision(0).value_or(0);
    const std::filesystem::path ghost_file = root / "ghosts" / std::format("level1-r{}.ghost", revision0);
    c.check(game.change_course(0, control) && revision0 >= 1 && game.ghost_path() == ghost_file,
            "the game reads course 1's revision and names its ghost file by it");
    // The race ghost (PLAN 10.7): a finished first run on course 1 is its best, so it is saved as the
    // course's ghost and replayed on the restart; turning the ghost off hides it.
    bool ghost_ok = game.change_course(0, control) && game.goal_.has_value() && !game.ghost_.has_value();
    if (ghost_ok) {
        game.run_.pushed();
        run_ticks(40);
        cross_finish();
        ghost_ok = game.run_.state() == RunState::Finished && game.ghost_.has_value() &&
                   ghost_samples() >= 5 &&
                   std::filesystem::exists(ghost_file);
    }
    c.check(ghost_ok, "a course's first finish saves its run as the course's ghost");
    bool replayed = false;
    if (ghost_ok) {
        game.restart_run();
        run_ticks(1);
        const bool shown = game.ghost_draw(1.0f).has_value();
        const auto progress_before = kiln::read_file(root / "progress.toml", 1 << 20);
        const auto progress_time_before =
            std::filesystem::last_write_time(root / "progress.toml", ignored);
        game.toggle_ghost();
        const bool hidden = !game.ghost_draw(1.0f).has_value();
        const auto saved_settings = load_settings_file(root / "settings.toml");
        const auto progress_after = kiln::read_file(root / "progress.toml", 1 << 20);
        // The setting has its own file: toggling it never rewrites the records (review of PR #115).
        c.check(saved_settings && !saved_settings->ghost && progress_before && progress_after &&
                    *progress_before == *progress_after &&
                    std::filesystem::last_write_time(root / "progress.toml", ignored) ==
                        progress_time_before,
                "the ghost toggle writes settings.toml and leaves progress.toml alone");
        game.toggle_ghost();
        // Loaded back from the file on course entry.
        const bool reloaded = game.change_course(0, control) && game.ghost_.has_value();
        replayed = shown && hidden && reloaded && game.ghost_draw(1.0f).has_value();
    }
    c.check(replayed, "the restart replays the ghost, G hides it, and it loads back on course entry");

    // Tuned runs (G-108): marble dynamics changed in the debug panel make the run save nothing, even
    // when it beats the best, and even when the value is put back before the finish.
    const std::optional<double> best = game.progress_.course(0).best_seconds;
    bool tuned_ok = replayed && best;
    if (tuned_ok) {
        const std::size_t samples = ghost_samples();
        game.restart_run();
        game.marble_tuning_.push_acceleration *= 2.0f;
        game.run_.pushed();
        run_ticks(1);
        game.marble_tuning_ = MarbleTuning{};
        cross_finish();
        const bool faster = game.run_.state() == RunState::Finished && game.run_.seconds() < best;
        tuned_ok = faster && game.run_tuned_ && !game.new_best_ &&
                   game.progress_.course(0).best_seconds == best && ghost_samples() == samples;
        game.restart_run();
        tuned_ok = tuned_ok && !game.run_tuned_;
    }
    c.check(tuned_ok, "a run with tuned marble dynamics saves no best or ghost; the restart clears the mark");

    // An orphan ghost (not the saved best's run: a failed save) is removed on course entry.
    bool orphan_removed = false;
    if (tuned_ok && game.ghost_) {
        GhostRun orphan = *game.ghost_;
        orphan.seconds += 1.0;
        const bool planted =
            kiln::write_file_atomic(ghost_file, serialize_ghost(orphan, kCourses[0].id, revision0))
                .has_value();
        orphan_removed = planted && game.change_course(0, control) && !game.ghost_.has_value() &&
                         !std::filesystem::exists(ghost_file);
    }
    c.check(orphan_removed, "a ghost that isn't the saved best's run is removed on course entry");

    // Another instance saved a better best and its ghost while this one ran: course entry merges that
    // best in and races its ghost, never mistaking it for an orphan.
    bool adopted = false;
    if (orphan_removed && game.progress_path_.has_value()) {
        Progress other = game.progress_;
        GhostRun better;
        better.seconds = 0.05;
        better.samples = {GhostSample{}};
        (void)other.record_finish(0, better.seconds, 0);
        const bool planted =
            save_progress_file(*game.progress_path_, other).has_value() &&
            kiln::write_file_atomic(ghost_file, serialize_ghost(better, kCourses[0].id, revision0))
                .has_value();
        adopted = planted && game.change_course(0, control) && game.ghost_.has_value() &&
                  game.ghost_->seconds == better.seconds &&
                  game.progress_.course(0).best_seconds == better.seconds &&
                  std::filesystem::exists(ghost_file);
    }
    c.check(adopted, "course entry takes another instance's better best and races its ghost");

    // A best that only this session holds (its save failed) and is later saved by a slower finish: the
    // shown ghost is no longer the saved best's run, and the file's isn't either, so none shows.
    bool reconciled = false;
    if (adopted) {
        const bool kept = (game.reconcile_ghost(), game.ghost_.has_value());
        (void)game.progress_.record_finish(0, 0.04, 0);
        game.reconcile_ghost();
        reconciled = kept && !game.ghost_.has_value() &&
                     std::filesystem::exists(ghost_file);
    }
    c.check(reconciled, "a save that leaves the ghost behind the saved best hides it, keeping the file");

    // A course file whose revision differs from the one read at startup (edited while running) saves
    // nothing until a restart; entering it again with matching revisions saves as usual.
    bool stale_ok = false;
    if (reconciled) {
        const Progress saved_progress = game.progress_;
        CourseRevisions other = game.progress_.revisions();
        other[0] = revision0 + 1;
        game.progress_ = Progress{other};
        const bool stale = game.change_course(0, control) && game.layout_changed_ &&
                           !game.ghost_path().has_value();
        other[0].reset(); // unknown at startup: not a change, so a finish still counts
        game.progress_ = Progress{other};
        const bool unknown_counts = game.change_course(0, control) && !game.layout_changed_;
        game.progress_ = saved_progress;
        stale_ok = stale && unknown_counts && game.change_course(0, control) && !game.layout_changed_;
    }
    c.check(stale_ok, "a course file changed since startup saves nothing and shows no old ghost");
}

void GameTests::test_generated_courses()
{
    kiln::log::info("Taw self test: generated courses in the game");
    // "Random course" (PLAN Step 15): a new one each time, from a file in the game's directory; it saves no records.
    const std::filesystem::path before_file = game.level_file_;
    bool generated = game.generate_new_course(control);
    const std::filesystem::path first_file = game.level_file_;
    generated = generated && game.generate_new_course(control) && first_file != before_file &&
                game.level_file_ != first_file && std::filesystem::exists(first_file) &&
                game.level_file_.parent_path() == root / "generated" &&
                !game.course_index_.has_value() && !game.ghost_path().has_value() &&
                game.physics().active(game.marble_body_) && !control.quit_requested();
    c.check(generated && !game.may_skip_checkpoints(), "a random course wants every checkpoint, as a made one does");
    // N: another of the difficulty being played, whatever the menu shows.
    const std::filesystem::path unwanted = game.level_file_;
    const std::uint8_t difficulty = game.options_.recipe.difficulty;
    game.menu_.generated().difficulty = difficulty == 1 ? 2 : 1;
    keyboard.set_key(static_cast<std::uint16_t>(kiln::Key::N), true);
    run_ticks(1);
    keyboard.set_key(static_cast<std::uint16_t>(kiln::Key::N), false);
    run_ticks(1);
    c.check(game.level_file_ != unwanted && game.on_generated_course() && game.options_.recipe.difficulty == difficulty,
            "N on a random course makes another of the same difficulty");
    game.refresh_menu(control);
    const bool can_save = game.menu_.generated().save == MenuGenerated::Save::Possible;
    // Its picture is a frame of the game soon after loading (sooner here), and may come after the course is saved.
    game.save_course(control);
    const std::filesystem::path picture_file =
        std::filesystem::path{root / "courses" / game.level_file_.filename()}.replace_extension(".png");
    const bool none_yet = !std::filesystem::exists(picture_file);
    const bool shot_later = game.course_shot_wait_ > 3;
    game.course_shot_wait_ = 3;
    kiln::FrameStats frame_stats;
    kiln::FrameArena frame_arena{std::size_t{1} << 20};
    for (std::uint64_t drawn = 0; renderer.swapchain().readable() && drawn < 64 && !game.course_shot_; ++drawn) {
        frame_arena.reset();
        game.render(kiln::FrameContext{.alpha = 0.0f,
                                       .frame_dt = 1.0 / 60.0,
                                       .frame = drawn,
                                       .window = window,
                                       .stats = frame_stats,
                                       .arena = frame_arena,
                                       .control = control});
    }
    c.check(shot_later && (game.course_shot_.has_value() || !renderer.swapchain().readable()),
            "a generated course is captured for its picture soon after loading");
    if (!game.course_shot_) {
        game.course_shot_ = kiln::CapturedImage{
            .width = 64, .height = 64, .pixels = std::vector<std::byte>(std::size_t{64} * 64 * 4, std::byte{200})};
        game.course_shot_new_ = true;
    }
    game.menu_.open_menu();
    game.menu_.enter(Menu::Screen::Saved);
    run_ticks(1);
    const auto picture = kiln::load_png(picture_file);
    c.check(none_yet && picture && picture->width == 1024 && picture->height == 576 &&
                (!game.ui_ || game.menu_.generated().picture == 0),
            "a saved course gets a picture, even one saved too soon, and the open menu shows it");
    game.menu_.close();
    c.check(generated && can_save && game.menu_.generated().save == MenuGenerated::Save::Done &&
                game.saved_courses_.size() == 1 && game.saved_courses_[0].parent_path() == root / "courses" &&
                game.load_course_file(game.saved_courses_[0], control) && game.on_generated_course(),
            "a generated course is saved from the menu and loads from there");
    game.refresh_menu(control);
    const bool marked = game.menu_.generated().playing == 0;
    const std::filesystem::path saved_file = game.saved_courses_.empty() ? std::filesystem::path{} : game.saved_courses_[0];
    game.menu_.enter(Menu::Screen::Saved);
    game.menu_.ask_delete();
    game.delete_saved_course(0, control);
    const bool undoable = game.menu_.generated().save == MenuGenerated::Save::Possible;
    c.check(marked && !saved_file.empty() && !std::filesystem::exists(saved_file) && game.saved_courses_.empty() &&
                game.menu_.generated().saved.empty() && game.menu_.screen() == Menu::Screen::Saved &&
                game.menu_.error().empty() && std::filesystem::exists(first_file),
            "a saved course is marked while it is played, and deleted with nothing else");
    c.check(!std::filesystem::exists(picture_file) && !game.course_shot_.has_value(),
            "its picture goes with it, and another course's is never kept for the next");
    game.save_course(control);
    const bool saved_again = game.saved_courses_.size() == 1 && std::filesystem::exists(saved_file);
    const std::filesystem::path playing_file = game.level_file_;
    game.delete_saved_course(0, control); // now only a copy of the one being played
    c.check(undoable && saved_again && game.saved_courses_.empty() && !std::filesystem::exists(saved_file) &&
                game.level_file_ == playing_file && std::filesystem::exists(playing_file),
            "deleted while it is played, it can be saved again");
    // An Insane course's marble is faster (PLAN 15.4e1): its own handling, not a tuned one, and gone with the course.
    game.menu_.generated().difficulty = kMaxCourseDifficulty;
    bool faster = game.generate_new_course(control) && game.marble_tuning_.push_top_speed > kPushTopSpeed;
    run_ticks(2);
    faster = faster && !game.run_tuned_;
    c.check(faster && game.change_course(0, control) && game.marble_tuning_ == MarbleTuning{},
            "an Insane course brings a faster marble, and a shipped one the ordinary one back");
    c.check(generated && game.change_course(0, control),
            "generated courses load one after another, and a shipped one after them, each with its handling");
}

void game_tests(kiln::GpuContext& gpu, kiln::Window& window, Checker& c)
{
    with_game(gpu, window, c, [](GameTests& t) {
        t.test_switching();
        t.test_splits();
        t.test_view_after_fall();
        t.test_pickups();
        t.test_ghosts();
        t.test_generated_courses();
        t.test_collapse();
        t.test_found_stars();
    });
}
} // namespace taw::tests
