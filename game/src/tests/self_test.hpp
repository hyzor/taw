#pragma once

// Every self test of Taw, by topic (Kiln's are in its own repository). Run by `taw --self-test [topic]`.

#include <string_view>

namespace kiln {
class GpuContext;
class Window;
} // namespace kiln

namespace taw {

// Runs every topic, or with `wanted` only those of that name (Kiln and Taw may each have one, e.g. "camera"). Returns
// true when every check passed. Call when nothing else renders to the window; needs a live physics::Runtime.
[[nodiscard]] bool run_self_tests(kiln::GpuContext& gpu, kiln::Window& window, std::string_view wanted);

} // namespace taw
