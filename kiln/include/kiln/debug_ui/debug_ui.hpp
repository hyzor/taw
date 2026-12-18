#pragma once

// Dear ImGui for debug tools (PLAN 10.3b, HANDBOOK A-094): owns the ImGui context and its SDL3 and Vulkan backends.
// Debug UI only: the game's own UI (menus, HUD) is drawn by Kiln's UI pass, not ImGui (PLAN 10.3c).
//
// While it is open, the window's event pump passes events to ImGui first (EventListener); a key press ImGui wants
// (a slider being typed into) doesn't reach the game. Each frame the game builds its windows with ImGui calls between
// begin_frame() and end_frame() (it includes imgui.h itself; this header doesn't) and passes overlay() to
// Renderer::end_frame(). While closed it costs nothing: no event reaches ImGui, no frame is built or drawn.
//
// Its size follows the window's height (ui_scale()), so it stays readable in fullscreen at 4K. Nothing is saved: no
// imgui.ini is written.

#include "kiln/render/renderer.hpp"

#include <expected>
#include <memory>
#include <string>

struct ImGuiContext;
union SDL_Event;

namespace kiln {

class Window;

class DebugUi {
public:
    // For `window` and the swapchain format of `renderer`, which must both outlive it. It becomes the window's event
    // listener (pump_events()) until it is destroyed. One at a time: ImGui's backends keep global state.
    [[nodiscard]] static std::expected<std::unique_ptr<DebugUi>, std::string> create(Window& window,
                                                                                     Renderer& renderer);

    DebugUi(const DebugUi&) = delete;
    DebugUi& operator=(const DebugUi&) = delete;
    // Waits until the GPU is done with ImGui's buffers and font texture, then shuts the backends down.
    ~DebugUi();

    [[nodiscard]] bool open() const noexcept { return open_; }
    // Opening forgets whatever input ImGui last saw (keys held when it closed).
    void set_open(bool open) noexcept;

    // Starts this frame's ImGui frame: call once per rendered frame while open, after Renderer::begin_frame(), then
    // build windows with ImGui calls and finish with end_frame().
    void begin_frame() noexcept;
    void end_frame() noexcept;
    // For Renderer::end_frame(): draws the frame end_frame() finished (nothing if none was).
    [[nodiscard]] OverlayDraw overlay() noexcept { return OverlayDraw{.record = &DebugUi::record, .user = this}; }

    // The scale the current frame's style and font were built for: the window's height over 1080 logical pixels,
    // at least 1, in steps of a quarter.
    [[nodiscard]] float ui_scale() const noexcept { return scale_; }
    [[nodiscard]] static float ui_scale_for(float logical_height) noexcept;

private:
    DebugUi(Window& window, VkDevice device) noexcept : window_{window}, device_{device} {}

    static bool on_event(void* user, const SDL_Event& event) noexcept;
    static void record(void* user, VkCommandBuffer cmd) noexcept;
    void apply_scale(float scale) noexcept;

    Window& window_;
    VkDevice device_;
    ImGuiContext* context_ = nullptr;
    bool sdl_backend_ = false;
    bool vulkan_backend_ = false;
    bool open_ = false;
    bool frame_built_ = false; // end_frame() finished a frame that record() hasn't drawn yet
    float scale_ = 0.0f;       // 0: no style built yet
};

} // namespace kiln
