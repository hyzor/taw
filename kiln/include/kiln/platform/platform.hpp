#pragma once

// Platform lifetime: owns SDL initialization and shutdown.
// Create exactly one Platform before any Window, and destroy it last.

#include <expected>
#include <string>
#include <string_view>

namespace kiln {

struct AppInfo {
    std::string_view name;       // human-readable, e.g. "Taw"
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

} // namespace kiln
