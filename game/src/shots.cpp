#include "shots.hpp"

#include <kiln/core/log.hpp>

#include <algorithm>
#include <format>
#include <ranges>
#include <system_error>
#include <vector>

namespace taw {
namespace {

namespace fs = std::filesystem;

[[nodiscard]] constexpr bool is_digit(char c) noexcept
{
    return c >= '0' && c <= '9';
}

[[nodiscard]] constexpr bool is_plain(char c) noexcept
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || is_digit(c) || c == '-' || c == '_';
}

// Free text as a plain name component: no separators, no "..", nothing a filesystem refuses, a bounded length.
[[nodiscard]] std::string plain_name(std::string_view text)
{
    std::string name;
    for (const char c : text | std::views::take(kMaxShotNameChars)) {
        name += is_plain(c) ? c : '_';
    }
    return name;
}

struct Entry {
    fs::path path;
    bool regular_file = false; // not following links: a link is never one
};

// Everything directly in `dir` (sorted by name), or nothing when it can't be read completely.
[[nodiscard]] std::expected<std::vector<Entry>, std::error_code> list_directory(const fs::path& dir)
{
    std::vector<Entry> entries;
    std::error_code error;
    // increment(error), not a range-for: operator++ reports errors by throwing.
    for (fs::directory_iterator it{dir, error}; !error && it != fs::directory_iterator{}; it.increment(error)) {
        const fs::file_status status = it->symlink_status(error);
        if (error) {
            break;
        }
        entries.push_back({.path = it->path(), .regular_file = fs::is_regular_file(status)});
    }
    if (error) {
        return std::unexpected(error);
    }
    std::ranges::sort(entries, {}, &Entry::path);
    return entries;
}

} // namespace

std::expected<fs::path, std::string> start_view_run_directory(const fs::path& dir)
{
    fs::path latest = dir / "latest"; // not const: returned, so moved
    const fs::path previous = dir / "previous";
    std::error_code error;
    // Only real directories are rotated: a file or a link by either name is the user's (a link's target might hold
    // anything), left alone.
    for (const fs::path& entry : {latest, previous}) {
        const fs::file_status status = fs::symlink_status(entry, error);
        if (fs::exists(status) && !fs::is_directory(status)) {
            return std::unexpected(std::format("'{}' is not a directory (a file or a link); move it away", entry.string()));
        }
    }
    if (fs::exists(previous, error)) {
        // Decide before deleting anything: previous/ goes only when it holds nothing but this game's view shots.
        auto entries = list_directory(previous);
        if (!entries) {
            return std::unexpected(std::format("Reading '{}' failed: {}", previous.string(), entries.error().message()));
        }
        const auto foreign = std::ranges::find_if(entries.value(), [](const Entry& entry) {
            return !entry.regular_file || !is_view_shot_name(entry.path.filename().string());
        });
        if (foreign != entries->end()) {
            return std::unexpected(std::format("'{}' holds '{}', which isn't a screenshot of a view run; move it away",
                                               previous.string(), foreign->path.filename().string()));
        }
        for (const Entry& entry : *entries) {
            fs::remove(entry.path, error);
        }
        if (!fs::remove(previous, error) || error) {
            return std::unexpected(std::format("Replacing '{}' failed: {}", previous.string(), error.message()));
        }
    }
    if (fs::exists(latest, error)) {
        fs::rename(latest, previous, error);
        if (error) {
            return std::unexpected(std::format("Moving '{}' to '{}' failed: {}", latest.string(), previous.string(),
                                               error.message()));
        }
    }
    fs::create_directories(latest, error);
    if (error) {
        return std::unexpected(std::format("Creating '{}' failed: {}", latest.string(), error.message()));
    }
    return latest;
}

void prune_shots(const fs::path& dir, std::size_t keep)
{
    auto entries = list_directory(dir);
    if (!entries) {
        kiln::log::warn("Screenshots: reading '{}' failed: {}", dir.string(), entries.error().message());
        return;
    }
    std::vector<fs::path> shots;
    for (const Entry& entry : *entries) {
        if (entry.regular_file && is_manual_shot_name(entry.path.filename().string())) {
            shots.push_back(entry.path);
        }
    }
    if (shots.size() <= keep) {
        return;
    }
    for (const fs::path& file : shots | std::views::take(shots.size() - keep)) {
        std::error_code error;
        if (!fs::remove(file, error) || error) {
            kiln::log::warn("Screenshots: deleting '{}' failed: {}", file.string(), error.message());
        }
    }
}

std::string shot_directory_name(std::string_view level_stem)
{
    // Dots aren't plain, so "." and ".." can't come out; an empty stem gets a name.
    std::string name = plain_name(level_stem);
    return name.empty() ? std::string{"level"} : name;
}

std::string view_shot_name(std::size_t index, std::string_view view_name)
{
    return std::format("{:02}-{}.png", index + 1, plain_name(view_name));
}

bool is_view_shot_name(std::string_view name) noexcept
{
    // "NN-<1 to kMaxShotNameChars plain characters>.png"
    constexpr std::string_view kExtension = ".png";
    if (name.size() < 3 + 1 + kExtension.size() || !name.ends_with(kExtension) || !is_digit(name[0]) ||
        !is_digit(name[1]) || name[2] != '-') {
        return false;
    }
    const std::string_view text = name.substr(3, name.size() - 3 - kExtension.size());
    return text.size() <= kMaxShotNameChars && std::ranges::all_of(text, is_plain);
}

std::string manual_shot_name(std::chrono::system_clock::time_point time)
{
    const auto ms = std::chrono::floor<std::chrono::milliseconds>(time);
    const auto seconds = std::chrono::floor<std::chrono::seconds>(ms);
    return std::format("{:%Y%m%d-%H%M%S}-{:03}.png", seconds, (ms - seconds).count());
}

bool is_manual_shot_name(std::string_view name) noexcept
{
    // "YYYYMMDD-HHMMSS-mmm.png"
    constexpr std::string_view kPattern = "00000000-000000-000.png";
    if (name.size() != kPattern.size()) {
        return false;
    }
    for (std::size_t i = 0; i < name.size(); ++i) {
        if (kPattern[i] == '0' ? !is_digit(name[i]) : name[i] != kPattern[i]) {
            return false;
        }
    }
    return true;
}

} // namespace taw
