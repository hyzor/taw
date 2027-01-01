// Self tests: progress, settings and ghosts, and their files.

#include "tests/support.hpp"

#include "courses.hpp"
#include "ghost.hpp"
#include "menu.hpp"
#include "progress.hpp"
#include "settings.hpp"

#include <kiln/core/log.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace taw::tests {
namespace {

void test_progress(Checker& c)
{
    kiln::log::info("Taw self test: saved progress (bests, unlocks, never losing a record)");
    // Every course on one revision here; the game reads the real ones from the level files (PLAN 10.9).
    constexpr std::uint32_t kRevision = 3;
    CourseRevisions revs{};
    revs.fill(kRevision);
    const auto parse = [&revs](std::string_view text) { return parse_progress(text, revs); };
    const auto load = [&revs](const std::filesystem::path& path) { return load_progress_file(path, revs); };
    Progress progress{revs};
    const bool locked = progress.unlocked(0) && !progress.unlocked(1);
    c.check(locked && progress.record_finish(0, 41.234, 2) && progress.unlocked(1) && !progress.unlocked(2),
            "only the first course starts unlocked, and finishing a course unlocks the next");
    Progress entered{revs};
    const bool taught = starting_level(entered, true) == kTutorialFile && starting_level(entered, false) == kCourses[0].file;
    entered.set_last_course(0);
    c.check(taught && starting_level(entered, true) == kCourses[0].file && starting_level(progress, true) == kCourses[0].file,
            "the game starts in the tutorial only while nothing was ever played");
    constexpr double kBest = 241.0 / 240.0; // not a whole number of milliseconds
    c.check(!progress.record_finish(0, 42.0, 0) && !progress.record_finish(0, 41.234, 3) &&
                progress.course(0).best_falls == 2 && progress.record_finish(0, 41.234, 1) &&
                progress.record_finish(0, kBest, 9) && progress.course(0).best_falls == 9,
            "a best is beaten by a faster time, or by fewer falls in the same time");

    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() /
                          std::format("taw-progress-test-{}", std::chrono::steady_clock::now().time_since_epoch().count());
    std::error_code ignored;
    if (!fs::create_directory(root, ignored) || ignored) {
        c.check(false, "progress test fixture directory claimed");
        return;
    }
    const auto write = [](const fs::path& path, std::string_view text) { std::ofstream{path} << text; };
    const auto read = [](const fs::path& path) {
        std::ifstream in{path};
        return std::string{std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{}};
    };
    const fs::path file = root / "progress.toml";
    (void)progress.record_finish(1, 55.0, 0);
    progress.set_last_course(1);
    const bool saved = save_progress_file(file, progress).has_value();
    auto loaded = load(file);
    c.check(saved && loaded && loaded->course(0).best_seconds == kBest && loaded->course(0).best_falls == 9 &&
                loaded->course(1).best_seconds == 55.0 && loaded->last_course() == std::size_t{1} && loaded->unlocked(2),
            "progress reads back from its file exactly (bests, unlocks, last course)");
    auto fresh = load(root / "absent" / "progress.toml");
    c.check(fresh && !fresh->course(0).finished, "a missing progress file starts fresh");

    // Two instances: one's stale snapshot (saved on course entry) must not clobber the other's newer finish.
    const bool stale_saved = save_progress_file(file, Progress{revs}).has_value();
    auto merged = load(file);
    c.check(stale_saved && merged && merged->course(0).best_seconds == kBest && merged->course(1).finished,
            "a stale instance's save merges instead of clobbering a newer finish");

    // A best counts only on the layout it was set on (the level file's `revision`). A newer build's best isn't this
    // build's, but it is written back untouched: an older build must not destroy records set after it.
    const auto on_revision = [&](std::uint32_t revision) {
        return std::format("[{}]\nfinished = true\nbest_seconds = 30.0\nbest_falls = 1\nbest_revision = {}\n",
                           kCourses[0].id, revision);
    };
    auto older = parse(on_revision(kRevision - 1));
    c.check(older && older->course(0).finished && !older->course(0).best_seconds && !older->course(0).newer &&
                older->unlocked(1),
            "a best from an earlier revision is dropped; the course stays finished and the next unlocked");
    auto newer = parse(on_revision(kRevision + 1));
    if (newer) {
        (void)newer->record_finish(0, 20.0, 0); // this build's own, faster best on its older layout
    }
    const std::string kept_best =
        std::format("best_seconds = 30.0\nbest_falls = 1\nbest_revision = {}", kRevision + 1);
    c.check(newer && serialize_progress(*newer).contains(kept_best) && !serialize_progress(*newer).contains("20.0"),
            "a best from a later revision is written back in place of this build's own");
    write(file, on_revision(kRevision + 1));
    c.check(save_progress_file(file, Progress{revs}).has_value() && read(file).contains(kept_best),
            "saving progress keeps a newer build's best from the file");
    write(file, on_revision(kRevision - 1));
    auto still_finished = save_progress_file(file, Progress{revs}) ? load(file) : std::unexpected(std::string{});
    c.check(still_finished && still_finished->course(0).finished && !still_finished->course(0).best_seconds,
            "saving over a file whose best is from an earlier revision keeps the course finished");
    // A course whose level file didn't load has no revision.
    CourseRevisions unknown_revs = revs;
    unknown_revs[0].reset();
    auto unjudged = parse_progress(on_revision(kRevision + 1), unknown_revs);
    c.check(unjudged && unjudged->course(0).finished && !unjudged->course(0).best_seconds &&
                serialize_progress(*unjudged).contains(kept_best) && !unjudged->record_finish(0, 25.0, 0),
            "a best on a course with no known revision is kept and written back untouched");

    // Stars add up over runs and instances, and outlive a layout change; a file from before them has none.
    write(file, on_revision(kRevision - 1) + "stars = 2\n");
    Progress starry{revs};
    starry.record_stars(0, 0b100);
    starry.record_stars(0, 0b1);
    auto stars = save_progress_file(file, starry) ? load(file) : std::unexpected(std::string{});
    c.check(stars && stars->course(0).stars == 0b111 && older && older->course(0).stars == 0,
            "stars taken in different runs, and by another instance, add up in the file");
    write(file, "[level9]\nfinished = true\nstars = 2\n");
    auto later = parse("[level9]\nfinished = true\nstars = 1\n");
    c.check(later && save_progress_file(file, *later) && read(file).contains("stars = 3"),
            "the stars of a course only a newer build knows are kept");

    // A course only a newer build knows: an older build saving this file never drops its record (A-099).
    constexpr std::string_view kUnknown = "[level9]\nfinished = true\nbest_seconds = 42.25\nbest_falls = 2\nbest_revision = 3\n";
    const fs::path downgrade = root / "downgrade.toml";
    write(downgrade, kUnknown);
    const bool downgraded = save_progress_file(downgrade, Progress{revs}).has_value();
    auto survived = load(downgrade);
    c.check(downgraded && survived && survived->unknown_courses().size() == 1 &&
                survived->unknown_courses()[0].best_seconds == 42.25 && survived->unknown_courses()[0].best_falls == 2,
            "saving from an instance that doesn't know a course preserves its record");
    // Both know the record: on one revision the better best wins; across revisions they don't compare, and the file's
    // stands (the build that owns the course would drop a stale one, and its real best would be lost).
    const auto level9 = [](double seconds, int revision) {
        return std::format("[level9]\nfinished = true\nbest_seconds = {:.1f}\nbest_falls = 0\nbest_revision = {}\n",
                           seconds, revision);
    };
    const auto kept_of = [&](const std::string& in_file, const std::string& in_memory) -> std::optional<double> {
        write(downgrade, in_file);
        auto mine = parse(in_memory);
        if (!mine || !save_progress_file(downgrade, *mine)) {
            return std::nullopt;
        }
        auto after = load(downgrade);
        return after && after->unknown_courses().size() == 1 ? after->unknown_courses()[0].best_seconds : std::nullopt;
    };
    c.check(kept_of(level9(40.0, 3), level9(50.0, 3)) == 40.0 && kept_of(level9(40.0, 3), level9(30.0, 3)) == 30.0 &&
                kept_of(level9(40.0, 2), level9(10.0, 1)) == 40.0,
            "of two records of an unknown course the better is kept, and across revisions the file's");

    // A save never destroys a file it couldn't merge: an unparsable one is backed up first, an unreadable one kept.
    const std::string rejected = std::format("[{}]\nfinished = true\nbest_seconds = 30.0\nbest_falls = true\n", kCourses[0].id);
    const fs::path strict = root / "strict.toml";
    const fs::path strict_bad = root / "strict.toml.bad";
    write(strict, rejected);
    const bool strict_saved = save_progress_file(strict, progress).has_value();
    auto strict_loaded = load(strict);
    c.check(strict_saved && read(strict_bad) == rejected && strict_loaded && strict_loaded->course(1).best_seconds == 55.0,
            "saving over an unparsable file backs it up as .bad first, then writes the new progress");
    write(strict, "this is not [valid toml");
    auto recovered = load(strict);
    c.check(recovered && !recovered->course(1).finished && !fs::exists(strict) &&
                read(strict_bad) == "this is not [valid toml",
            "loading an unparsable file renames it .bad and starts fresh");
    const fs::path unreadable = root / "unreadable.toml";
    c.check(fs::create_directory(unreadable, ignored) && !save_progress_file(unreadable, progress).has_value() &&
                fs::is_directory(unreadable),
            "saving over a file that can't be read fails and leaves it alone");
    // A save too long to be read back fails instead of replacing the file.
    std::string many;
    for (int i = 0; i < 30000; ++i) {
        many += std::format("[u{}]\nfinished = true\n", i);
    }
    auto crowded = parse(many);
    write(file, on_revision(kRevision));
    c.check(crowded && !save_progress_file(file, *crowded).has_value() && read(file) == on_revision(kRevision),
            "a save past the read limit fails and leaves the previous file alone");
    fs::remove_all(root, ignored);
}

// The race ghost (PLAN 10.7): recording on the run clock, playback, the file format and its rejections, the
// better-run rule on save, the progress setting and the menu entry.
void test_ghost(Checker& c)
{
    kiln::log::info("Self test: race ghost (recording, playback, ghost files)");
    constexpr double kDt = 1.0 / 240.0;
    GhostRecorder recorder;
    recorder.reserve(2);
    double seconds = 0.0;
    const glm::quat upright{1.0f, 0.0f, 0.0f, 0.0f};
    for (int tick = 0; tick < 240; ++tick) {
        seconds += kDt; // as Run::tick() sums the clock
        recorder.record(seconds, glm::vec3{static_cast<float>(seconds), 0.0f, 0.0f}, upright);
    }
    const std::vector<GhostSample>& samples = recorder.run().samples;
    bool on_time = samples.size() == 31;
    for (std::size_t i = 1; on_time && i < samples.size(); ++i) {
        on_time = std::abs(samples[i].position.x - (static_cast<float>(i) / 30.0f)) < 1e-5f && !samples[i].cut;
    }
    c.check(on_time, "the recorder takes one sample every 8th tick from the first push (31 in a second)");

    recorder.cut();
    for (int tick = 0; tick < 8; ++tick) {
        seconds += kDt;
        recorder.record(seconds, glm::vec3{100.0f, 0.0f, 0.0f}, upright);
    }
    c.check(recorder.run().samples.size() == 32 && recorder.run().samples.back().cut &&
                !recorder.run().samples[30].cut,
            "a respawn makes the next sample a cut");
    recorder.reach_checkpoint(1, 0.5);
    recorder.reach_checkpoint(1, 0.9);
    recorder.reach_checkpoint(5, 0.9); // past the course's checkpoints: ignored
    c.check(recorder.run().checkpoint_seconds.size() == 2 && recorder.run().checkpoint_seconds[0] < 0.0 &&
                recorder.run().checkpoint_seconds[1] == 0.5,
            "a checkpoint keeps the time it was first reached");

    const std::array<GhostSample, 3> line{GhostSample{.position = {0.0f, 0.0f, 0.0f}},
                                          GhostSample{.position = {1.0f, 0.0f, 0.0f},
                                                      .rotation = glm::angleAxis(1.0f, glm::vec3{0.0f, 1.0f, 0.0f})},
                                          GhostSample{.position = {9.0f, 0.0f, 0.0f}, .cut = true}};
    const auto half = ghost_pose(line, kGhostSampleSeconds * 0.5);
    const auto before = ghost_pose(line, -1.0);
    const auto falling = ghost_pose(line, kGhostSampleSeconds * 1.5);
    const auto after = ghost_pose(line, 99.0);
    c.check(half && std::abs(half->position.x - 0.5f) < 1e-5f &&
                std::abs(glm::angle(half->rotation) - 0.5f) < 1e-4f && before && before->position.x == 0.0f &&
                falling && falling->position.x == 1.0f && after && after->position.x == 9.0f &&
                !ghost_pose(std::span<const GhostSample>{}, 0.0).has_value(),
            "playback interpolates, holds before a cut, and clamps to the first and last sample");

    GhostRecorder long_run;
    long_run.reserve(0);
    long_run.record(kGhostMaxSeconds, glm::vec3{0.0f}, upright);
    const bool full_at_cap = !long_run.overflowed() && long_run.run().samples.size() == kGhostMaxSamples;
    long_run.record(kGhostMaxSeconds + (1.0 / 240.0), glm::vec3{0.0f}, upright); // no sample due, still past the cap
    c.check(full_at_cap && long_run.overflowed() && long_run.run().samples.size() == kGhostMaxSamples,
            "a run of exactly 10 minutes records whole; one tick past the cap marks it overflowed");
    {
        GhostRecorder ten_minutes;
        ten_minutes.reserve(0);
        double clock = 0.0;
        for (int tick = 0; tick < 240 * 600; ++tick) {
            clock += kDt; // summed as Run::tick() does: a hair past 600 s
            ten_minutes.record(clock, glm::vec3{0.0f}, upright);
        }
        ten_minutes.finish(clock, 0);
        c.check(!ten_minutes.overflowed() &&
                    parse_ghost(serialize_ghost(ten_minutes.run(), "level1", 3), "level1", 3).has_value(),
                "a 10-minute run on the summed clock records whole and its file loads");
    }

    recorder.finish(31.0 / 30.0, 1);
    const GhostRun& run = recorder.run();
    const std::vector<std::byte> bytes = serialize_ghost(run, "level1", 3);
    const auto parsed = parse_ghost(bytes, "level1", 3);
    bool same = parsed.has_value() && parsed->seconds == run.seconds && parsed->falls == run.falls &&
                parsed->checkpoint_seconds == run.checkpoint_seconds && parsed->samples.size() == run.samples.size();
    for (std::size_t i = 0; same && i < run.samples.size(); ++i) {
        same = parsed->samples[i].position == run.samples[i].position && parsed->samples[i].cut == run.samples[i].cut &&
               std::abs(glm::dot(parsed->samples[i].rotation, run.samples[i].rotation) - 1.0f) < 1e-6f;
    }
    c.check(same, "a ghost round-trips through its file format");

    const auto with_byte = [&](std::size_t index, std::byte value) {
        std::vector<std::byte> copy = bytes;
        if (index < copy.size()) {
            copy[index] = value;
        }
        return copy;
    };
    const std::vector<std::byte> bad_magic = with_byte(0, std::byte{'X'});
    const std::vector<std::byte> bad_version = with_byte(4, std::byte{9});
    const std::span<const std::byte> short_file = std::span{bytes}.first(bytes.size() - 1);
    std::vector<std::byte> long_file = bytes;
    long_file.push_back(std::byte{0});
    GhostRun broken = run;
    broken.samples[3].position.y = std::numeric_limits<float>::quiet_NaN();
    c.check(!parse_ghost(bad_magic, "level1", 3) && !parse_ghost(bad_version, "level1", 3) &&
                !parse_ghost(bytes, "level2", 3) && !parse_ghost(bytes, "level1", 4) &&
                !parse_ghost(short_file, "level1", 3) && !parse_ghost(long_file, "level1", 3) &&
                !parse_ghost(serialize_ghost(broken, "level1", 3), "level1", 3) &&
                !parse_ghost(std::span<const std::byte>{}, "level1", 3),
            "a ghost file with the wrong magic, version, course or revision, cut short, too long or not a pose is "
            "rejected");

    namespace fs = std::filesystem;
    std::error_code ignored;
    const fs::path root = fs::temp_directory_path() /
                          std::format("taw-ghost-test-{}", std::chrono::steady_clock::now().time_since_epoch().count());
    const fs::path file = root / "ghosts" / "level1.ghost";
    const auto missing = load_ghost_file(file, "level1", 3);
    GhostRun slower = run; // the caller saves only the saved best's run, so the file takes whatever it is given
    slower.seconds = run.seconds + 1.0;
    GhostRun faster = run;
    faster.falls = 0;
    const auto first = save_ghost_file(file, run, "level1", 3);
    const auto again = save_ghost_file(file, slower, "level1", 3);
    const auto replaced = load_ghost_file(file, "level1", 3);
    const auto other_revision = save_ghost_file(file, slower, "level1", 4);
    c.check(missing && !missing->has_value() && first && *first && again && *again && replaced &&
                replaced->has_value() && (*replaced)->seconds == slower.seconds && other_revision && *other_revision,
            "saving a ghost writes the run given (of any earlier revision too); no file loads as none");
    const fs::path unreadable_ghost = root / "ghosts" / "level2.ghost";
    c.check(fs::create_directories(unreadable_ghost, ignored) &&
                !save_ghost_file(unreadable_ghost, run, "level2", 3).has_value() && fs::is_directory(unreadable_ghost),
            "a ghost file that can't be read isn't saved over (it might be a newer build's)");
    const auto older_build = save_ghost_file(file, faster, "level1", 3); // the file is revision 4's now
    const auto still_newer = load_ghost_file(file, "level1", 4);
    c.check(older_build && !*older_build && still_newer && still_newer->has_value(),
            "an older revision's ghost never replaces one recorded on a later revision");
    fs::remove_all(root, ignored);
}

void test_settings(Checker& c)
{
    kiln::log::info("Taw self test: settings");
    const auto defaults = parse_settings("");
    const auto changed =
        parse_settings(serialize_settings({.ghost = false, .rumble = false, .animations = false, .marble = 3}));
    c.check(defaults && defaults->ghost && defaults->rumble && defaults->animations && defaults->marble == 0 && changed &&
                !changed->ghost && !changed->rumble && !changed->animations && changed->marble == 3 &&
                !parse_settings("ghost = 1\n"),
            "the settings read back from their file, with defaults for those a file doesn't have");
    const auto unknown_marble = parse_settings("marble = \"Not one\"\nghost = false\n");
    c.check(unknown_marble && unknown_marble->marble == 0 && !unknown_marble->ghost,
            "a marble this build doesn't know is the first one, and the other settings stay");
}

// The menu's screens and entries, without drawing it (ui.cpp has the mouse and the pixels).
void test_menu_navigation(Checker& c)
{
    kiln::log::info("Taw self test: getting around the menu");

    const std::size_t courses = kCourses.size();
    CourseRevisions menu_revisions{};
    menu_revisions.fill(1u);
    Progress all{menu_revisions};
    for (std::size_t i = 0; i < courses; ++i) {
        (void)all.record_finish(i, 10.0, 0);
    }
    using Kind = Menu::Kind;
    using Screen = Menu::Screen;
    Menu menu;
    menu.open_menu();
    menu.generated().save = MenuGenerated::Save::Possible; // a random course is being played
    // The tabs, and which of them opens: the one that lists the course being played.
    menu.enter_courses(2);
    const bool shipped_tab = menu.screen() == Screen::Courses && menu.selected() == 3;
    menu.change_tab(1);
    const bool second = menu.screen() == Screen::Random;
    menu.change_tab(1);
    const bool third = menu.screen() == Screen::Saved;
    menu.change_tab(1);
    const bool round = menu.screen() == Screen::Courses && menu.selected() == 3;
    menu.change_tab(-1);
    const bool backwards = menu.screen() == Screen::Saved;
    menu.enter(Screen::Settings);
    menu.change_tab(1);
    const bool no_tabs = menu.screen() == Screen::Settings;
    menu.generated().difficulty = 4;
    menu.enter_courses(std::nullopt);
    const bool random_tab = menu.screen() == Screen::Random && menu.activate(courses, all).index == 3;
    menu.generated().saved = {{.name = "a"}, {.name = "b"}};
    menu.generated().playing = 1;
    menu.enter_courses(std::nullopt);
    const bool saved_tab = menu.screen() == Screen::Saved && menu.selected() == 1;
    c.check(shipped_tab && second && third && round && backwards && no_tabs && random_tab && saved_tab,
            "the courses' three tabs go round, and open on the course being played");

    // A locked course can be looked at, not played.
    const Progress fresh{menu_revisions};
    menu.enter_courses(0);
    menu.move(1, courses);
    const bool looked_at = menu.selected() == 2 && menu.activate(courses, fresh).kind == Kind::None &&
                           menu.activate(courses, all).kind == Kind::Course && menu.activate(courses, all).index == 1;
    menu.select(0);
    c.check(looked_at && menu.activate(courses, fresh).kind == Kind::Tutorial,
            "a locked course can be selected but does nothing, and the tutorial above them is always open");

    // The marbles' grid, four across: down and up change row, left and right go through all, a locked one can't be picked.
    menu.enter(Screen::Marbles);
    menu.select(1);
    menu.move(1, courses);
    const bool below = menu.selected() == 5;
    menu.move(1, courses);
    const bool wrapped = menu.selected() == 1;
    menu.move(-1, courses);
    const bool above = menu.selected() == 5;
    menu.select(7);
    menu.move_sideways(1);
    const bool first_again = menu.selected() == 0;
    menu.move_sideways(-1);
    const bool all_free = std::ranges::all_of(menu.marbles(), &MenuMarble::unlocked);
    const bool picks = menu.activate(courses, all).kind == Kind::Marble && menu.activate(courses, all).index == 7;
    menu.marbles()[7].unlocked = false;
    c.check(below && wrapped && above && first_again && all_free && picks && menu.activate(courses, all).kind == Kind::None,
            "the marbles' grid moves by row and by marble, all of them free, and a locked one couldn't be picked");
    menu.marbles()[7].unlocked = true;

    // Deleting asks; moving on, going back and changing tabs all mean no.
    menu.ask_delete();
    const bool not_shipped = !menu.asking();
    menu.enter(Screen::Saved);
    menu.select(0);
    const bool plays = menu.activate(courses, all).kind == Kind::Saved;
    menu.ask_delete();
    const bool asked = menu.asking() && menu.activate(courses, all).kind == Kind::Delete;
    menu.back();
    const bool kept = !menu.asking() && menu.open() && menu.screen() == Screen::Saved;
    menu.ask_delete();
    menu.move(1, courses);
    const bool moved_on = !menu.asking() && menu.activate(courses, all).kind == Kind::Saved;
    menu.ask_delete();
    menu.change_tab(1);
    const bool changed = !menu.asking();
    menu.generated().saved.clear();
    menu.enter(Screen::Saved);
    menu.ask_delete();
    menu.move(1, courses);
    c.check(not_shipped && plays && asked && kept && moved_on && changed && !menu.asking() &&
                menu.activate(courses, all).kind == Kind::None,
            "deleting a saved course asks first, and anything but yes keeps it");

    // Back: from a screen to the main one, on the entry that led there; from the main one, out.
    menu.open_menu();
    menu.move(1, courses);
    menu.move(1, courses);
    menu.enter_courses(3);
    const bool on_current = menu.activate(courses, all).index == 3;
    menu.set_error("an error");
    menu.back();
    const bool back_to_main = menu.open() && menu.screen() == Menu::Screen::Main && menu.error().empty() &&
                              menu.activate(courses, all).kind == Kind::Courses;
    menu.back();
    const bool closed = !menu.open();
    menu.set_error("an error");
    menu.open_keep_error(Screen::Courses);
    const bool shows_error = menu.open() && menu.screen() == Menu::Screen::Courses && !menu.error().empty();
    menu.open_menu();
    c.check(on_current && back_to_main && closed && shows_error && menu.selected() == 0 && menu.error().empty(),
            "the menu goes back a screen at a time, then closes; a failed load opens it on the courses");
}

} // namespace

void saves_tests(Checker& c)
{
    test_progress(c);
    test_ghost(c);
    test_settings(c);
    test_menu_navigation(c);
}

} // namespace taw::tests
