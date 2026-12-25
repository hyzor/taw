#pragma once

// Render-side self tests, by topic (src/render/tests/): they run on the real device and report each check through
// kiln::log. Run by `taw --self-test`.

#include <span>
#include <string_view>

namespace kiln {

class GpuContext;
namespace testing {
class Checker;
} // namespace testing

struct RenderTopic {
    std::string_view name;
    void (*run)(const GpuContext& gpu, testing::Checker& checker);
};

[[nodiscard]] std::span<const RenderTopic> render_test_topics();

class Window;

// Presentation on `window`'s real swapchain (PLAN 10.2l): a FIFO Renderer whose frame_ready() never blocks, frames
// started from its early-acquired images, and a swapchain rebuild and a shutdown while it holds one, validation clean.
// Call when nothing else renders to the window. Returns true when every check passed.
[[nodiscard]] bool run_presentation_self_test(GpuContext& gpu, Window& window);

} // namespace kiln
