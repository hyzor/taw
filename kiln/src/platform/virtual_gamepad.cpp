#include "kiln/platform/virtual_gamepad.hpp"

#include "kiln/core/log.hpp"
#include "kiln/platform/window.hpp"

#include <SDL3/SDL_mouse.h>
#include <SDL3/SDL_error.h>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_hints.h>
#include <SDL3/SDL_joystick.h>

#include <cmath>

namespace kiln::testing {
namespace {

// The USB ids SDL tells the models apart by.
struct Model {
    Uint16 vendor;
    Uint16 product;
    const char* name;
};

Model model(VirtualGamepad::Kind kind) noexcept
{
    switch (kind) {
    case VirtualGamepad::Kind::PlayStation4:
        return {.vendor = 0x054c, .product = 0x09cc, .name = "Virtual PS4 controller"};
    case VirtualGamepad::Kind::PlayStation5:
        return {.vendor = 0x054c, .product = 0x0ce6, .name = "Virtual PS5 controller"};
    case VirtualGamepad::Kind::Xbox360:
        return {.vendor = 0x045e, .product = 0x028e, .name = "Virtual Xbox 360 controller"};
    case VirtualGamepad::Kind::XboxOne:
        return {.vendor = 0x045e, .product = 0x02ea, .name = "Virtual Xbox One controller"};
    case VirtualGamepad::Kind::XboxSeries:
        break;
    }
    return {.vendor = 0x045e, .product = 0x0b12, .name = "Virtual Xbox Series X controller"};
}

} // namespace

bool push_focus(const Window& window, bool focused) noexcept
{
    SDL_Event event{};
    event.type = focused ? SDL_EVENT_WINDOW_FOCUS_GAINED : SDL_EVENT_WINDOW_FOCUS_LOST;
    event.window.windowID = window.id();
    return SDL_PushEvent(&event);
}

bool push_mouse_motion(const Window& window, float dx, float dy) noexcept
{
    SDL_Event event{};
    event.type = SDL_EVENT_MOUSE_MOTION;
    event.motion.windowID = window.id();
    SDL_GetMouseState(&event.motion.x, &event.motion.y); // the pointer itself stays where it is
    event.motion.xrel = dx;
    event.motion.yrel = dy;
    return SDL_PushEvent(&event);
}

VirtualGamepad::VirtualGamepad(Kind kind)
{
    // The test's window may not have the keyboard focus (an offscreen one never does). Left on for the rest of the
    // process: another virtual controller may still need it.
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    SDL_VirtualJoystickDesc desc;
    SDL_INIT_INTERFACE(&desc);
    desc.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    const Model ids = model(kind);
    desc.vendor_id = ids.vendor;
    desc.product_id = ids.product;
    desc.naxes = SDL_GAMEPAD_AXIS_COUNT;
    desc.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    desc.name = ids.name;
    desc.userdata = this; // stays put: neither copied nor moved
    desc.Rumble = [](void* user, Uint16 low, Uint16 high) {
        auto* self = static_cast<VirtualGamepad*>(user);
        self->rumble_low_ = static_cast<float>(low) / 65535.0f;
        self->rumble_high_ = static_cast<float>(high) / 65535.0f;
        return true;
    };
    id_ = SDL_AttachVirtualJoystick(&desc);
    if (id_ != 0) {
        joystick_.reset(SDL_OpenJoystick(id_));
    }
    if (joystick_ == nullptr) {
        log::error("Virtual gamepad: {}", SDL_GetError());
    }
}

VirtualGamepad::~VirtualGamepad()
{
    joystick_.reset();
    if (id_ != 0) {
        SDL_DetachVirtualJoystick(id_);
    }
}

void VirtualGamepad::CloseJoystick::operator()(SDL_Joystick* joystick) const noexcept
{
    SDL_CloseJoystick(joystick);
}

bool VirtualGamepad::set_button(PadButton button, bool down) noexcept
{
    const bool set = SDL_SetJoystickVirtualButton(joystick_.get(), static_cast<int>(button), down);
    SDL_UpdateJoysticks(); // queues the event now
    return set;
}

bool VirtualGamepad::set_axes(int x_axis, int y_axis, const glm::vec2& stick) noexcept
{
    const auto axis = [](float value) {
        return static_cast<Sint16>(std::lround(value * static_cast<float>(SDL_JOYSTICK_AXIS_MAX)));
    };
    const bool set = SDL_SetJoystickVirtualAxis(joystick_.get(), x_axis, axis(stick.x)) &&
                     SDL_SetJoystickVirtualAxis(joystick_.get(), y_axis, axis(-stick.y));
    SDL_UpdateJoysticks();
    return set;
}

bool VirtualGamepad::set_stick(const glm::vec2& stick) noexcept
{
    return set_axes(SDL_GAMEPAD_AXIS_LEFTX, SDL_GAMEPAD_AXIS_LEFTY, stick);
}

bool VirtualGamepad::set_right_stick(const glm::vec2& stick) noexcept
{
    return set_axes(SDL_GAMEPAD_AXIS_RIGHTX, SDL_GAMEPAD_AXIS_RIGHTY, stick);
}

} // namespace kiln::testing
