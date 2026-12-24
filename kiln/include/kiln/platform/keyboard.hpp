#pragma once

// Keyboard state per simulation tick: held, pressed this tick, released this tick.
//
// Edges come from key events rather than sampling the key state, so a tap that starts
// and ends between two ticks still registers as pressed (and released) on the next tick.
// Keys are physical positions (scancodes), so the layout doesn't move WASD/arrows around.

#include <bitset>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace kiln {

// Values match SDL scancodes (USB HID usage IDs); checked in keyboard.cpp.
enum class Key : std::uint16_t {
    Unknown = 0,
    A = 4, B, C, D, E, F, G, H, I, J, K, L, M, N, O, P, Q, R, S, T, U, V, W, X, Y, Z,
    Num1 = 30, Num2, Num3, Num4, Num5, Num6, Num7, Num8, Num9, Num0,
    Return = 40,
    Escape = 41,
    Backspace = 42,
    Tab = 43,
    Space = 44,
    F1 = 58, F2, F3, F4, F5, F6, F7, F8, F9, F10, F11, F12,
    Delete = 76,
    Right = 79,
    Left = 80,
    Down = 81,
    Up = 82,
    LeftCtrl = 224,
    LeftShift = 225,
    LeftAlt = 226,
    RightCtrl = 228,
    RightShift = 229,
    RightAlt = 230,
};

[[nodiscard]] std::string_view key_name(Key key) noexcept;

class Keyboard {
public:
    static constexpr std::size_t kKeyCount = 512;

    [[nodiscard]] bool held(Key key) const noexcept { return held_.test(index(key)); }
    [[nodiscard]] bool pressed(Key key) const noexcept { return pressed_.test(index(key)); }
    [[nodiscard]] bool released(Key key) const noexcept { return released_.test(index(key)); }

    // Any key went down this tick.
    [[nodiscard]] bool any_pressed() const noexcept { return pressed_.any(); }

    // Clears per-tick edges. Called by pump_events() before processing new events.
    void begin_tick() noexcept
    {
        pressed_.reset();
        released_.reset();
        alt_enter_pressed_ = false;
    }

    // Alt+Return captured at the Return-down event (pump_events latches it): pump_events() drains the queue
    // before tick() runs, so Alt can already be released by tick time even though the chord was pressed.
    [[nodiscard]] bool alt_enter_pressed() const noexcept { return alt_enter_pressed_; }
    void latch_alt_enter() noexcept { alt_enter_pressed_ = true; }

    // Records a key transition. Auto-repeat events must be filtered out by the caller.
    void set_key(std::uint16_t scancode, bool down) noexcept;

    // Releases every held key (e.g. when the window loses focus).
    void release_all() noexcept;

private:
    [[nodiscard]] static constexpr std::size_t index(Key key) noexcept { return static_cast<std::size_t>(key); }

    std::bitset<kKeyCount> held_;
    std::bitset<kKeyCount> pressed_;
    std::bitset<kKeyCount> released_;
    bool alt_enter_pressed_ = false;
};

} // namespace kiln
