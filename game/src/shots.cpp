#include "shots.hpp"

#include <kiln/core/log.hpp>

#include <algorithm>
#include <format>
#include <ranges>
#include <system_error>
#include <vector>

namespace taw {
namespace {

// The .png files directly in `dir`, sorted by name; empty if it doesn't exist.
std::vector<std::filesystem::path> png_files(const std::filesystem::path& dir)
{
    std::vector<std::filesystem::path> files;
    std::error_code error;
    // increment(error), not a range-for: operator++ reports errors by throwing.
    for (std::filesystem::directory_iterator it{dir, error}; !error && it != std::filesystem::directory_iterator{};
         it.increment(error)) {
        if (it->is_regular_file(error) && it->path().extension() == ".png") {
            files.push_back(it->path());
        }
    }
    std::ranges::sort(files);
    return files;
}

} // namespace

std::expected<std::filesystem::path, std::string> start_view_run_directory(const std::filesystem::path& dir)
{
    std::filesystem::path latest = dir / "latest"; // not const: returned, so moved
    const std::filesystem::path previous = dir / "previous";
    std::error_code error;
    // Only directories are rotated: a file (or anything else) by either name is the user's, left alone.
    for (const std::filesystem::path& entry : {latest, previous}) {
        if (std::filesystem::exists(entry, error) && !std::filesystem::is_directory(entry, error)) {
            return std::unexpected(std::format("'{}' is not a directory; move it away", entry.string()));
        }
    }
    if (std::filesystem::exists(previous, error)) {
        for (const std::filesystem::path& file : png_files(previous)) {
            std::filesystem::remove(file, error);
        }
        // remove() deletes only an empty directory: anything else in previous/ stays, and so does the run.
        if (!std::filesystem::remove(previous, error) || error) {
            return std::unexpected(std::format("'{}' can't be replaced ({}); it holds more than screenshots? Move "
                                               "those away",
                                               previous.string(), error.message()));
        }
    }
    if (std::filesystem::exists(latest, error)) {
        std::filesystem::rename(latest, previous, error);
        if (error) {
            return std::unexpected(std::format("Moving '{}' to '{}' failed: {}", latest.string(), previous.string(),
                                               error.message()));
        }
    }
    std::filesystem::create_directories(latest, error);
    if (error) {
        return std::unexpected(std::format("Creating '{}' failed: {}", latest.string(), error.message()));
    }
    return latest;
}

void prune_shots(const std::filesystem::path& dir, std::size_t keep)
{
    const std::vector<std::filesystem::path> files = png_files(dir);
    if (files.size() <= keep) {
        return;
    }
    for (const std::filesystem::path& file : files | std::views::take(files.size() - keep)) {
        std::error_code error;
        if (!std::filesystem::remove(file, error) || error) {
            kiln::log::warn("Screenshots: deleting '{}' failed: {}", file.string(), error.message());
        }
    }
}

std::string view_shot_name(std::size_t index, std::string_view view_name)
{
    // A view's name is free text: keep it a plain file name (no separators, no "..", nothing a filesystem refuses).
    std::string name = std::format("{:02}-", index + 1);
    for (const char c : view_name) {
        const bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' ||
                           c == '_';
        name += plain ? c : '_';
    }
    return name + ".png";
}

std::string manual_shot_name(std::chrono::system_clock::time_point time)
{
    const auto ms = std::chrono::floor<std::chrono::milliseconds>(time);
    const auto seconds = std::chrono::floor<std::chrono::seconds>(ms);
    return std::format("{:%Y%m%d-%H%M%S}-{:03}.png", seconds, (ms - seconds).count());
}

} // namespace taw
