#pragma once

// Render-side self tests: exercise GPU memory (and, as they are added, uploads and pipelines) on the real
// device and report each check through kiln::log. Run by `taw --self-test`.

namespace kiln {

class GpuContext;

// Returns true when every check passed.
[[nodiscard]] bool run_render_self_test(const GpuContext& gpu);

} // namespace kiln
