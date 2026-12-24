#pragma once

// Player settings (PLAN 10.7): display preferences, kept apart from progress.toml in `settings.toml` beside it. A
// setting change writes only this file, so it can never race another running instance's finish and save an older
// copy of the records over it. A missing or unreadable file gives the defaults; the next change rewrites it.

#include <cstddef>
#include <expected>
#include <filesystem>
#include <string>
#include <string_view>

namespace taw {

struct Settings {
    bool ghost = true;  // the race ghost shows (G and the menu toggle it)
    bool rumble = true; // the controller rumbles (the menu toggles it)
    bool animations = true; // the menu's and the finish card's motion (likewise)
    std::size_t marble = 0; // the marble in play, into kNamedMarbles (the file has its name)

    bool operator==(const Settings&) const = default;
};

// The settings file's text, and back (pure). Unknown keys are ignored; a known one of the wrong type fails.
[[nodiscard]] std::string serialize_settings(const Settings& settings);
[[nodiscard]] std::expected<Settings, std::string> parse_settings(std::string_view text);

// Loads `path`; a missing file is the defaults, any other failure an error (the caller warns and uses the defaults).
[[nodiscard]] std::expected<Settings, std::string> load_settings_file(const std::filesystem::path& path);
// Writes `settings` to `path` atomically (temp file + rename), creating its directory.
[[nodiscard]] std::expected<void, std::string> save_settings_file(const std::filesystem::path& path,
                                                                  const Settings& settings);

} // namespace taw
