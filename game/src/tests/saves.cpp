// Self tests: progress, settings and ghosts, and their files.

#include "tests/support.hpp"

#include "course_generator.hpp"
#include "courses.hpp"
#include "ghost.hpp"
#include "marble_look.hpp"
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
    kiln::log::info("Taw self test: saved progress (bests, unlocks, file round trip)");
    // Every course on one revision here; the game reads the real ones from the level files (PLAN 10.9).
    constexpr std::uint32_t kRevision = 3;
    CourseRevisions revs{};
    revs.fill(kRevision);
    const auto parse = [&revs](std::string_view text) { return parse_progress(text, revs); };
    const auto load = [&revs](const std::filesystem::path& path) { return load_progress_file(path, revs); };
    Progress progress{revs};
    c.check(progress.unlocked(0) && !progress.unlocked(1) && !progress.unlocked(2),
            "only the first course starts unlocked");
    c.check(progress.record_finish(0, 41.234, 2) && progress.course(0).finished &&
                progress.course(0).best_seconds.value_or(0.0) == 41.234 && progress.course(0).best_falls == 2,
            "a first finish records the best");
    c.check(progress.unlocked(1) && !progress.unlocked(2), "finishing a course unlocks the next");
    c.check(!progress.record_finish(0, 42.0, 0) && progress.course(0).best_falls == 2,
            "a slower finish doesn't replace the best");
    c.check(!progress.record_finish(0, 41.234, 3) && progress.course(0).best_falls == 2,
            "an equal time with more falls doesn't replace the best");
    c.check(progress.record_finish(0, 41.234, 1) && progress.course(0).best_falls == 1,
            "an equal time with fewer falls does");
    c.check(progress.record_finish(0, 40.0, 9) && progress.course(0).best_falls == 9,
            "a faster time at any falls does");

    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() /
                          std::format("taw-progress-test-{}", std::chrono::steady_clock::now().time_since_epoch().count());
    std::error_code ignored;
    if (!fs::create_directory(root, ignored) || ignored) {
        c.check(false, "progress test fixture directory claimed");
        return;
    }
    const fs::path file = root / "progress.toml";
    (void)progress.record_finish(1, 55.5, 0);
    progress.set_last_course(1);
    const bool saved = save_progress_file(file, progress).has_value();
    auto loaded = load(file);
    const bool round_trip = saved && loaded && loaded->course(0).best_falls == 9 && loaded->course(0).finished &&
                            loaded->course(1).best_seconds.value_or(0.0) == 55.5 &&
                            loaded->last_course().value_or(99) == 1 && loaded->unlocked(2);
    c.check(round_trip, "progress round-trips through progress.toml (bests, unlocks, last course)");

    Progress precise{revs};
    (void)precise.record_finish(0, 241.0 / 240.0, 5);
    const fs::path precise_file = root / "precise.toml";
    auto precise_loaded = save_progress_file(precise_file, precise) ? load(precise_file) : std::unexpected(std::string{"save failed"});
    c.check(precise_loaded && precise_loaded->record_finish(0, 241.0 / 240.0, 4),
            "a non-millisecond-aligned best round-trips exactly (equal time, fewer falls still wins after reload)");

    const fs::path missing = root / "absent" / "progress.toml";
    auto fresh = load(missing);
    c.check(fresh && !fresh->course(0).finished && !fresh->last_course().has_value(),
            "a missing progress file starts fresh");

    const fs::path corrupt = root / "corrupt.toml";
    { std::ofstream{corrupt} << "this is not [valid toml"; }
    auto recovered = load(corrupt);
    c.check(recovered && !fs::exists(corrupt) && fs::exists(fs::path{corrupt.string() + ".bad"}),
            "an unparsable progress file is renamed .bad and starts fresh");

    const fs::path no_dir = root / "nope" / "progress.toml";
    c.check(!save_progress_file(no_dir, progress).has_value(), "saving into a missing directory fails cleanly");

    // Whole-number seconds stay a TOML float ("40.0", not "40"), even past int64's range.
    Progress whole{revs};
    (void)whole.record_finish(0, 40.0, 0);
    (void)whole.record_finish(1, 1.2345678901234567e19, 0);
    auto whole_parsed = parse(serialize_progress(whole));
    c.check(whole_parsed && whole_parsed->course(0).best_seconds.value_or(0.0) == 40.0 &&
                whole_parsed->course(1).best_seconds.value_or(0.0) == 1.2345678901234567e19,
            "whole-number best times serialize as floats and round-trip");

    // Two instances: B's stale snapshot (saved on course entry) must not clobber A's newer finish.
    const fs::path shared = root / "shared.toml";
    Progress instance_a{revs};
    (void)instance_a.record_finish(0, 40.0, 1);
    instance_a.set_last_course(0);
    Progress instance_b{revs}; // started before A finished: nothing recorded
    instance_b.set_last_course(0);
    const bool both_saved = save_progress_file(shared, instance_a).has_value() &&
                            save_progress_file(shared, instance_b).has_value();
    auto merged_loaded = load(shared);
    c.check(both_saved && merged_loaded && merged_loaded->course(0).finished &&
                merged_loaded->course(0).best_seconds.value_or(0.0) == 40.0 &&
                merged_loaded->last_course().value_or(99) == 0,
            "a stale instance's save merges instead of clobbering a newer finish");

    // Course revisions: a best counts only on the layout it was set on (the level file's `revision`).
    const std::uint32_t revision = kRevision;
    const auto course0 = [&](std::string_view extra) {
        return parse(std::format("[{}]\nfinished = true\nbest_seconds = 30.0\nbest_falls = 1\n{}",
                                          kCourses[0].id, extra));
    };
    c.check(serialize_progress(whole).find(std::format("best_revision = {}", revision)) != std::string::npos,
            "a best is saved with its course's revision");
    auto same = course0(std::format("best_revision = {}\n", revision));
    c.check(same && same->course(0).best_seconds.value_or(0.0) == 30.0 && same->course(0).best_falls == 1,
            "a best from the course's revision is kept");
    auto stale = course0(std::format("best_revision = {}\n", revision + 1));
    c.check(stale && stale->course(0).finished && !stale->course(0).best_seconds.has_value() &&
                stale->course(0).best_falls == 0 && stale->unlocked(1),
            "a best from another revision is dropped; the course stays finished and the next unlocked");
    // A newer build's best (a later revision) isn't this build's, but rides back out untouched (G-108's wipe must
    // not let an older build destroy records set after it).
    Progress older = stale.value_or(Progress{revs});
    (void)older.record_finish(0, 20.0, 0); // this build's own, faster best on its older layout
    const std::string written_back = serialize_progress(older);
    c.check(stale->course(0).newer.has_value() && stale->course(0).newer.value_or(NewerBest{}).revision == revision + 1 &&
                written_back.find(std::format("best_seconds = 30.0\nbest_falls = 1\nbest_revision = {}", revision + 1)) !=
                    std::string::npos &&
                written_back.find("best_seconds = 20.0") == std::string::npos,
            "a best from a later revision is kept and written back in place of this build's own");
    auto older_revision = course0(std::format("best_revision = {}\n", revision - 1));
    c.check(revision < 2 || (older_revision && !older_revision->course(0).newer.has_value() &&
                             !older_revision->course(0).best_seconds.has_value()),
            "a best from an earlier revision is dropped, not kept");
    auto legacy = course0("");
    c.check(legacy && legacy->course(0).best_seconds.has_value() == (revision == 1),
            "a best without a revision counts as revision 1");
    c.check(!course0("best_revision = 0\n") && !course0("best_revision = \"2\"\n"),
            "a best_revision that isn't a positive integer fails to parse");
    // toml++'s value<T>() converts across types; progress keys take only their own (best_seconds: any number).
    c.check(!course0("best_revision = true\n") && !course0("best_revision = 1.0\n"),
            "best_revision rejects a boolean and a float");
    const auto keys = [&](std::string_view body) {
        return parse(std::format("[{}]\n{}", kCourses[0].id, body));
    };
    c.check(!keys("best_seconds = 30.0\nbest_falls = true\n") && !keys("best_seconds = 30.0\nbest_falls = 1.0\n"),
            "best_falls rejects a boolean and a float");
    c.check(!keys("finished = 1\n") && !keys("best_seconds = true\n"),
            "finished rejects an integer, best_seconds a boolean");
    auto integer_seconds = keys(std::format("best_seconds = 40\nbest_falls = 2\nbest_revision = {}\n", revision));
    c.check(integer_seconds && integer_seconds->course(0).best_seconds.value_or(0.0) == 40.0 &&
                integer_seconds->course(0).best_falls == 2,
            "an integer best_seconds still reads as a time");

    // A course whose level file didn't load has no revision: its best is kept untouched and written back.
    CourseRevisions unknown_revs = revs;
    unknown_revs[0].reset();
    auto unjudged = parse_progress(std::format("[{}]\nfinished = true\nbest_seconds = 30.0\nbest_falls = 1\n"
                                               "best_revision = 2\n",
                                               kCourses[0].id),
                                   unknown_revs);
    c.check(unjudged && unjudged->course(0).finished && !unjudged->course(0).best_seconds.has_value() &&
                unjudged->course(0).newer.has_value() &&
                serialize_progress(*unjudged).find("best_seconds = 30.0\nbest_falls = 1\nbest_revision = 2") !=
                    std::string::npos,
            "a best on a course with no known revision is kept and written back untouched");

    Progress unknown_progress{unknown_revs};
    c.check(!unknown_progress.record_finish(0, 25.0, 0) && unknown_progress.course(0).finished &&
                !unknown_progress.course(0).best_seconds.has_value() && unknown_progress.unlocked(1) &&
                serialize_progress(unknown_progress).find("best_seconds") == std::string::npos,
            "a finish on a course with no known revision counts as finished but sets and saves no best");

    // A file whose best was dropped still unlocks: a stale instance's save keeps the course finished.
    const fs::path cleared = root / "cleared.toml";
    { std::ofstream{cleared} << std::format("[{}]\nfinished = true\nbest_seconds = 30.0\nbest_falls = 0\n"
                                            "best_revision = {}\n", kCourses[0].id, revision + 1); }
    auto cleared_saved = save_progress_file(cleared, Progress{revs}) ? load(cleared)
                                                                 : std::unexpected(std::string{"save failed"});
    c.check(cleared_saved && cleared_saved->course(0).finished && !cleared_saved->course(0).best_seconds.has_value(),
            "merging a file whose best was dropped keeps the course finished");

    // Unknown courses (tables a newer build wrote for courses this build doesn't ship) are kept and written
    // back, so an older build saving this file never drops a newer course's finish (A-099).
    const auto unknown_named = [](const Progress& parsed_progress,
                                  std::string_view id) -> const UnknownCourse* {
        for (const UnknownCourse& unknown : parsed_progress.unknown_courses()) {
            if (unknown.id == id) {
                return &unknown;
            }
        }
        return nullptr;
    };
    auto future = parse("[level9]\nfinished = true\nbest_seconds = 42.25\nbest_falls = 2\n"
                                 "best_revision = 3\n");
    const UnknownCourse* kept = future ? unknown_named(*future, "level9") : nullptr;
    c.check(kept && kept->finished && kept->best_seconds.value_or(0.0) == 42.25 && kept->best_falls == 2 &&
                kept->best_revision.value_or(0) == 3,
            "an unknown course table is kept with its finish and best");
    auto future_round = future ? parse(serialize_progress(*future))
                               : std::unexpected(std::string{"parse failed"});
    const UnknownCourse* round = future_round ? unknown_named(*future_round, "level9") : nullptr;
    c.check(round && round->best_seconds.value_or(0.0) == 42.25 && round->best_revision.value_or(0) == 3,
            "an unknown course survives a serialize round-trip");
    auto future_ill = parse("[level9]\nfinished = 1\nbest_seconds = \"soon\"\n");
    const UnknownCourse* ill = future_ill ? unknown_named(*future_ill, "level9") : nullptr;
    c.check(ill && !ill->finished && !ill->best_seconds.has_value(),
            "an unknown course's ill-typed fields are skipped, never a parse failure");

    // The downgrade save: this instance's memory holds no level9 (as an older build's wouldn't); the file does.
    const fs::path downgrade = root / "downgrade.toml";
    { std::ofstream{downgrade} << "[level9]\nfinished = true\nbest_seconds = 42.25\nbest_falls = 2\nbest_revision = 3\n"; }
    Progress stale_instance{revs};
    stale_instance.set_last_course(0);
    auto downgrade_loaded = save_progress_file(downgrade, stale_instance) ? load(downgrade)
                                                                          : std::unexpected(std::string{"save failed"});
    const UnknownCourse* survived = downgrade_loaded ? unknown_named(*downgrade_loaded, "level9") : nullptr;
    c.check(survived && survived->best_seconds.value_or(0.0) == 42.25 &&
                downgrade_loaded->last_course().value_or(99) == 0,
            "saving from an instance without the unknown course preserves its record");

    // Unknown records merge by the better-best rule, both ways.
    auto mine = parse("[level9]\nfinished = true\nbest_seconds = 50.0\nbest_falls = 0\nbest_revision = 3\n");
    auto merged_down = (mine && save_progress_file(downgrade, *mine).has_value()) ? load(downgrade)
                                                                                  : std::unexpected(std::string{"save failed"});
    const UnknownCourse* down = merged_down ? unknown_named(*merged_down, "level9") : nullptr;
    c.check(down && down->best_seconds.value_or(0.0) == 42.25,
            "the file's better unknown best wins the merge");
    auto mine_better = parse("[level9]\nfinished = true\nbest_seconds = 30.0\nbest_falls = 4\nbest_revision = 3\n");
    auto merged_up = (mine_better && save_progress_file(downgrade, *mine_better).has_value())
                         ? load(downgrade)
                         : std::unexpected(std::string{"save failed"});
    const UnknownCourse* up = merged_up ? unknown_named(*merged_up, "level9") : nullptr;
    c.check(up && up->best_seconds.value_or(0.0) == 30.0 && up->best_falls == 4,
            "this instance's better unknown best wins the merge");

    // Across revisions bests are incomparable (the owning build drops a mismatched one on load), so the disk
    // record stands however fast a stale snapshot's obsolete-layout time looks.
    const fs::path revisions = root / "revisions.toml";
    { std::ofstream{revisions} << "[level9]\nfinished = true\nbest_seconds = 30.0\nbest_falls = 0\nbest_revision = 2\n"; }
    auto stale_rev = parse("[level9]\nfinished = true\nbest_seconds = 10.0\nbest_falls = 0\nbest_revision = 1\n");
    auto merged_rev = (stale_rev && save_progress_file(revisions, *stale_rev).has_value()) ? load(revisions)
                                                                                          : std::unexpected(std::string{"save failed"});
    const UnknownCourse* across = merged_rev ? unknown_named(*merged_rev, "level9") : nullptr;
    c.check(across && across->best_seconds.value_or(0.0) == 30.0 && across->best_revision.value_or(0) == 2,
            "across revisions the disk record stands; a stale faster obsolete best does not replace it");

    // A well-typed best_falls with no time is still part of the unknown record.
    auto falls_only = parse("[level9]\nfinished = true\nbest_falls = 7\n");
    auto falls_round = falls_only ? parse(serialize_progress(*falls_only))
                                  : std::unexpected(std::string{"parse failed"});
    const UnknownCourse* falls_only_kept = falls_round ? unknown_named(*falls_round, "level9") : nullptr;
    c.check(falls_only_kept && falls_only_kept->best_falls == 7 && !falls_only_kept->best_seconds.has_value(),
            "an unknown course's best_falls survives a round-trip without a best time");

    // A save whose serialized form would pass the read limit fails instead of writing an unreadable file.
    std::string many;
    for (int i = 0; i < 30000; ++i) {
        many += std::format("[u{}]\nfinished = true\n", i);
    }
    auto crowded = parse(many);
    const fs::path crowded_file = root / "crowded.toml";
    const std::string sentinel = std::format("[{}]\nfinished = true\n", kCourses[0].id);
    { std::ofstream{crowded_file} << sentinel; }
    const bool crowded_saved = crowded && save_progress_file(crowded_file, *crowded).has_value();
    std::string after;
    if (std::ifstream in{crowded_file}; in) {
        after.assign(std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{});
    }
    c.check(crowded && !crowded_saved && after == sentinel,
            "a save serializing past the read limit fails and leaves the previous file alone");

    // A save never destroys a file it couldn't merge: an unparsable one is backed up first, an unreadable one kept.
    const fs::path strict = root / "strict.toml";
    const fs::path strict_bad = fs::path{strict.string() + ".bad"};
    const std::string rejected = std::format("[{}]\nfinished = true\nbest_seconds = 30.0\nbest_falls = 1.0\n",
                                             kCourses[0].id);
    { std::ofstream{strict} << rejected; }
    Progress fresh_session{revs};
    (void)fresh_session.record_finish(1, 50.0, 0);
    const bool strict_saved = save_progress_file(strict, fresh_session).has_value();
    auto strict_loaded = load(strict);
    std::string backup;
    if (std::ifstream in{strict_bad}; in) {
        backup.assign(std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{});
    }
    c.check(strict_saved && backup == rejected && strict_loaded &&
                strict_loaded->course(1).best_seconds.value_or(0.0) == 50.0,
            "saving over an unparsable file backs it up as .bad first, then writes the new progress");
    const fs::path unreadable = root / "unreadable.toml";
    c.check(fs::create_directory(unreadable, ignored) && !save_progress_file(unreadable, fresh_session).has_value() &&
                fs::is_directory(unreadable),
            "saving over a file that can't be read fails and leaves it alone");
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
    long_run.restart(0);
    c.check(!long_run.overflowed() && long_run.run().samples.empty() &&
                long_run.run().samples.capacity() >= kGhostMaxSamples,
            "restart empties the recording and keeps its capacity");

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
    // The save merge keeps a newer build's best that this session never loaded.
    const fs::path progress_file = root / "progress.toml";
    {
        std::ofstream{progress_file} << std::format("[{}]\nfinished = true\nbest_seconds = 30.0\nbest_falls = 1\n"
                                                    "best_revision = {}\n",
                                                    kCourses[0].id, 4);
    }
    CourseRevisions revs{};
    revs.fill(3u);
    const bool merged_saved = save_progress_file(progress_file, Progress{revs}).has_value();
    const auto merged = load_progress_file(progress_file, revs);
    c.check(merged_saved && merged && merged->course(0).newer.has_value() &&
                merged->course(0).newer.value_or(NewerBest{}).seconds == 30.0 && merged->course(0).finished,
            "saving progress keeps a newer build's best from the file");
    fs::remove_all(root, ignored);

    Settings settings;
    c.check(settings.ghost && settings.rumble, "the ghost and rumble are on by default");
    settings.ghost = false;
    const auto reread = parse_settings(serialize_settings(settings));
    c.check(reread && !reread->ghost && !parse_settings("ghost = 1\n") && parse_settings("")->ghost &&
                parse_progress("ghost = false\n", revs).has_value(),
            "the ghost setting round-trips through settings.toml and must be a boolean (progress ignores it)");
    const auto rumble_off = parse_settings(serialize_settings({.rumble = false}));
    c.check(rumble_off && !rumble_off->rumble && rumble_off->ghost && !parse_settings("rumble = \"no\"\n") &&
                parse_settings("ghost = false\n")->rumble,
            "so does the rumble setting; a file from before it leaves rumble on");
    const auto still = parse_settings(serialize_settings({.animations = false}));
    c.check(still && !still->animations && still->rumble && parse_settings("rumble = true\n")->animations,
            "so does the animations setting, on by default");
    bool marbles_kept = true;
    for (std::size_t i = 0; i < kNamedMarbles.size(); ++i) {
        const auto picked = parse_settings(serialize_settings({.marble = i}));
        marbles_kept = marbles_kept && picked && picked->marble == i;
    }
    const auto unknown_marble = parse_settings("marble = \"Not one\"\nghost = false\n");
    c.check(marbles_kept && unknown_marble && unknown_marble->marble == 0 && !unknown_marble->ghost &&
                !parse_settings("marble = 3\n") && parse_settings("")->marble == 0,
            "the marble picked is kept by its name; an unknown name is the first marble");

    const std::size_t courses = kCourses.size();
    CourseRevisions menu_revisions{};
    menu_revisions.fill(1u);
    Progress all{menu_revisions};
    for (std::size_t i = 0; i < courses; ++i) {
        (void)all.record_finish(i, 10.0, 0);
    }
    // Every entry of the screen shown, once round from its first.
    const auto kinds = [&](Menu& menu) {
        std::vector<Menu::Kind> found;
        do {
            found.push_back(menu.activate(courses, all).kind);
            menu.move(1, courses);
        } while (menu.selected() != 0 && found.size() < 100);
        return found;
    };
    using Kind = Menu::Kind;
    using Screen = Menu::Screen;
    Menu menu;
    menu.open_menu();
    const bool main_list = kinds(menu) == std::vector{Kind::Resume, Kind::Restart, Kind::Courses, Kind::Marbles,
                                                      Kind::Settings, Kind::Quit};
    menu.enter(Screen::Settings);
    const bool settings_list = kinds(menu) == std::vector{Kind::Ghost, Kind::Rumble, Kind::Animations};
    menu.enter_courses(0);
    const bool courses_list = kinds(menu) == std::vector<Kind>(courses, Kind::Course);
    menu.enter(Screen::Random);
    menu.select(0);
    std::vector<Kind> random_kinds(kMaxCourseDifficulty, Kind::Random);
    const bool random_list = kinds(menu) == random_kinds; // nothing to save: skipped
    menu.generated().save = MenuGenerated::Save::Possible;
    random_kinds.push_back(Kind::Save);
    const bool with_save = kinds(menu) == random_kinds;
    c.check(main_list && settings_list && courses_list && random_list && with_save,
            "each of the menu's screens lists its entries, saving only while there is something to save");

    // The tabs, and which of them opens: the one that lists the course being played.
    menu.enter_courses(2);
    const bool shipped_tab = menu.screen() == Screen::Courses && menu.selected() == 2;
    menu.change_tab(1);
    const bool second = menu.screen() == Screen::Random;
    menu.change_tab(1);
    const bool third = menu.screen() == Screen::Saved;
    menu.change_tab(1);
    const bool round = menu.screen() == Screen::Courses && menu.selected() == 2;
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
    c.check(menu.selected() == 1 && menu.activate(courses, fresh).kind == Kind::None &&
                menu.activate(courses, all).kind == Kind::Course,
            "a locked course can be selected but does nothing");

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
}

} // namespace taw::tests
