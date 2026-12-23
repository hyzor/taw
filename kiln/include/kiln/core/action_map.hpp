#pragma once

// Maps game-defined actions to keys and controller buttons, so gameplay code never reads either raw.
//
//   enum class Action { RollLeft, RollRight, Reset, Count };
//   kiln::ActionMap<Action> actions;
//   actions.bind(Action::RollLeft, kiln::Key::Left);
//   actions.bind(Action::RollLeft, kiln::PadButton::DpadLeft);
//   float x = actions.axis(kiln::Input{.keyboard = keyboard, .gamepad = &gamepad}, Action::RollLeft, Action::RollRight);
//
// The action enum must be contiguous from 0 and end with a `Count` enumerator.

#include "kiln/core/assert.hpp"
#include "kiln/platform/gamepad.hpp"
#include "kiln/platform/keyboard.hpp"

#include <array>
#include <cstddef>
#include <type_traits>

namespace kiln {

// The devices actions are read from; without a controller, the keyboard alone.
struct Input {
    const Keyboard& keyboard;
    const Gamepad* gamepad = nullptr;
};

template <class A>
concept ActionEnum = std::is_enum_v<A> && requires { A::Count; };

template <ActionEnum Action>
class ActionMap {
public:
    static constexpr std::size_t kActionCount = static_cast<std::size_t>(Action::Count);
    static constexpr std::size_t kMaxBindings = 4; // of keys, and as many of buttons

    ActionMap() noexcept
    {
        for (auto& slots : buttons_) {
            slots.fill(PadButton::None);
        }
    }

    // Adds a key to the action (up to kMaxBindings keys per action).
    void bind(Action action, Key key) noexcept
    {
        for (Key& slot : bindings_[index(action)]) {
            if (slot == Key::Unknown || slot == key) {
                slot = key;
                return;
            }
        }
        KILN_ASSERT(false, "too many key bindings for one action");
    }

    void bind(Action action, PadButton button) noexcept
    {
        for (PadButton& slot : buttons_[index(action)]) {
            if (slot == PadButton::None || slot == button) {
                slot = button;
                return;
            }
        }
        KILN_ASSERT(false, "too many button bindings for one action");
    }

    void clear(Action action) noexcept
    {
        bindings_[index(action)].fill(Key::Unknown);
        buttons_[index(action)].fill(PadButton::None);
    }

    [[nodiscard]] bool held(const Input& input, Action action) const noexcept
    {
        return any_bound(input, action, [](const auto& device, auto control) { return device.held(control); });
    }

    [[nodiscard]] bool pressed(const Input& input, Action action) const noexcept
    {
        return any_bound(input, action, [](const auto& device, auto control) { return device.pressed(control); });
    }

    // True when a bound key or button was released this tick and no other one bound is still held.
    [[nodiscard]] bool released(const Input& input, Action action) const noexcept
    {
        return !held(input, action) &&
               any_bound(input, action, [](const auto& device, auto control) { return device.released(control); });
    }

    // True while held, and also on the tick a key or button was pressed. A tap that starts and ends between two ticks
    // is no longer held when the tick runs, but still counts as active for that one tick.
    [[nodiscard]] bool active(const Input& input, Action action) const noexcept
    {
        return held(input, action) || pressed(input, action);
    }

    // -1, 0 or +1 from a pair of opposing actions (see active()); both active cancel out.
    [[nodiscard]] float axis(const Input& input, Action negative, Action positive) const noexcept
    {
        return (active(input, positive) ? 1.0f : 0.0f) - (active(input, negative) ? 1.0f : 0.0f);
    }

private:
    [[nodiscard]] static constexpr std::size_t index(Action action) noexcept
    {
        return static_cast<std::size_t>(action);
    }

    template <class Predicate>
    [[nodiscard]] bool any_bound(const Input& input, Action action, const Predicate& predicate) const noexcept
    {
        for (const Key key : bindings_[index(action)]) {
            if (key != Key::Unknown && predicate(input.keyboard, key)) {
                return true;
            }
        }
        if (input.gamepad == nullptr) {
            return false;
        }
        for (const PadButton button : buttons_[index(action)]) {
            if (button != PadButton::None && predicate(*input.gamepad, button)) {
                return true;
            }
        }
        return false;
    }

    std::array<std::array<Key, kMaxBindings>, kActionCount> bindings_{};
    std::array<std::array<PadButton, kMaxBindings>, kActionCount> buttons_{};
};

} // namespace kiln
