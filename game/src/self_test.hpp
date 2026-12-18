#pragma once

// Taw's self tests, run by `taw --self-test` after Kiln's: the marble's seeded look (CPU decoding, and glass.frag
// decoding the same values) and the glass optics through the production pipelines (kiln/render/test_support.hpp).

namespace kiln {
class GpuContext;
class Window;
} // namespace kiln

namespace taw {

// Returns true when every check passed.
[[nodiscard]] bool run_game_self_test(const kiln::GpuContext& gpu);

// The game UI (PLAN 10.3c): the shipped font atlas, text measuring, batch overflow, a HUD-overlaid frame and a
// swapchain rebuild, on the real window; validation and GPU-memory checks cover the test's lifetime. Call when
// nothing else renders to the window. Returns true when every check passed.
[[nodiscard]] bool run_ui_self_test(kiln::GpuContext& gpu, kiln::Window& window);

} // namespace taw
