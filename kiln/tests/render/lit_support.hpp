#pragma once

// A small lit scene (two boxes) drawn through the production pipelines, shared by the render self tests.

#include "references.hpp"

#include "kiln/render/ambient_occlusion.hpp"
#include "kiln/render/environment.hpp"
#include "kiln/render/gpu_context.hpp"
#include "kiln/render/gpu_memory.hpp"
#include "kiln/render/mesh.hpp"
#include "kiln/render/mesh_draw.hpp"
#include "kiln/render/motion_vectors.hpp"
#include "kiln/render/pipeline.hpp"
#include "kiln/render/reflection_probe.hpp"
#include "kiln/render/scene_color.hpp"
#include "kiln/render/shadow.hpp"
#include "kiln/render/sky_draw.hpp"
#include "kiln/render/temporal_resolve.hpp"
#include "kiln/render/test_support.hpp"
#include "kiln/render/upload.hpp"


#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace kiln::render_tests {

using testing::Checker;

// GPU resources for test_lit_meshes(), created together so the test body stays short.
struct LitTestResources {
    MeshPool pool;
    Buffer frame_data;
    Image output;
    Image depth;
    PipelineCache cache;
    Environment environment;
    ShadowMap shadow_map; // cleared (no shadows) unless a test draws into it
    LitPipelines pipelines;
    MeshRange box;
    std::uint32_t pattern_material = 0; // transparent, with sun_transmittance_test.frag
};

[[nodiscard]] std::optional<LitTestResources> create_lit_test_resources(const GpuContext& gpu, Checker& c, VkExtent2D extent);

// Renders a near red box (model `near_model`) and then a larger green box (z from -4.5 to -1.5, x and y within
// ±1.5) behind it through record_mesh_draws(), the renderer's recording path, after drawing them into the shadow map
// with record_shadow_pass() if `shadows`. `extra` draws are appended to the list. Returns every pixel, row after row;
// empty on failure.
[[nodiscard]] std::vector<glm::vec4> render_lit_box_pixels(const GpuContext& gpu, Checker& c, LitTestResources& r, VkExtent2D extent,
    const glm::mat4& near_model, const MaterialParams& near_material,
    bool shadows, std::span<const MeshDraw> extra = {});

// render_lit_box_pixels() without shadows: the centre and a corner pixel. Empty on failure.
[[nodiscard]] std::optional<std::array<glm::vec3, 2>> render_lit_boxes(const GpuContext& gpu, Checker& c, LitTestResources& r,
    VkExtent2D extent, const glm::mat4& near_model,
    const MaterialParams& near_material);

} // namespace kiln::render_tests
