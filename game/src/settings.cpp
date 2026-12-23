#include "settings.hpp"

#include <kiln/core/file.hpp>
#include <kiln/platform/platform.hpp>

#include <toml++/toml.hpp>

#include <cstddef>
#include <format>
#include <system_error>

namespace taw {
namespace {

inline constexpr std::size_t kMaxSettingsBytes = std::size_t{64} * 1024;

} // namespace

std::string serialize_settings(const Settings& settings)
{
    return std::format("ghost = {}\nrumble = {}\n", settings.ghost, settings.rumble);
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
                                Switch{.key = "rumble", .value = settings.rumble}}) {
        if (const toml::node* node = parsed[entry.key].node()) {
            const auto value = node->value_exact<bool>();
            if (!value) {
                return std::unexpected(std::format("'{}' must be a boolean", entry.key));
            }
            entry.value = *value;
        }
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
