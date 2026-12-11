#pragma once

// Taw's self tests, run by `taw --self-test` after Kiln's: the marble's seeded look (CPU decoding, and glass.frag
// decoding the same values) and the glass optics through the production pipelines (kiln/render/test_support.hpp).

namespace kiln {
class GpuContext;
}

namespace taw {

// Returns true when every check passed.
[[nodiscard]] bool run_game_self_test(const kiln::GpuContext& gpu);

} // namespace taw
