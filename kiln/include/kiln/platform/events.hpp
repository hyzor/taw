#pragma once

// OS event pumping. Call once per simulation tick, right before the tick reads input,
// so input reaches the simulation with the least possible delay.

namespace kiln {

class Window;
class Keyboard;

// Starts a new input tick on the keyboard, drains all pending OS events, and
// updates window state (size, minimized, close requested) and keyboard state.
void pump_events(Window& window, Keyboard& keyboard) noexcept;

} // namespace kiln
