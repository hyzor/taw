#pragma once

// A desktop window that Vulkan can render into. Owns the underlying SDL window.
// Window state (size, minimized, close requested) is updated by pump_events().

#include <cstdint>
#include <expected>
#include <string>
#include <string_view>

struct SDL_Window;

namespace kiln {

struct Extent2D {
    std::uint32_t width = 0;
    std::uint32_t height = 0;

    friend constexpr bool operator==(const Extent2D&, const Extent2D&) = default;
};

struct WindowDesc {
    std::string_view title = "Kiln";
    std::uint32_t width = 1280;  // logical size; the pixel size may be larger on HiDPI displays
    std::uint32_t height = 720;
};

class Window {
public:
    [[nodiscard]] static std::expected<Window, std::string> create(const WindowDesc& desc);

    Window(Window&& other) noexcept;
    Window& operator=(Window&& other) noexcept;
    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;
    ~Window();

    // Drawable size in pixels (what the swapchain must match).
    [[nodiscard]] Extent2D pixel_size() const noexcept { return pixel_size_; }
    [[nodiscard]] bool minimized() const noexcept { return minimized_; }
    [[nodiscard]] bool close_requested() const noexcept { return close_requested_; }

    // Refresh rate of the display the window is on, in Hz; 0 if unknown.
    [[nodiscard]] float display_refresh_rate() const noexcept;

    // Returns true once after the pixel size changed, then resets.
    [[nodiscard]] bool consume_resized() noexcept;

    void set_title(std::string_view title);

    // TEMPORARY (Step 1-2): fills the window with a solid color through SDL's software framebuffer,
    // because Wayland doesn't show a window until something is presented. Removed in Step 3,
    // when the Vulkan swapchain takes over presentation (the two can't be mixed on one window).
    void present_placeholder(float r, float g, float b) noexcept;

    [[nodiscard]] SDL_Window* native() const noexcept { return window_; }
    [[nodiscard]] std::uint32_t id() const noexcept { return id_; }

private:
    friend void pump_events(Window& window, class Keyboard& keyboard) noexcept;

    Window() = default;
    void destroy() noexcept;
    void refresh_pixel_size() noexcept;

    SDL_Window* window_ = nullptr;
    std::uint32_t id_ = 0;
    Extent2D pixel_size_{};
    bool minimized_ = false;
    bool close_requested_ = false;
    bool resized_ = false;
};

} // namespace kiln
