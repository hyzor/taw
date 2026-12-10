#pragma once

// Maps game-defined actions to keys, so gameplay code never reads raw keys.
//
//   enum class Action { RollLeft, RollRight, Reset, Count };
//   kiln::ActionMap<Action> actions;
//   actions.bind(Action::RollLeft, kiln::Key::Left);
//   float x = actions.axis(keyboard, Action::RollLeft, Action::RollRight);
//
// The action enum must be contiguous from 0 and end with a `Count` enumerator.

#include "kiln/core/assert.hpp"
#include "kiln/platform/keyboard.hpp"

#include <array>
#include <cstddef>
#include <type_traits>

namespace kiln {

template <class A>
concept ActionEnum = std::is_enum_v<A> && requires { A::Count; };

template <ActionEnum Action>
class ActionMap {
public:
    static constexpr std::size_t kActionCount = static_cast<std::size_t>(Action::Count);
    static constexpr std::size_t kMaxBindings = 4;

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

    void clear(Action action) noexcept { bindings_[index(action)].fill(Key::Unknown); }

    [[nodiscard]] bool held(const Keyboard& keyboard, Action action) const noexcept
    {
        return any_key(action, [&](Key key) { return keyboard.held(key); });
    }

    [[nodiscard]] bool pressed(const Keyboard& keyboard, Action action) const noexcept
    {
        return any_key(action, [&](Key key) { return keyboard.pressed(key); });
    }

    // True when a bound key was released this tick and no other bound key is still held.
    [[nodiscard]] bool released(const Keyboard& keyboard, Action action) const noexcept
    {
        return !held(keyboard, action) && any_key(action, [&](Key key) { return keyboard.released(key); });
    }

    // True while held, and also on the tick a key was pressed. A tap that starts and ends between two ticks
    // is no longer held when the tick runs, but still counts as active for that one tick.
    [[nodiscard]] bool active(const Keyboard& keyboard, Action action) const noexcept
    {
        return held(keyboard, action) || pressed(keyboard, action);
    }

    // -1, 0 or +1 from a pair of opposing actions (see active()); both active cancel out.
    [[nodiscard]] float axis(const Keyboard& keyboard, Action negative, Action positive) const noexcept
    {
        return (active(keyboard, positive) ? 1.0f : 0.0f) - (active(keyboard, negative) ? 1.0f : 0.0f);
    }

private:
    [[nodiscard]] static constexpr std::size_t index(Action action) noexcept
    {
        return static_cast<std::size_t>(action);
    }

    template <class Predicate>
    [[nodiscard]] bool any_key(Action action, const Predicate& predicate) const noexcept
    {
        for (const Key key : bindings_[index(action)]) {
            if (key != Key::Unknown && predicate(key)) {
                return true;
            }
        }
        return false;
    }

    std::array<std::array<Key, kMaxBindings>, kActionCount> bindings_{};
};

} // namespace kiln
