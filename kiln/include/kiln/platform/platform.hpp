#pragma once

// Platform lifetime: owns SDL initialization and shutdown.
// Create exactly one Platform before any Window, and destroy it last.
// Also: the standard per-application directories.

#include <expected>
#include <filesystem>
#include <string>
#include <string_view>

namespace kiln {

struct AppInfo {
    std::string_view name;       // human-readable, e.g. "Falling boxes"
    std::string_view version;    // e.g. "0.1.0"
    std::string_view identifier; // reverse-DNS, used e.g. as the Wayland app id
};

class Platform {
public:
    [[nodiscard]] static std::expected<Platform, std::string> init(const AppInfo& app);

    Platform(Platform&& other) noexcept;
    Platform& operator=(Platform&& other) noexcept;
    Platform(const Platform&) = delete;
    Platform& operator=(const Platform&) = delete;
    ~Platform();

    // Name of the active video backend, e.g. "wayland" or "x11".
    [[nodiscard]] std::string_view video_driver() const noexcept;

private:
    Platform() = default;
    void shutdown() noexcept;
    bool active_ = false;
};

// The directory containing the executable; compiled shaders and other assets are next to it.
[[nodiscard]] std::expected<std::filesystem::path, std::string> base_path();

// The per-user writable directory for the application's settings and caches (created if missing),
// e.g. ~/.local/share/<app_name>/ on Linux or %APPDATA%\<app_name>\ on Windows.
[[nodiscard]] std::expected<std::filesystem::path, std::string> pref_path(std::string_view app_name);

// `path` as UTF-8, the encoding SDL's file functions take (a narrow path string would be in the ANSI code page on
// Windows).
[[nodiscard]] std::string to_utf8(const std::filesystem::path& path);

} // namespace kiln
