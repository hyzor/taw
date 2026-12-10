#pragma once

// Whole-file reads and atomic whole-file writes, for load-time data (shaders, caches, settings).

#include <cstddef>
#include <expected>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace kiln {

[[nodiscard]] std::expected<std::vector<std::byte>, std::string> read_file(const std::filesystem::path& path);

// Writes to "<path>.tmp", then renames it over `path`, so readers never see a partially written file.
[[nodiscard]] std::expected<void, std::string> write_file_atomic(const std::filesystem::path& path,
                                                                 std::span<const std::byte> data);

} // namespace kiln
