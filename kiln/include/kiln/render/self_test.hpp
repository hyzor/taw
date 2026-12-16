#pragma once

// Render-side self tests: exercise GPU memory (and, as they are added, uploads and pipelines) on the real
// device and report each check through kiln::log. Run by `taw --self-test`.

namespace kiln {

class GpuContext;

// Returns true when every check passed.
[[nodiscard]] bool run_render_self_test(const GpuContext& gpu);

class Window;

// Presentation on `window`'s real swapchain (PLAN 10.2l): a FIFO Renderer whose frame_ready() never blocks, frames
// started from its early-acquired images, and a swapchain rebuild and a shutdown while it holds one, validation clean.
// Call when nothing else renders to the window. Returns true when every check passed.
[[nodiscard]] bool run_presentation_self_test(GpuContext& gpu, Window& window);

} // namespace kiln
