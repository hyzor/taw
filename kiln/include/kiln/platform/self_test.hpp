#pragma once

// Platform self test (PLAN 14.1): Gamepad driven through pump_events() by SDL's virtual controllers, so it needs no
// hardware. Run by `taw --self-test`.

namespace kiln {

class Window;

// Logs each check; true when every one passed.
[[nodiscard]] bool run_platform_self_test(Window& window);

} // namespace kiln
