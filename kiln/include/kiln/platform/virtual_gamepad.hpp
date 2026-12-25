#pragma once

// A controller that exists only in SDL (test support): self tests press its buttons and tilt its sticks, and the events
// take the same way as a real one's. Create it after a Gamepad (which starts SDL's controller support) and destroy it
// first.

#include "kiln/platform/gamepad.hpp"

#include <glm/vec2.hpp>

#include <cstdint>
#include <memory>

struct SDL_Joystick;

namespace kiln {
class Window;
}

namespace kiln::testing {

// Queues the event that says the window got (or lost) the keyboard focus. False if SDL refused.
bool push_focus(const Window& window, bool focused) noexcept;
// Queues a mouse motion of (dx, dy) counts over the window, right and down.
bool push_mouse_motion(const Window& window, float dx, float dy) noexcept;

class VirtualGamepad {
public:
    enum class Kind : std::uint8_t { PlayStation4, PlayStation5, Xbox360, XboxOne, XboxSeries };

    // Plugs it in; check connected().
    explicit VirtualGamepad(Kind kind);
    VirtualGamepad(const VirtualGamepad&) = delete;
    VirtualGamepad& operator=(const VirtualGamepad&) = delete;
    ~VirtualGamepad(); // unplugs it

    [[nodiscard]] bool connected() const noexcept { return joystick_ != nullptr; }

    // Each change is an event of its own, so several between two pumps all count. False if SDL refused.
    bool set_button(PadButton button, bool down) noexcept;
    bool set_stick(const glm::vec2& stick) noexcept; // x right, y up, each -1 to 1
    bool set_right_stick(const glm::vec2& stick) noexcept;

    // The motors as last set, 0 to 1.
    [[nodiscard]] float rumble_low() const noexcept { return rumble_low_; }
    [[nodiscard]] float rumble_high() const noexcept { return rumble_high_; }

private:
    struct CloseJoystick {
        void operator()(SDL_Joystick* joystick) const noexcept;
    };
    bool set_axes(int x_axis, int y_axis, const glm::vec2& stick) noexcept;

    float rumble_low_ = 0.0f;
    float rumble_high_ = 0.0f;
    std::uint32_t id_ = 0;
    std::unique_ptr<SDL_Joystick, CloseJoystick> joystick_;
};

} // namespace kiln::testing
