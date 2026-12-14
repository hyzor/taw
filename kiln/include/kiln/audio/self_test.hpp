#pragma once

// Audio self tests (CPU only, no sound card needed): a prepared loop wraps without a seam and keeps its level, a voice's
// gain glides instead of jumping and mixing doesn't allocate, a missing audio backend fails cleanly, and SDL's dummy
// backend runs the mixing callback. Run by `taw --self-test`.

namespace kiln {

// Returns true when every check passed.
[[nodiscard]] bool run_audio_self_test();

} // namespace kiln
