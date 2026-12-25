#pragma once

// The render self tests' topics, one file each; topics.cpp lists them for `taw --self-test [topic]`.

#include "kiln/render/test_support.hpp"

namespace kiln {
class GpuContext;
} // namespace kiln

namespace kiln::render_tests {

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

} // namespace kiln::render_tests
