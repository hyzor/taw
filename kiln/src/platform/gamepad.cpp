#include "kiln/platform/gamepad.hpp"

#include "kiln/core/log.hpp"

#include <SDL3/SDL_error.h>
#include <SDL3/SDL_events.h>
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_init.h>
#include <SDL3/SDL_timer.h>

#include <glm/geometric.hpp>

#include <algorithm>
#include <cmath>
#include <format>

namespace kiln {
namespace {

static_assert(static_cast<int>(PadButton::South) == SDL_GAMEPAD_BUTTON_SOUTH);
static_assert(static_cast<int>(PadButton::East) == SDL_GAMEPAD_BUTTON_EAST);
static_assert(static_cast<int>(PadButton::North) == SDL_GAMEPAD_BUTTON_NORTH);
static_assert(static_cast<int>(PadButton::Start) == SDL_GAMEPAD_BUTTON_START);
static_assert(static_cast<int>(PadButton::DpadUp) == SDL_GAMEPAD_BUTTON_DPAD_UP);
static_assert(static_cast<int>(PadButton::DpadRight) == SDL_GAMEPAD_BUTTON_DPAD_RIGHT);
static_assert(static_cast<int>(PadButton::StickUp) >= SDL_GAMEPAD_BUTTON_COUNT);
static_assert(static_cast<std::size_t>(PadButton::StickRight) + 1 == Gamepad::kButtonCount);

// The stick as a button (PadButton::StickUp): how far it is tilted to press it, and back to release it. The gap between
// them keeps a stick held near the edge from pressing twice.
constexpr float kStickPress = 0.5f;
constexpr float kStickRelease = 0.3f;

// Rumble goes out in this many steps, so tiny changes send nothing. Each send runs the motors for kRumbleLastMs unless
// renewed; a change waits until kRumbleGapMs after the last one, unless it is a jump of kRumbleJump steps or a stop.
constexpr std::uint32_t kRumbleSteps = 64;
constexpr std::uint32_t kRumbleJump = 6;
constexpr std::uint32_t kRumbleLastMs = 100;
constexpr std::uint64_t kRumbleGapMs = 16;
constexpr std::uint64_t kRumbleRenewMs = 50;

// A stick as SDL has it: x right, y up, each -1 to 1.
float axis_value(Sint16 value) noexcept
{
    return std::max(static_cast<float>(value) / static_cast<float>(SDL_JOYSTICK_AXIS_MAX), -1.0f);
}

glm::vec2 read_stick(SDL_Gamepad* pad) noexcept
{
    return {axis_value(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTX)),
            -axis_value(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTY))};
}

glm::vec2 read_right_stick(SDL_Gamepad* pad) noexcept
{
    return {axis_value(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHTX)),
            -axis_value(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_RIGHTY))};
}

bool is_stick_axis(Uint8 axis) noexcept
{
    return axis == SDL_GAMEPAD_AXIS_LEFTX || axis == SDL_GAMEPAD_AXIS_LEFTY || axis == SDL_GAMEPAD_AXIS_RIGHTX ||
           axis == SDL_GAMEPAD_AXIS_RIGHTY;
}

} // namespace

glm::vec2 apply_dead_zone(const glm::vec2& stick) noexcept
{
    const float length = glm::length(stick);
    if (length <= kStickDeadZone) {
        return glm::vec2{0.0f};
    }
    const float push = std::min((length - kStickDeadZone) / (kStickFull - kStickDeadZone), 1.0f);
    return stick * (push / length);
}

std::expected<std::unique_ptr<Gamepad>, std::string> Gamepad::create()
{
    if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD)) {
        return std::unexpected(std::format("SDL_InitSubSystem(gamepad) failed: {}", SDL_GetError()));
    }
    return std::unique_ptr<Gamepad>{new Gamepad}; // the constructor is private
}

Gamepad::~Gamepad()
{
    for (Pad& pad : pads_) {
        pad.handle.reset(); // before the subsystem that owns them stops
    }
    SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
}

void Gamepad::ClosePad::operator()(SDL_Gamepad* pad) const noexcept
{
    SDL_CloseGamepad(pad);
}

SDL_Gamepad* Gamepad::find(std::uint32_t id) const noexcept
{
    const auto pad = std::ranges::find_if(pads_, [id](const Pad& p) { return p.handle != nullptr && p.id == id; });
    return pad != pads_.end() ? pad->handle.get() : nullptr;
}

void Gamepad::add(std::uint32_t id) noexcept
{
    if (find(id) != nullptr) {
        return;
    }
    const auto slot = std::ranges::find_if(pads_, [](const Pad& p) { return p.handle == nullptr; });
    if (slot == pads_.end()) {
        log::warn("Gamepad: more than {} connected; ignoring one", kMaxPads);
        return;
    }
    slot->handle.reset(SDL_OpenGamepad(id));
    if (slot->handle == nullptr) {
        log::warn("Gamepad: SDL_OpenGamepad failed: {}", SDL_GetError());
        return;
    }
    slot->id = id;
    const char* name = SDL_GetGamepadName(slot->handle.get());
    log::info("Gamepad: '{}' connected", name != nullptr ? name : "unnamed");
}

void Gamepad::remove(std::uint32_t id) noexcept
{
    const auto pad = std::ranges::find_if(pads_, [id](const Pad& p) { return p.handle != nullptr && p.id == id; });
    if (pad == pads_.end()) {
        return;
    }
    pad->handle.reset();
    if (id == active_) {
        release_all();
        active_ = 0;
        disconnected_ = true;
    }
    log::info("Gamepad: disconnected");
}

void Gamepad::activate(std::uint32_t id) noexcept
{
    if (id != active_) {
        release_all(); // what the other controller held and pressed
        active_ = id;
    }
}

void Gamepad::set_button(std::size_t index, bool down) noexcept
{
    if (index >= kButtonCount) {
        return;
    }
    if (down && !held_.test(index)) {
        pressed_.set(index);
    } else if (!down && held_.test(index)) {
        released_.set(index);
    }
    held_.set(index, down);
}

void Gamepad::send_rumble(std::uint32_t low, std::uint32_t high) noexcept
{
    constexpr std::uint32_t kStep = 0xFFFF / kRumbleSteps;
    if (SDL_Gamepad* pad = find(active_); pad != nullptr) {
        // False on a controller without motors: nothing to do about it.
        (void)SDL_RumbleGamepad(pad, static_cast<Uint16>(low * kStep), static_cast<Uint16>(high * kStep),
                                kRumbleLastMs);
    }
    rumble_low_ = low;
    rumble_high_ = high;
    rumble_sent_ms_ = SDL_GetTicks();
}

void Gamepad::stop_rumble() noexcept
{
    if (rumble_low_ != 0 || rumble_high_ != 0) {
        send_rumble(0, 0);
    }
}

void Gamepad::set_rumble(float low, float high) noexcept
{
    if (unfocused_ || find(active_) == nullptr) {
        return; // already stopped, when either happened
    }
    const auto steps = [](float strength) {
        return static_cast<std::uint32_t>(
            std::lround(std::clamp(strength, 0.0f, 1.0f) * static_cast<float>(kRumbleSteps)));
    };
    const std::uint32_t low_steps = steps(low);
    const std::uint32_t high_steps = steps(high);
    if (low_steps == 0 && high_steps == 0) {
        stop_rumble();
        return;
    }
    const std::uint64_t since = SDL_GetTicks() - rumble_sent_ms_;
    const bool changed = low_steps != rumble_low_ || high_steps != rumble_high_;
    const bool jump = low_steps >= rumble_low_ + kRumbleJump || high_steps >= rumble_high_ + kRumbleJump;
    if (jump || (changed && since >= kRumbleGapMs) || since >= kRumbleRenewMs) {
        send_rumble(low_steps, high_steps);
    }
}

void Gamepad::release_all() noexcept
{
    stop_rumble();
    released_ |= held_;
    held_.reset();
    pressed_.reset(); // a press just before an unplug or a focus loss doesn't outlive it
    raw_stick_ = glm::vec2{0.0f};
    stick_ = glm::vec2{0.0f};
    right_stick_ = glm::vec2{0.0f};
}

void Gamepad::begin_tick() noexcept
{
    pressed_.reset();
    released_.reset();
    disconnected_ = false;
}

void Gamepad::on_event(const SDL_Event& event) noexcept
{
    switch (event.type) {
    case SDL_EVENT_GAMEPAD_ADDED:
        add(event.gdevice.which);
        break;

    case SDL_EVENT_GAMEPAD_REMOVED:
        remove(event.gdevice.which);
        break;

    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        if (!unfocused_ && find(event.gbutton.which) != nullptr) {
            activate(event.gbutton.which);
            set_button(event.gbutton.button, true);
        }
        break;

    case SDL_EVENT_GAMEPAD_BUTTON_UP:
        if (event.gbutton.which == active_) {
            set_button(event.gbutton.button, false);
        }
        break;

    case SDL_EVENT_GAMEPAD_AXIS_MOTION:
        if (unfocused_ || !is_stick_axis(event.gaxis.axis)) {
            break;
        }
        if (event.gaxis.which == active_) {
            // Followed event by event, so a flick there and back between two ticks still presses. A move sends x before
            // y: judged at y, or a sideways stick springing back would pass for one tilted up.
            if (event.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTX) {
                raw_stick_.x = axis_value(event.gaxis.value);
                stick_ = apply_dead_zone(raw_stick_);
            } else if (event.gaxis.axis == SDL_GAMEPAD_AXIS_LEFTY) {
                raw_stick_.y = -axis_value(event.gaxis.value);
                stick_ = apply_dead_zone(raw_stick_);
                update_stick_buttons();
            } else {
                right_stick_ = apply_dead_zone(read_right_stick(find(active_))); // no buttons: its place is enough
            }
        } else if (held_.none() && !sticks_tilted()) {
            // Another controller's stick takes over only from one at rest, so two tilted at once don't take turns.
            SDL_Gamepad* pad = find(event.gaxis.which);
            if (pad != nullptr && (apply_dead_zone(read_stick(pad)) != glm::vec2{0.0f} ||
                                   apply_dead_zone(read_right_stick(pad)) != glm::vec2{0.0f})) {
                activate(event.gaxis.which);
            }
        }
        break;

    case SDL_EVENT_WINDOW_FOCUS_LOST:
        unfocused_ = true;
        release_all();
        break;

    case SDL_EVENT_WINDOW_FOCUS_GAINED:
        unfocused_ = false;
        // A stick held all along is held again, not pressed anew: a menu doesn't move for it a second time.
        if (SDL_Gamepad* pad = find(active_); pad != nullptr) {
            raw_stick_ = read_stick(pad);
            stick_ = apply_dead_zone(raw_stick_);
            update_stick_buttons();
            pressed_.reset();
        }
        break;

    default:
        break;
    }
}

void Gamepad::end_events() noexcept
{
    // The sticks' places now, not from their events: one still held when the focus comes back sends none.
    SDL_Gamepad* pad = unfocused_ ? nullptr : find(active_);
    raw_stick_ = pad != nullptr ? read_stick(pad) : glm::vec2{0.0f};
    stick_ = apply_dead_zone(raw_stick_);
    right_stick_ = pad != nullptr ? apply_dead_zone(read_right_stick(pad)) : glm::vec2{0.0f};
    update_stick_buttons();
}

void Gamepad::update_stick_buttons() noexcept
{
    const auto tilt = [this](PadButton button, float towards, float across) {
        const auto index = static_cast<std::size_t>(button);
        // Pressed only by a tilt mostly that way; held until it comes back.
        const bool down = held_.test(index) ? towards > kStickRelease
                                            : towards >= kStickPress && towards > std::abs(across);
        set_button(index, down);
    };
    tilt(PadButton::StickUp, stick_.y, stick_.x);
    tilt(PadButton::StickDown, -stick_.y, stick_.x);
    tilt(PadButton::StickLeft, -stick_.x, stick_.y);
    tilt(PadButton::StickRight, stick_.x, stick_.y);
}

std::string_view Gamepad::button_name(PadButton button) const noexcept
{
    SDL_Gamepad* pad = find(active_);
    const SDL_GamepadType type = pad != nullptr ? SDL_GetGamepadType(pad) : SDL_GAMEPAD_TYPE_UNKNOWN;
    if (button == PadButton::Start) {
        switch (type) {
        case SDL_GAMEPAD_TYPE_PS4:
        case SDL_GAMEPAD_TYPE_PS5:
            return "Options";
        case SDL_GAMEPAD_TYPE_XBOXONE:
            return "Menu";
        case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_PRO:
        case SDL_GAMEPAD_TYPE_NINTENDO_SWITCH_JOYCON_PAIR:
            return "+";
        default:
            return "Start";
        }
    }
    const SDL_GamepadButtonLabel label =
        pad != nullptr && button <= PadButton::DpadRight
            ? SDL_GetGamepadButtonLabel(pad, static_cast<SDL_GamepadButton>(button))
            : SDL_GAMEPAD_BUTTON_LABEL_UNKNOWN;
    switch (label) {
    case SDL_GAMEPAD_BUTTON_LABEL_A:
        return "A";
    case SDL_GAMEPAD_BUTTON_LABEL_B:
        return "B";
    case SDL_GAMEPAD_BUTTON_LABEL_X:
        return "X";
    case SDL_GAMEPAD_BUTTON_LABEL_Y:
        return "Y";
    case SDL_GAMEPAD_BUTTON_LABEL_CROSS:
        return "Cross";
    case SDL_GAMEPAD_BUTTON_LABEL_CIRCLE:
        return "Circle";
    case SDL_GAMEPAD_BUTTON_LABEL_SQUARE:
        return "Square";
    case SDL_GAMEPAD_BUTTON_LABEL_TRIANGLE:
        return "Triangle";
    default:
        break;
    }
    // An unlabelled controller: the face buttons by place.
    switch (button) {
    case PadButton::South:
        return "Bottom button";
    case PadButton::East:
        return "Right button";
    case PadButton::West:
        return "Left button";
    case PadButton::North:
        return "Top button";
    default:
        return "Button";
    }
}

} // namespace kiln
