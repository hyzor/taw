#pragma once

// Saved progress (PLAN 10.3e): per-course bests (time, then falls), which courses are finished (unlocking the next),
// the last course played. Human-readable `progress.toml` in the preference directory beside the pipeline cache,
// written atomically (a crash mid-write never loses it). A file that fails to parse is renamed `progress.toml.bad`
// with one warning and the game starts fresh. No preference directory: the game plays as now and saves nothing.
// Each best is saved with its course's revision (the level file's, read at startup: CourseRevisions); one set on
// another revision is dropped on load.
// Course tables this build doesn't ship (written by a newer build) are kept and written back, so an older build
// sharing the file can never drop a newer course's finish by saving (HANDBOOK A-099).

#include "courses.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace taw {

// A best set on a later revision of the course than this build's (a newer build's record): unusable here, so it
// isn't this build's best, but it is kept and written back untouched, so an older build opened on the same profile
// never drops a newer build's record (as UnknownCourse does for whole courses, A-099).
struct NewerBest {
    double seconds = 0.0;
    std::uint32_t falls = 0;
    std::uint32_t revision = 0;
};

struct CourseProgress {
    bool finished = false;
    std::optional<double> best_seconds; // set once finished
    std::uint32_t best_falls = 0;
    std::uint32_t stars = 0; // those taken in a finished run so far, a bit each in the level file's order
    std::optional<NewerBest> newer; // written in place of this build's best while it exists
};

// One course table from a newer build's progress file: this build's catalog has no such course, so the record
// is carried field-for-field (never revision-checked here; the build that owns the course judges it on load)
// and written back by serialize_progress() exactly as a catalog course's table is.
struct UnknownCourse {
    std::string id; // the table's name (a course id this build doesn't ship)
    bool finished = false;
    std::optional<double> best_seconds;
    std::uint32_t best_falls = 0;
    std::optional<std::uint32_t> best_revision; // absent in files from before revisions
    std::uint32_t stars = 0;
};

class Progress {
public:
    static constexpr std::size_t kCourses = taw::kCourses.size();

    // No revisions known (view runs, which never save): a loaded best is kept untouched, as a newer build's is, and a
    // finish sets none.
    Progress() = default;
    // The courses' revisions as this run read them; parsing and saving judge bests against them.
    explicit Progress(const CourseRevisions& revisions) noexcept : revisions_{revisions} {}

    [[nodiscard]] const CourseRevisions& revisions() const noexcept { return revisions_; }
    [[nodiscard]] std::optional<std::uint32_t> revision(std::size_t index) const noexcept { return revisions_[index]; }

    [[nodiscard]] const CourseProgress& course(std::size_t index) const noexcept { return courses_[index]; }
    [[nodiscard]] std::optional<std::size_t> last_course() const noexcept { return last_course_; }
    [[nodiscard]] const std::vector<UnknownCourse>& unknown_courses() const noexcept { return unknown_courses_; }

    // Inserts or replaces the unknown record with this course's id (the save merge's per-course step).
    void put_unknown_course(UnknownCourse course);

    // Course 0 always; course n once course n-1 is finished.
    [[nodiscard]] bool unlocked(std::size_t index) const noexcept
    {
        return index == 0 || courses_[index - 1].finished;
    }

    // Records a finish: finished, and the best when this run beats it (lower time, or equal time with fewer falls).
    // Returns true when it became the new best. A course with no known revision gets no best (it couldn't be saved
    // under the right one).
    bool record_finish(std::size_t index, double seconds, std::uint32_t falls) noexcept;

    // Adds stars taken in a finished run (CourseProgress::stars). Unlike a best they outlive the course's revision: what they
    // earn is never taken back.
    void record_stars(std::size_t index, std::uint32_t stars) noexcept { courses_[index].stars |= stars; }

    // Marks a course finished without a best (a merge of a file whose best was dropped for an old revision).
    void mark_finished(std::size_t index) noexcept { courses_[index].finished = true; }

    // Keeps a newer build's best for course `index` (the save merge): the later revision wins, within one the
    // better best (time, then falls).
    void keep_newer(std::size_t index, const NewerBest& best) noexcept;

    void set_last_course(std::size_t index) noexcept { last_course_ = index; }


    friend std::expected<Progress, std::string> parse_progress(std::string_view text,
                                                               const CourseRevisions& revisions);

private:
    CourseRevisions revisions_{};
    std::array<CourseProgress, kCourses> courses_{};
    std::optional<std::size_t> last_course_;
    std::vector<UnknownCourse> unknown_courses_;
};

// The level file a plain start opens: the last course played, else the first; the tutorial if nothing was ever played
// (`tutorial`: whether it may).
[[nodiscard]] std::string_view starting_level(const Progress& progress, bool tutorial) noexcept;

// The progress file's text (pure): `last_course`, one table per shipped course, then any unknown courses.
[[nodiscard]] std::string serialize_progress(const Progress& progress);

// Parses serialize_progress()'s text. A last_course naming no shipped course is ignored; wrong types in a shipped
// course's table fail. A best whose `best_revision` (1 when absent: files from before revisions) is older than the
// course's revision in `revisions` is dropped; a later one, or any best of a course with no known revision, is kept
// as a NewerBest and written back untouched. Tables for courses this build doesn't ship are kept as UnknownCourses (their well-typed
// fields only; an ill-typed one is skipped, never a parse failure) for serialize_progress() to write back.
[[nodiscard]] std::expected<Progress, std::string> parse_progress(std::string_view text,
                                                                 const CourseRevisions& revisions);

// Loads `path` against `revisions`: a missing file is a fresh start; an unparsable one is renamed path + ".bad" (one
// warning) and fresh.
[[nodiscard]] std::expected<Progress, std::string> load_progress_file(const std::filesystem::path& path,
                                                                      const CourseRevisions& revisions);

// Writes `progress` to `path` atomically (temp file + rename, kiln::write_file_atomic), merged with whatever is
// already there: a second running instance's stale snapshot must not clobber a newer finish (its entry save would
// otherwise relock courses and lose bests), and unknown-course records merge the same way, so no instance's save
// drops a course it doesn't ship. The passed-in progress's last course wins (it just entered it), and its revisions
// judge the file's bests.
// An existing file that can't be read fails the save and is left alone; one that can't be parsed is renamed
// path + ".bad" (one warning) before it is replaced, so nothing it held is lost without a copy. Returns what it wrote:
// the merged progress.
[[nodiscard]] std::expected<Progress, std::string> save_progress_file(const std::filesystem::path& path,
                                                                      const Progress& progress);

} // namespace taw
