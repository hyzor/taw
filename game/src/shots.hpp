#pragma once

// Where screenshots go (PLAN 10.2i slice 2), bounded so they never pile up: under a root directory (by default
// `screenshots/` in the working directory, the repo root as documented, which .gitignore excludes), a view run
// (`--screenshots`, `--benchmark`) writes <root>/<level>/latest/ and keeps the run before it as previous/; F12 shots
// go to <root>/manual/, newest kMaxManualShots kept; `--screenshot` overwrites <root>/<level>/shot.png. Only .png
// files are ever deleted.

#include <chrono>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <string>
#include <string_view>

namespace taw {

constexpr std::size_t kMaxManualShots = 20;

// Prepares a view run's directory: <dir>/latest becomes <dir>/previous (replacing the old previous/, whose .png
// files are deleted) and an empty <dir>/latest is returned. Fails, deleting nothing else, if previous/ holds other
// files.
[[nodiscard]] std::expected<std::filesystem::path, std::string> start_view_run_directory(
    const std::filesystem::path& dir);

// Deletes the oldest .png files in `dir` (by name: the names are timestamps) until at most `keep` remain.
void prune_shots(const std::filesystem::path& dir, std::size_t keep);

// "01-overview.png": the view's place in the run and its name (characters other than letters, digits, - and _ become
// _).
[[nodiscard]] std::string view_shot_name(std::size_t index, std::string_view view_name);

// "20261215-101530-123.png": the time (UTC) to the millisecond, so names sort by time.
[[nodiscard]] std::string manual_shot_name(std::chrono::system_clock::time_point time);

} // namespace taw
