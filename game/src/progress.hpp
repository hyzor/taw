#pragma once

// Saved progress (PLAN 10.3e): per-course bests (time, then falls), which courses are finished (unlocking the next),
// and the last course played. Human-readable `progress.toml` in the preference directory beside the pipeline cache,
// written atomically (a crash mid-write never loses it). A file that fails to parse is renamed `progress.toml.bad`
// with one warning and the game starts fresh. No preference directory: the game plays as now and saves nothing.
// Each best is saved with its course's revision (courses.hpp); one set on another revision is dropped on load.

#include "courses.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

namespace taw {

struct CourseProgress {
    bool finished = false;
    std::optional<double> best_seconds; // set once finished
    std::uint32_t best_falls = 0;
};

class Progress {
public:
    static constexpr std::size_t kCourses = taw::kCourses.size();

    [[nodiscard]] const CourseProgress& course(std::size_t index) const noexcept { return courses_[index]; }
    [[nodiscard]] std::optional<std::size_t> last_course() const noexcept { return last_course_; }

    // Course 0 always; course n once course n-1 is finished.
    [[nodiscard]] bool unlocked(std::size_t index) const noexcept
    {
        return index == 0 || courses_[index - 1].finished;
    }

    // Records a finish: finished, and the best when this run beats it (lower time, or equal time with fewer falls).
    // Returns true when it became the new best.
    bool record_finish(std::size_t index, double seconds, std::uint32_t falls) noexcept;

    // Marks a course finished without a best (a merge of a file whose best was dropped for an old revision).
    void mark_finished(std::size_t index) noexcept { courses_[index].finished = true; }

    void set_last_course(std::size_t index) noexcept { last_course_ = index; }

    friend std::expected<Progress, std::string> parse_progress(std::string_view text);

private:
    std::array<CourseProgress, kCourses> courses_{};
    std::optional<std::size_t> last_course_;
};

// The progress file's text (pure): `last_course` plus one table per course.
[[nodiscard]] std::string serialize_progress(const Progress& progress);

// Parses serialize_progress()'s text. Unknown courses and a last_course naming none are ignored; wrong types fail.
// A best whose `best_revision` (1 when absent: files from before revisions) isn't the course's revision is dropped.
[[nodiscard]] std::expected<Progress, std::string> parse_progress(std::string_view text);

// Loads `path`: a missing file is a fresh start; an unparsable one is renamed path + ".bad" (one warning) and fresh.
[[nodiscard]] std::expected<Progress, std::string> load_progress_file(const std::filesystem::path& path);

// Writes `progress` to `path` atomically (temp file + rename, kiln::write_file_atomic), merged with whatever is
// already there: a second running instance's stale snapshot must not clobber a newer finish (its entry save would
// otherwise relock courses and lose bests). The passed-in progress's last course wins (it just entered it).
// An existing file that can't be read fails the save and is left alone; one that can't be parsed is renamed
// path + ".bad" (one warning) before it is replaced, so nothing it held is lost without a copy.
[[nodiscard]] std::expected<void, std::string> save_progress_file(const std::filesystem::path& path,
                                                                  const Progress& progress);

} // namespace taw
