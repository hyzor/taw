#include "settings.hpp"

#include "marble_look.hpp"

#include <kiln/core/file.hpp>
#include <kiln/platform/platform.hpp>

#include <toml++/toml.hpp>

#include <algorithm>
#include <cstddef>
#include <format>
#include <system_error>

namespace taw {
namespace {

inline constexpr std::size_t kMaxSettingsBytes = std::size_t{64} * 1024;

} // namespace

std::string serialize_settings(const Settings& settings)
{
    return std::format("ghost = {}\nrumble = {}\nanimations = {}\nmarble = \"{}\"\n", settings.ghost, settings.rumble, settings.animations,
                       kNamedMarbles[std::min(settings.marble, kNamedMarbles.size() - 1)].name);
}

std::expected<Settings, std::string> parse_settings(std::string_view text)
{
    const toml::parse_result parsed = toml::parse(text);
    if (!parsed) {
        return std::unexpected(std::format("{}", parsed.error().description()));
    }
    Settings settings;
    struct Switch {
        std::string_view key;
        bool& value;
    };
    for (const Switch& entry : {Switch{.key = "ghost", .value = settings.ghost},
                                Switch{.key = "rumble", .value = settings.rumble},
                                Switch{.key = "animations", .value = settings.animations}}) {
        if (const toml::node* node = parsed[entry.key].node()) {
            const auto value = node->value_exact<bool>();
            if (!value) {
                return std::unexpected(std::format("'{}' must be a boolean", entry.key));
            }
            entry.value = *value;
        }
    }
    if (const toml::node* node = parsed["marble"].node()) {
        const auto name = node->value_exact<std::string_view>();
        if (!name) {
            return std::unexpected(std::string{"'marble' must be a string"});
        }
        // A name this build doesn't have (a newer build's, a typo) is the first marble, not an error.
        const auto at = std::ranges::find(kNamedMarbles, *name, &NamedMarble::name);
        settings.marble = at != kNamedMarbles.end() ? static_cast<std::size_t>(at - kNamedMarbles.begin()) : 0;
    }
    return settings;
}

std::expected<Settings, std::string> load_settings_file(const std::filesystem::path& path)
{
    std::error_code error;
    const bool present = std::filesystem::exists(path, error);
    if (error && error != std::errc::no_such_file_or_directory) {
        return std::unexpected(std::format("checking '{}': {}", kiln::to_utf8(path), error.message()));
    }
    if (!present) {
        return Settings{};
    }
    auto data = kiln::read_file(path, kMaxSettingsBytes);
    if (!data) {
        return std::unexpected(data.error());
    }
    auto parsed = parse_settings({reinterpret_cast<const char*>(data->data()), data->size()});
    if (!parsed) {
        return std::unexpected(std::format("'{}': {}", kiln::to_utf8(path), parsed.error()));
    }
    return *parsed;
}

std::expected<void, std::string> save_settings_file(const std::filesystem::path& path, const Settings& settings)
{
    std::error_code error;
    std::filesystem::create_directories(path.parent_path(), error);
    if (error) {
        return std::unexpected(std::format("creating '{}': {}", kiln::to_utf8(path.parent_path()), error.message()));
    }
    const std::string text = serialize_settings(settings);
    return kiln::write_file_atomic(path, {reinterpret_cast<const std::byte*>(text.data()), text.size()});
}

} // namespace taw
