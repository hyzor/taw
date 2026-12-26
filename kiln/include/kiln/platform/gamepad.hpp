#pragma once

// Game controller state per simulation tick, as Keyboard has it: buttons held, pressed this tick and released this
// tick, and both sticks. Filled by pump_events().
//
// Button edges come from events, so a tap that starts and ends between two ticks still counts. Every connected
// controller is open, and the one used last is the active one: the only one whose state is seen here. Controllers come
// and go at any time.

#include <glm/vec2.hpp>

#include <array>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <string>
#include <string_view>

struct SDL_Gamepad;
union SDL_Event;

namespace kiln {

// Buttons by position, not by label (South is Cross on a PlayStation controller, A on an Xbox one, B on a Nintendo
// one). Values match SDL's; checked in gamepad.cpp.
enum class PadButton : std::uint8_t {
    South = 0,
    East,
    West,
    North,
    Back,
    Guide,
    Start,
    LeftStick,
    RightStick,
    LeftShoulder,
    RightShoulder,
    DpadUp,
    DpadDown,
    DpadLeft,
    DpadRight,
    // The left stick as buttons, for menus: down once it is tilted halfway that way, up again when it comes back, so
    // one tilt is one press.
    StickUp = 32,
    StickDown,
    StickLeft,
    StickRight,
    None = 0xFF,
};

// A stick position (each axis -1 to 1) as a push of length 0 to 1: none inside a round dead zone, then rising from 0 at
// its edge to 1 a little before the stick's end, which worn sticks don't quite reach. The direction is kept.
inline constexpr float kStickDeadZone = 0.15f;
inline constexpr float kStickFull = 0.95f;
[[nodiscard]] glm::vec2 apply_dead_zone(const glm::vec2& stick) noexcept;

class Gamepad {
public:
    static constexpr std::size_t kButtonCount = 36;
    static constexpr std::size_t kMaxPads = 8; // open at once; more are ignored

    // Starts SDL's controller support, stopped again by the destructor: destroy it before the Platform. Controllers
    // already connected are opened by the first pump_events().
    [[nodiscard]] static std::expected<std::unique_ptr<Gamepad>, std::string> create();

    Gamepad(const Gamepad&) = delete;
    Gamepad& operator=(const Gamepad&) = delete;
    ~Gamepad();

    [[nodiscard]] bool held(PadButton button) const noexcept { return test(held_, button); }
    [[nodiscard]] bool pressed(PadButton button) const noexcept { return test(pressed_, button); }
    [[nodiscard]] bool released(PadButton button) const noexcept { return test(released_, button); }

    // The left stick after its dead zone: x right, y up (away from the player), length 0 to 1.
    [[nodiscard]] const glm::vec2& stick() const noexcept { return stick_; }
    // The right stick, likewise.
    [[nodiscard]] const glm::vec2& right_stick() const noexcept { return right_stick_; }

    // The active controller was used this tick: a button pressed or a stick tilted.
    [[nodiscard]] bool used() const noexcept { return pressed_.any() || sticks_tilted(); }
    // A controller is there to play with.
    [[nodiscard]] bool connected() const noexcept { return active_ != 0; }
    // The active controller was unplugged this tick.
    [[nodiscard]] bool disconnected() const noexcept { return disconnected_; }

    // What the active controller calls a button ("Cross", "A", "Options"). Static text, safe to keep.
    [[nodiscard]] std::string_view button_name(PadButton button) const noexcept;

    // Runs the active controller's motors, 0 to 1 each: the strong, low one and the weak, high one. Call it every tick
    // with the strength wanted now: it stops by itself soon after the calls do (a stalled game doesn't buzz on), and
    // when the controller or the focus changes. Changes go out at most every few ticks, but a sudden rise or a stop at
    // once. Nothing without an active controller, or on one without motors.
    void set_rumble(float low, float high) noexcept;

    // For pump_events(): clears the per-tick edges, takes one OS event, and reads the sticks once all are in.
    void begin_tick() noexcept;
    void on_event(const SDL_Event& event) noexcept;
    void end_events() noexcept;

private:
    struct ClosePad {
        void operator()(SDL_Gamepad* pad) const noexcept;
    };
    struct Pad {
        std::unique_ptr<SDL_Gamepad, ClosePad> handle;
        std::uint32_t id = 0;
    };
    using Buttons = std::bitset<kButtonCount>;

    Gamepad() = default;

    [[nodiscard]] static bool test(const Buttons& buttons, PadButton button) noexcept
    {
        const auto i = static_cast<std::size_t>(button);
        return i < kButtonCount && buttons.test(i);
    }
    [[nodiscard]] bool sticks_tilted() const noexcept
    {
        return stick_ != glm::vec2{0.0f} || right_stick_ != glm::vec2{0.0f};
    }
    [[nodiscard]] SDL_Gamepad* find(std::uint32_t id) const noexcept;
    void add(std::uint32_t id) noexcept;
    void remove(std::uint32_t id) noexcept;
    void activate(std::uint32_t id) noexcept;
    void set_button(std::size_t index, bool down) noexcept;
    void release_all() noexcept;
    void update_stick_buttons() noexcept;
    void send_rumble(std::uint32_t low, std::uint32_t high) noexcept;
    void stop_rumble() noexcept;

    std::array<Pad, kMaxPads> pads_;
    std::uint32_t active_ = 0; // SDL's id of the controller used last; 0: none
    Buttons held_;
    Buttons pressed_;
    Buttons released_;
    glm::vec2 raw_stick_{0.0f}; // the active controller's, before the dead zone
    glm::vec2 stick_{0.0f};
    glm::vec2 right_stick_{0.0f};
    std::uint32_t rumble_low_ = 0; // as last sent, in steps (gamepad.cpp)
    std::uint32_t rumble_high_ = 0;
    std::uint64_t rumble_sent_ms_ = 0;
    bool disconnected_ = false;
    bool unfocused_ = false; // the window lost the keyboard focus: no input until it is back
};

} // namespace kiln
