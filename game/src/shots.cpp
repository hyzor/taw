#include "shots.hpp"

#include <kiln/core/log.hpp>
#include <kiln/platform/platform.hpp>

#include <algorithm>
#include <format>
#include <optional>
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

// The base name of an atomic writer's leftover temporary ("<base>.<16 hex>.tmp": kiln::write_file_atomic, a save
// interrupted before its rename), or nothing when `name` is not shaped like one. Leftovers are the game's own
// incomplete files, so rotation and pruning recognize (and remove) them instead of refusing to run forever.
[[nodiscard]] std::optional<std::string_view> atomic_temp_base(std::string_view name) noexcept
{
    constexpr std::string_view kSuffix = ".tmp";
    constexpr std::size_t kHexDigits = 16;
    if (!name.ends_with(kSuffix)) {
        return std::nullopt;
    }
    const std::string_view body = name.substr(0, name.size() - kSuffix.size());
    if (body.size() < kHexDigits + 1 || body[body.size() - kHexDigits - 1] != '.') {
        return std::nullopt;
    }
    const std::string_view hex = body.substr(body.size() - kHexDigits);
    const bool hex_ok =
        std::ranges::all_of(hex, [](char c) { return is_digit(c) || (c >= 'a' && c <= 'f'); });
    if (!hex_ok) {
        return std::nullopt;
    }
    return body.substr(0, body.size() - kHexDigits - 1);
}

} // namespace

bool is_link(const fs::path& path)
{
    std::error_code error;
    return fs::is_symlink(fs::symlink_status(path, error));
}

std::expected<fs::path, std::string> start_view_run_directory(const fs::path& dir)
{
    fs::path latest = dir / "latest"; // not const: returned, so moved
    const fs::path previous = dir / "previous";
    std::error_code error;
    // Only real directories are rotated, the level directory included: a file or a link where one is expected is
    // the user's (a link's target might hold anything), left alone.
    const fs::file_status dir_status = fs::symlink_status(dir, error);
    if (fs::exists(dir_status) && !fs::is_directory(dir_status)) {
        return std::unexpected(
            std::format("'{}' is not a directory (a file or a link); move it away", kiln::to_utf8(dir)));
    }
    for (const fs::path& entry : {latest, previous}) {
        const fs::file_status status = fs::symlink_status(entry, error);
        if (fs::exists(status) && !fs::is_directory(status)) {
            return std::unexpected(
                std::format("'{}' is not a directory (a file or a link); move it away", kiln::to_utf8(entry)));
        }
    }
    if (fs::exists(previous, error)) {
        // Decide before deleting anything: previous/ goes only when it holds nothing but this game's view shots.
        auto entries = list_directory(previous);
        if (!entries) {
            return std::unexpected(
                std::format("Reading '{}' failed: {}", kiln::to_utf8(previous), entries.error().message()));
        }
        const auto foreign = std::ranges::find_if(entries.value(), [](const Entry& entry) {
            if (!entry.regular_file) {
                return true;
            }
            const std::string name = kiln::to_utf8(entry.path.filename());
            if (is_view_shot_name(name)) {
                return false;
            }
            const auto base = atomic_temp_base(name);
            return !(base && is_view_shot_name(*base));
        });
        if (foreign != entries->end()) {
            return std::unexpected(std::format("'{}' holds '{}', which isn't a screenshot of a view run; move it away",
                                               kiln::to_utf8(previous), kiln::to_utf8(foreign->path.filename())));
        }
        // Only when a latest/ exists to take previous/'s place: a rotation that failed after renaming latest/ to
        // previous/ left no latest/, and deleting previous/ now would lose that run one rotation early.
        if (fs::exists(latest, error)) {
            for (const Entry& entry : *entries) {
                fs::remove(entry.path, error);
                if (error) {
                    return std::unexpected(
                        std::format("Deleting '{}' failed: {}", kiln::to_utf8(entry.path), error.message()));
                }
            }
            if (!fs::remove(previous, error) || error) {
                return std::unexpected(
                    std::format("Replacing '{}' failed: {}", kiln::to_utf8(previous), error.message()));
            }
        }
    }
    if (fs::exists(latest, error)) {
        fs::rename(latest, previous, error);
        if (error) {
            return std::unexpected(std::format("Moving '{}' to '{}' failed: {}", kiln::to_utf8(latest),
                                               kiln::to_utf8(previous), error.message()));
        }
    }
    fs::create_directories(latest, error);
    if (error) {
        return std::unexpected(std::format("Creating '{}' failed: {}", kiln::to_utf8(latest), error.message()));
    }
    return latest;
}

void prune_shots(const fs::path& dir, std::size_t keep)
{
    if (is_link(dir)) { // pruning through a link would delete in its target, which may not be ours to tidy
        kiln::log::warn("Screenshots: '{}' is a link; move it away", kiln::to_utf8(dir));
        return;
    }
    auto entries = list_directory(dir);
    if (!entries) {
        kiln::log::warn("Screenshots: reading '{}' failed: {}", kiln::to_utf8(dir), entries.error().message());
        return;
    }
    // Leftover atomic temps of manual shots are left alone here: a matching name does not prove its writer stopped
    // (another session may be mid-save in this shared directory), so pruning must not delete them. They are
    // incomplete PNGs from an interrupted save, removed by hand when they pile up.
    std::vector<fs::path> shots;
    for (const Entry& entry : *entries) {
        if (entry.regular_file && is_manual_shot_name(kiln::to_utf8(entry.path.filename()))) {
            shots.push_back(entry.path);
        }
    }
    if (shots.size() <= keep) {
        return;
    }
    for (const fs::path& file : shots | std::views::take(shots.size() - keep)) {
        std::error_code error;
        if (!fs::remove(file, error) || error) {
            kiln::log::warn("Screenshots: deleting '{}' failed: {}", kiln::to_utf8(file), error.message());
        }
    }
}

void remove_one_shot_temporaries(const fs::path& dir)
{
    auto entries = list_directory(dir);
    if (!entries) {
        kiln::log::warn("Screenshots: reading '{}' failed: {}", kiln::to_utf8(dir), entries.error().message());
        return;
    }
    for (const Entry& entry : *entries) {
        if (!entry.regular_file) {
            continue;
        }
        const std::string name = kiln::to_utf8(entry.path.filename()); // owns the view `base` points into
        const auto base = atomic_temp_base(name);
        if (base && *base == "shot.png") {
            std::error_code error;
            if (!fs::remove(entry.path, error) || error) {
                kiln::log::warn("Screenshots: deleting '{}' failed: {}", kiln::to_utf8(entry.path), error.message());
            }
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
