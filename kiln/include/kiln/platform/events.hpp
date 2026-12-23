#pragma once

// OS event pumping. Call once per simulation tick, right before the tick reads input,
// so input reaches the simulation with the least possible delay.

union SDL_Event;

namespace kiln {

class Window;
class Keyboard;
class Gamepad;

// Sees each OS event before pump_events() handles it (the debug UI, debug_ui.hpp; Window::set_event_listener()).
// `on_event` returns true when the listener took the event for itself: a key press it took doesn't reach the
// keyboard, nor mouse motion or a click it took the window's pointer. Key releases always do, so a key the keyboard saw
// go down is never left held.
struct EventListener {
    bool (*on_event)(void* user, const SDL_Event& event) noexcept = nullptr;
    void* user = nullptr;
};

// Starts a new input tick on the keyboard, drains all pending OS events, and
// updates window state (size, minimized, close requested, pointer), keyboard state and, if given, controller state. The
// window's event listener, if it has one, sees each event first.
void pump_events(Window& window, Keyboard& keyboard, Gamepad* gamepad = nullptr) noexcept;

} // namespace kiln
