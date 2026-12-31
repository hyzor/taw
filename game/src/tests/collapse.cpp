// Self tests: the track that falls away behind the marble (PLAN 15.4e3).

#include "tests/game_tests.hpp"
#include "tests/support.hpp"

#include "collapse.hpp"
#include "course_files.hpp"
#include "course_generator.hpp"
#include "level.hpp"
#include "marble.hpp"

#include <kiln/core/alloc_tracker.hpp>
#include <kiln/core/log.hpp>
#include <kiln/physics/physics.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <numeric>
#include <optional>
#include <ranges>
#include <span>
#include <string>
#include <vector>

namespace taw::tests {
namespace {

void test_pieces_of_a_course(Checker& c)
{
    kiln::log::info("Taw self test: an Insane course broken into pieces");
    const GeneratedCourse course = generate_course({.difficulty = 5, .seed = 9}); // among the largest once cut
    const std::string text = serialize_level(course.level, "");
    const auto read = parse_level(text, "generated.toml");
    c.check(read && read->collapse && serialize_level(*read, "") == text &&
                !generate_course({.difficulty = 4, .seed = 9}).level.collapse,
            "Insane courses fall away, others don't, and their file says so");
    const Level cut = cut_for_collapse(course.level);
    c.check(level_pieces(cut) <= kMaxCutPieces, std::format("cut up it still fits the mesh pool ({} pieces)", level_pieces(cut)));
    LevelGeometry geometry = build_level(cut);
    const FallTimes times{course.level, course.level.collapse.value_or(Collapse{})};
    std::vector<std::uint32_t> before = geometry.mesh.indices;
    const BrokenMesh broken = break_up(geometry.mesh, geometry.groups, shape_bounds(geometry), times);
    std::vector<std::uint32_t> after = geometry.mesh.indices;
    std::ranges::sort(before);
    std::ranges::sort(after);
    std::vector<std::uint32_t> shapes = broken.shapes;
    std::ranges::sort(shapes);
    std::vector<std::uint32_t> all(geometry.shapes.size());
    std::ranges::iota(all, 0U);
    c.check(before == after && shapes == all, "every triangle and every shape is in one piece");
    std::uint32_t next = 0;
    bool in_order = std::ranges::is_sorted(broken.pieces, {}, &FallingPiece::falls);
    for (const FallingPiece& piece : broken.pieces) {
        in_order = in_order && piece.first_index == next;
        next += piece.index_count;
    }
    c.check(in_order && next == geometry.mesh.indices.size(), "the pieces lie in the mesh in the order they fall");
    // This course has wide platforms and boards with holes.
    const float longest = std::ranges::max(std::views::transform(broken.pieces, [&](const FallingPiece& piece) {
        Bounds bounds = kEmptyBounds;
        for (const std::uint32_t index : std::span{geometry.mesh.indices}.subspan(piece.first_index, piece.index_count)) {
            bounds.min = glm::min(bounds.min, geometry.mesh.vertices[index].position);
            bounds.max = glm::max(bounds.max, geometry.mesh.vertices[index].position);
        }
        return piece.falls == kNeverFalls || piece.index_count == 0 ? 0.0f : glm::distance(bounds.min, bounds.max);
    }));
    c.check(longest < 4.0f, std::format("no piece that falls is long ({:.1f} m corner to corner)", longest));
    c.check(std::ranges::is_sorted(times.checkpoints()) &&
                std::ranges::count(broken.pieces, kNeverFalls, &FallingPiece::falls) >=
                    static_cast<std::ptrdiff_t>(times.checkpoints().size() + 1),
            "the platforms of the checkpoints and the finish stay");
}

void test_clock(Checker& c)
{
    kiln::log::info("Taw self test: the clock of the falling track");
    constexpr CollapseTuning kTuning{.pace = 2.0f, .head_start = 1.0f, .lead = 4.0f, .catch_up = 0.5f};
    constexpr float kDt = 0.25f; // exact
    CollapseClock clock;
    const auto run = [&](float seconds, bool left, float marble = 0.0f) {
        for (int ticks = static_cast<int>(seconds / kDt); ticks > 0; --ticks) {
            clock.tick(kDt, left, marble, kTuning);
        }
        return clock.seconds();
    };
    clock.rest_at(0.0f, 10.0f);
    const bool waits = run(5.0f, false) == 0.0f && run(0.75f, true) == 0.0f;
    c.check(waits && run(0.25f, false) == 0.5f && run(1.0f, false) == 2.5f,
            "it waits for the marble to leave and for its head start, then runs, wherever the marble goes");
    c.check(run(kDt, false, 6.5f) == 3.0f && run(kDt, false, 11.0f) == 4.0f, "faster the further ahead the marble is, beyond its lead");
    clock.rest_at(0.0f, 10.0f);
    run(1.0f, true);
    run(1.0f, true);
    clock.reach(10.0f, 20.0f);
    c.check(run(2.0f, false) == 6.5f && run(4.0f, false) == 10.0f, "at a checkpoint it runs on up to there, and waits");
    c.check(run(0.75f, true) == 10.0f && run(20.0f, true) == 20.0f, "and no further than the next one, taken or not");
}

} // namespace

void GameTests::test_collapse()
{
    kiln::log::info("Taw self test: the falling track in the game");
    keyboard = {}; // no key pressed before still counts
    const auto file = write_generated_course(game.generated_directory(), {.difficulty = 5, .seed = 13}); // shuttles, arms and disks
    if (!file || !game.load_course_file(*file, control) || !game.collapses() || game.checkpoint_falls_.empty()) {
        c.check(false, "an Insane course with a checkpoint loads and falls away");
        return;
    }
    const TawGame::FallingTrack& track = game.falling_tracks_.front();
    const std::vector<FallingPiece>& pieces = track.broken.pieces;
    // Whether each of the body's pieces is there when it should be, asked of the physics.
    const auto standing_from = [&](float clock) {
        return std::ranges::all_of(pieces, [&](const FallingPiece& piece) {
            return std::ranges::all_of(
                std::span{track.broken.shapes}.subspan(piece.first_shape, piece.shape_count),
                [&](std::uint32_t shape) { return game.physics().shape_enabled(track.body, shape) == (piece.falls > clock); });
        });
    };
    const auto fall_off = [&] {
        game.held_marble_.reset();
        game.physics().reset(game.marble_body_, {0.0f, game.kill_height_ - 1.0f, 0.0f}, {1.0f, 0.0f, 0.0f, 0.0f});
        run_ticks(1);
    };
    run_ticks(480);
    c.check(game.collapse_clock_.seconds() == 0.0f && standing_from(0.0f), "all of it stands while the marble is at the start");
    const float checkpoint = game.checkpoint_falls_.front();
    game.held_marble_ = game.checkpoints_.front().position + glm::vec3{0.0f, 5.0f, 0.0f};
    const std::uint64_t allocations = kiln::heap_allocation_count();
    run_ticks(static_cast<int>(240.0f * (game.collapse_tuning_.head_start + 3.0f)));
    const std::uint64_t allocated = kiln::heap_allocation_count() - allocations;
    c.check(!kiln::heap_tracking_enabled() || allocated == 0,
            std::format("falling makes no heap allocations ({})", allocated));
    const float ran = game.collapse_clock_.seconds();
    c.check(ran > 0.0f && track.gone > 0 && track.hidden > 0 && track.stirred >= track.gone && standing_from(ran),
            std::format("once it has left, pieces go one after another ({} in {:.1f} s)", track.gone, ran));
    fall_off();
    c.check(game.collapse_clock_.seconds() == 0.0f && track.stirred == 0 && standing_from(0.0f), "a fall puts all of it back");
    // Pegs, arms, disks and shuttles: drawn, upright, and where the marble would hit them.
    const auto upright = [&](const TawGame::FallingObject& object) {
        return (game.scene_.transform(object.entity).rotation * glm::vec3{0.0f, 1.0f, 0.0f}).y > 0.9999f;
    };
    const auto objects_back = [&] {
        return std::ranges::all_of(game.falling_objects_, [&](const TawGame::FallingObject& object) {
            const auto drawn = std::ranges::find(game.scene_.mesh_renderer_entities(), object.entity);
            const auto which = static_cast<std::size_t>(drawn - game.scene_.mesh_renderer_entities().begin());
            const glm::vec3 place = object.stands.value_or(game.physics().position(object.body));
            const bool rides = object.spinner && object.entity != game.spinners_[*object.spinner].entity;
            return game.scene_.mesh_renderers()[which].visible && upright(object) && !object.fallen &&
                   (rides || glm::distance(game.scene_.transform(object.entity).position, place) < 0.05f) &&
                   game.physics().shape_enabled(object.body, object.first_shape);
        });
    };
    game.collapse_clock_.rest_at(1000.0f, kNeverFalls);
    run_ticks(120);
    // 1.2 m down in half a second, as the track, and no two alike.
    const bool tumbled = std::ranges::all_of(game.falling_objects_, [&](const TawGame::FallingObject& object) {
        if (object.falls == kNeverFalls) {
            return upright(object); // on a platform that stays
        }
        const float from = object.spinner ? game.spinners_[*object.spinner].spinner.position.y : object.from.position.y;
        const float fell = from - game.scene_.transform(object.entity).position.y;
        return fell > 0.2f && fell < 2.2f && !upright(object);
    });
    // The same turn away from how it was when it fell, whatever turned it since: the arms and disks stopped.
    const bool stopped = std::ranges::all_of(game.falling_objects_, [&](const TawGame::FallingObject& object) {
        if (!object.spinner || !object.fallen) {
            return true;
        }
        const Spinner& spinner = game.spinners_[*object.spinner].spinner;
        const kiln::Transform pose =
            tumble_pose(*object.fallen, object.from, spinner.position, spinner.arms == 0 ? 0.15f : 0.7f, *object.spinner);
        return std::abs(glm::dot(pose.rotation, game.scene_.transform(object.entity).rotation)) > 0.9999f;
    });
    c.check(stopped, "spinners and disks stop turning when they fall");
    run_ticks(480);
    fall_off();
    run_ticks(1);
    c.check(!game.spinners_.empty() && !game.movers_.empty() && tumbled,
            std::format("what stands on the track tumbles down as fast as it ({} objects)", game.falling_objects_.size()));
    c.check(objects_back(), "and after a fall it is drawn again where it is");
    game.held_marble_.reset();
    place_on(game.checkpoints_.front());
    run_ticks(1);
    const bool taken = game.run_.taken(0);
    fall_off();
    c.check(taken && game.collapse_clock_.seconds() == checkpoint && track.gone > 0 && standing_from(checkpoint),
            "after a checkpoint, a fall leaves all before it gone and puts all after it back");
    run_ticks(480);
    c.check(standing_from(checkpoint) && game.run_.falls() == 3, "and the marble can rest there");
    game.restart_run();
    c.check(standing_from(0.0f) && track.stirred == 0, "a restart puts everything back");
    c.check(game.change_course(0, control) && !game.collapses(), "and a shipped course after it stays up");
}

void collapse_tests(Checker& c)
{
    test_pieces_of_a_course(c);
    test_clock(c);
}

} // namespace taw::tests
