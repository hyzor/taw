#pragma once

// A desktop window that Vulkan can render into. Owns the underlying SDL window.
// Window state (size, minimized, close requested) is updated by pump_events().

#include "kiln/platform/events.hpp"

#include <cstddef>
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
    bool fullscreen = false;  // start fullscreen (borderless, at the display's size)
};

// The mouse over the window, as the last pump_events() left it.
struct Pointer {
    float x = 0.0f; // pixels from the window's top-left, as pixel_size() counts them
    float y = 0.0f;
    bool moved = false;   // during that call
    bool clicked = false; // the left button went down during that call, at (x, y)
    float dx = 0.0f; // how far the mouse moved during that call, in its own counts, right and down; not stopped by the
    float dy = 0.0f; // window's edges while captured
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
    // Hidden from view (covered, or minimized where the platform doesn't say so: a Wayland compositor reports a
    // minimized window only as suspended, HANDBOOK F-048). Rendering goes on, but its timings aren't a visible
    // window's.
    [[nodiscard]] bool occluded() const noexcept { return occluded_; }
    [[nodiscard]] bool close_requested() const noexcept { return close_requested_; }

    // For menus. What the event listener took for itself (the debug UI under the pointer) isn't in it.
    [[nodiscard]] const Pointer& pointer() const noexcept { return pointer_; }

    // Captured, the pointer is hidden and held in the window, and only its motion (dx, dy) means anything: for turning a
    // camera. SDL lets it go while the window lacks the focus, and dx and dy are then 0.
    // Failing leaves it free, with one warning.
    void capture_pointer(bool captured) noexcept;
    [[nodiscard]] bool pointer_captured() const noexcept { return pointer_captured_; }

    // Refresh rate of the display the window is on, in Hz; 0 if unknown.
    [[nodiscard]] float display_refresh_rate() const noexcept;

    // Fullscreen state as SDL reports it (settled). Asked live so an outside change (the window manager
    // leaving fullscreen) is seen, not masked by a cached copy. Toggling resizes the window, which arrives
    // as the usual pixel-size-changed event.
    [[nodiscard]] bool fullscreen() const noexcept;
    // The state to toggle from: the pending target while a request is still completing, else the reported
    // state. The configure is async (Wayland), so SDL's flags lag a request we just made.
    [[nodiscard]] bool fullscreen_wanted() const noexcept
    {
        return fullscreen_pending_ ? fullscreen_target_ : fullscreen();
    }
    // Switches fullscreen on or off (borderless, at the display's size; the windowed size is restored on the
    // way back). Returns false, leaving the state unchanged, when SDL refuses. A successful request stays
    // pending until SDL's enter/leave-fullscreen event confirms it (pump_events reconciles).
    [[nodiscard]] bool set_fullscreen(bool fullscreen) noexcept;

    // Returns true once after the pixel size changed, then resets.
    [[nodiscard]] bool consume_resized() noexcept;
    // True if the window was minimized or occluded at any point since the last call, even if it is shown again by
    // now: a brief hide between two checks still counts.
    [[nodiscard]] bool consume_hidden() noexcept;

    // Sets the title bar text (cut to kMaxTitleLength bytes, never inside a UTF-8 character). No heap allocation of
    // ours, so a game can show live values in it; SDL keeps its own copy (one malloc per call, HANDBOOK F-032).
    void set_title(std::string_view title) noexcept;
    static constexpr std::size_t kMaxTitleLength = 255;

    // The listener pump_events() passes each event to first (EventListener); an empty one removes it. Whoever sets
    // one removes it before it goes away.
    void set_event_listener(const EventListener& listener) noexcept { event_listener_ = listener; }

    [[nodiscard]] SDL_Window* native() const noexcept { return window_; }
    [[nodiscard]] std::uint32_t id() const noexcept { return id_; }

private:
    friend void pump_events(Window& window, class Keyboard& keyboard, class Gamepad* gamepad) noexcept;

    Window() = default;
    void destroy() noexcept;
    void refresh_pixel_size() noexcept;
    // SDL entered/left fullscreen: settles a pending request only when the event matches its target. A late
    // event for a superseded request must not clear a newer reversal still in flight.
    void note_fullscreen_event(bool entered) noexcept;

    SDL_Window* window_ = nullptr;
    std::uint32_t id_ = 0;
    Extent2D pixel_size_{};
    bool minimized_ = false;
    bool occluded_ = false;
    bool close_requested_ = false;
    bool resized_ = false;
    bool hidden_ = false; // minimized or occluded since the last consume_hidden()
    bool fullscreen_pending_ = false; // a set_fullscreen() request SDL has not confirmed yet
    bool fullscreen_target_ = false;  // the state that request asked for
    Pointer pointer_;
    bool focused_ = true; // until an event says otherwise
    bool pointer_captured_ = false;
    bool capture_failed_ = false; // not tried again
    EventListener event_listener_;
};

} // namespace kiln
