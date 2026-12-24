#pragma once

// Generated courses on disk (PLAN Step 15): each is written as an ordinary level file and loaded from it, so switching
// courses, `--level` and the pose log treat it like any other. They are temporary: only the newest few are kept.

#include "course_generator.hpp"

#include <cstddef>
#include <expected>
#include <filesystem>
#include <string>
#include <string_view>

namespace taw {

inline constexpr std::size_t kGeneratedCoursesKept = 10;

// "random-3-48213.toml".
[[nodiscard]] std::string generated_file_name(const CourseRecipe& recipe);
// Whether `name` is shaped like one: the only files ever deleted from the directory.
[[nodiscard]] bool is_generated_file_name(std::string_view name);

// Generates `recipe`'s course into `directory` (created if missing), deletes the oldest generated files beyond
// kGeneratedCoursesKept, and returns the new file's path.
[[nodiscard]] std::expected<std::filesystem::path, std::string>
write_generated_course(const std::filesystem::path& directory, const CourseRecipe& recipe);

// "Save course": copies the generated file `course` into `directory` (created if missing), which is never cleaned up, and
// returns the copy's path. One already there is never overwritten.
[[nodiscard]] std::expected<std::filesystem::path, std::string> keep_course(const std::filesystem::path& course,
                                                                          const std::filesystem::path& directory);

} // namespace taw
