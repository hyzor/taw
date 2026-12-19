#pragma once

// Debug UI self test (PLAN 10.3b): Dear ImGui on the real window and swapchain. Run by `taw --self-test`.

namespace kiln {

class GpuContext;
class Window;

// Creates a Renderer and a DebugUi on `window`, draws frames with it closed and open (checking from a captured frame
// that its overlay reaches the image, and only while open), across a swapchain rebuild, then destroys both; the run's
// validation summary and the VMA leak check cover what they leave behind. Call when nothing else renders to the
// window. Returns true when every check passed.
[[nodiscard]] bool run_debug_ui_self_test(GpuContext& gpu, Window& window);

} // namespace kiln
