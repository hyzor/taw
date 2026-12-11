#pragma once

// Physics self tests (CPU only): Jolt through kiln::physics behaves physically (resting height, bounce, rolling
// without slipping), its rounded shapes match procgen's meshes, fast bodies don't tunnel, and stepping makes no heap
// allocations. Run by `taw --self-test`; needs a live physics::Runtime.

namespace kiln::physics {

// Returns true when every check passed.
[[nodiscard]] bool run_physics_self_test();

} // namespace kiln::physics
