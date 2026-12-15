#pragma once

// Where screenshots go (PLAN 10.2i slice 2), bounded so they never pile up: under a root directory (by default
// `screenshots/` in the working directory, the repo root as documented, which .gitignore excludes), a view run
// (`--screenshots`, `--benchmark`) writes <root>/<level>/latest/ and keeps the run before it as previous/; F12 shots
// go to <root>/manual/, newest kMaxManualShots kept; `--screenshot` overwrites <root>/<level>/shot.png. Only files
// named as the game names them are ever deleted; anything else in the way stops a run or refuses a save instead.
// One run per level and root at a time: two at once would rotate each other's directories.

#include <chrono>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <string>
#include <string_view>

namespace taw {

constexpr std::size_t kMaxManualShots = 20;
// The free-text part of a file or directory name, kept well under every filesystem's 255-byte component limit.
constexpr std::size_t kMaxShotNameChars = 64;

// Whether `path` itself is a symbolic link (its target is not followed): the game never writes into or deletes
// through one, so a linked level, latest/, previous/ or manual/ directory is left alone.
[[nodiscard]] bool is_link(const std::filesystem::path& path);

// Prepares a view run's directory: <dir>/latest becomes <dir>/previous (replacing the old previous/, whose view shots
// are deleted) and an empty <dir>/latest is returned. Fails before deleting anything if <dir> or either of them is
// a link or not a directory, or if previous/ holds anything but view shots and their atomic-writer leftovers.
[[nodiscard]] std::expected<std::filesystem::path, std::string> start_view_run_directory(
    const std::filesystem::path& dir);

// Deletes the oldest F12 shots in `dir` (manual_shot_name()s, by name: they are timestamps) until at most `keep`
// remain. Other files are left alone (atomic-writer temporaries included: another session may still be writing
// one), as is everything when `dir` itself is a link.

// Removes leftover atomic temporaries of shot.png in a level directory (an interrupted --screenshot save), leaving
// everything else alone. Called when a --screenshot run starts, under the one-run-per-level-and-root rule above.
void remove_one_shot_temporaries(const std::filesystem::path& dir);
void prune_shots(const std::filesystem::path& dir, std::size_t keep);

// "benchmark": a level's file stem as a plain directory name (as view_shot_name() keeps view names), never "." or "..".
[[nodiscard]] std::string shot_directory_name(std::string_view level_stem);

// "01-overview.png": the view's place in the run and its name (characters other than letters, digits, - and _ become
// _; at most kMaxShotNameChars of it).
[[nodiscard]] std::string view_shot_name(std::size_t index, std::string_view view_name);
[[nodiscard]] bool is_view_shot_name(std::string_view file_name) noexcept;

// "20261215-101530-123.png": the time (UTC) to the millisecond, so names sort by time.
[[nodiscard]] std::string manual_shot_name(std::chrono::system_clock::time_point time);
[[nodiscard]] bool is_manual_shot_name(std::string_view file_name) noexcept;

} // namespace taw
