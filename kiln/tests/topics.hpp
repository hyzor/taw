#pragma once

// Kiln's self tests by topic, listed in main.cpp for `kiln-tests [topic]`. They run on the real device and log each
// check through kiln::log.

#include "kiln/render/test_support.hpp"

namespace kiln {

class GpuContext;
class Window;

namespace render_tests { // render/, one file each

using testing::Checker;

void core_tests(const GpuContext& gpu, Checker& c);
void gpu_tests(const GpuContext& gpu, Checker& c);
void meshes_tests(const GpuContext& gpu, Checker& c);
void camera_tests(const GpuContext& gpu, Checker& c);
void taa_tests(const GpuContext& gpu, Checker& c);
void motion_tests(const GpuContext& gpu, Checker& c);
void sky_tests(const GpuContext& gpu, Checker& c);
void environment_tests(const GpuContext& gpu, Checker& c);
void materials_tests(const GpuContext& gpu, Checker& c);
void reflections_tests(const GpuContext& gpu, Checker& c);
void shadows_tests(const GpuContext& gpu, Checker& c);

} // namespace render_tests

// The topics below return true when every check passed.

namespace physics {
// CPU only: Jolt through kiln::physics behaves physically (resting height, bounce, rolling without slipping), its
// rounded shapes match procgen's meshes, fast bodies don't tunnel, and stepping makes no heap allocations. Needs a
// live physics::Runtime.
[[nodiscard]] bool run_physics_self_test();
} // namespace physics

// Gamepad driven through pump_events() by SDL's virtual controllers, so it needs no hardware.
[[nodiscard]] bool run_platform_self_test(Window& window);

// CPU only, no sound card needed: a prepared loop wraps without a seam and keeps its level, a voice's gain glides
// instead of jumping and mixing doesn't allocate, a missing audio backend fails cleanly, and SDL's dummy backend runs
// the mixing callback.
[[nodiscard]] bool run_audio_self_test();

// Particles: the simulation (CPU), one sprite drawn offscreen, and the renderer's pass on `window`, with and without
// temporal anti-aliasing. Call when nothing else renders to the window.
[[nodiscard]] bool run_particles_self_test(GpuContext& gpu, Window& window);

// Presentation on `window`'s real swapchain: a FIFO Renderer whose frame_ready() never blocks, frames started from its
// early-acquired images, and a swapchain rebuild and a shutdown while it holds one, validation clean. Call when
// nothing else renders to the window.
[[nodiscard]] bool run_presentation_self_test(GpuContext& gpu, Window& window);

// Dear ImGui on the real window: creates a Renderer and a DebugUi, draws frames with it closed and open (checking from
// a captured frame that its overlay reaches the image, and only while open), across a swapchain rebuild, then destroys
// both; the run's validation summary and the VMA leak check cover what they leave behind. Call when nothing else
// renders to the window.
[[nodiscard]] bool run_debug_ui_self_test(GpuContext& gpu, Window& window);

} // namespace kiln
