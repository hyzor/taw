// Lit materials, against the CPU references: dielectrics, clear coat, conductors, and the scene colour glass refracts.

#include "references.hpp"
#include "lit_support.hpp"
#include "topics.hpp"

#include "kiln/core/log.hpp"
#include "kiln/render/ambient_occlusion.hpp"
#include "kiln/render/camera.hpp"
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
#include "kiln/render/vulkan.hpp"

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/vector_relational.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <format>
#include <initializer_list>
#include <numbers>
#include <optional>
#include <ranges>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace kiln::render_tests {
namespace {

using testing::read_back;
using testing::record_offscreen_scene_test;

// brdf.glsl's Conductor.
struct ConductorParams {
    glm::vec3 f0{1.0f};
    glm::vec3 tint{1.0f};
    float roughness = 0.5f;
    float anisotropy = 0.0f;
};

constexpr float kF82Cosine = 1.0f / 7.0f;

// CPU copies of brdf.glsl's conductor functions.
glm::vec3 schlick_reference(glm::vec3 f0, float cosine)
{
    return f0 + ((1.0f - f0) * std::pow(1.0f - cosine, 5.0f));
}

glm::vec3 f82_factor_reference(glm::vec3 f0, glm::vec3 tint)
{
    return schlick_reference(f0, kF82Cosine) * (1.0f - tint) / (kF82Cosine * std::pow(1.0f - kF82Cosine, 6.0f));
}

glm::vec3 f82_reference(glm::vec3 f0, glm::vec3 tint, float cosine)
{
    return schlick_reference(f0, cosine) - (f82_factor_reference(f0, tint) * cosine * std::pow(1.0f - cosine, 6.0f));
}

float d_anisotropic_reference(float n_dot_h, float t_dot_h, float b_dot_h, float at, float ab)
{
    const glm::vec3 d{ab * t_dot_h, at * b_dot_h, at * ab * n_dot_h};
    const float w = at * ab / glm::dot(d, d);
    return at * ab * w * w / std::numbers::pi_v<float>;
}

glm::vec2 conductor_alphas_reference(const ConductorParams& m, float min_alpha)
{
    constexpr float kMinRoughness = 0.045f;
    const float roughness = std::clamp(m.roughness, kMinRoughness, 1.0f);
    const float alpha = roughness * roughness;
    const float anisotropy = std::clamp(m.anisotropy, -1.0f, 1.0f);
    return glm::max(alpha * glm::vec2{1.0f + anisotropy, 1.0f - anisotropy},
                    glm::vec2{std::max(kMinRoughness * kMinRoughness, min_alpha)});
}

glm::vec3 conductor_brdf_reference(const ConductorParams& m, glm::vec3 n, glm::vec3 t, glm::vec3 v, glm::vec3 l,
                                   float min_alpha)
{
    const float n_dot_l = glm::dot(n, l);
    if (n_dot_l <= 0.0f) {
        return glm::vec3{0.0f};
    }
    const glm::vec3 b = glm::cross(n, t);
    const glm::vec3 h = glm::normalize(l + v);
    const glm::vec3 tv{glm::dot(t, v), glm::dot(b, v), std::max(glm::dot(n, v), 1e-4f)};
    const glm::vec3 tl{glm::dot(t, l), glm::dot(b, l), n_dot_l};
    const glm::vec2 alphas = conductor_alphas_reference(m, min_alpha);
    const float d =
        d_anisotropic_reference(std::max(glm::dot(n, h), 0.0f), glm::dot(t, h), glm::dot(b, h), alphas.x, alphas.y);
    const float view = tl.z * glm::length(glm::vec3{alphas.x * tv.x, alphas.y * tv.y, tv.z});
    const float light = tv.z * glm::length(glm::vec3{alphas.x * tl.x, alphas.y * tl.y, tl.z});
    const float visibility = 0.5f / (view + light);
    return d * visibility * f82_reference(m.f0, m.tint, std::max(glm::dot(v, h), 0.0f)) * n_dot_l;
}

// CPU copy of lit_conductor.frag in the lit tests' setup (no shadow map): the sun alone.
glm::vec3 conductor_lit_reference(const FrameData& frame, const ConductorParams& m, glm::vec3 position, glm::vec3 n,
                                  glm::vec3 t)
{
    const glm::vec3 v = glm::normalize(glm::vec3{frame.camera_position} - position);
    const glm::vec3 l{frame.sun_direction};
    return conductor_brdf_reference(m, n, t, v, l, kSunSinRadius) * glm::vec3{frame.sun_color} *
           sun_occlusion_reference(frame, position, n, l);
}

// Checks the centre pixel of render_lit_boxes() against the CPU lighting reference for the near box's front face:
// back-face culling (an inside face would get no direct light), reverse-Z depth testing (the far box is drawn after
// the near one and must lose), and the lighting math. Runs with a normal and a mirrored (negative X scale) near box:
// the mirrored one must render identically, through the clockwise-front-face pipeline.
void test_lit_meshes(const GpuContext& gpu, Checker& c)
{
    log::info("Self test: lit meshes (culling, depth, lighting, mirrored models)");
    constexpr VkExtent2D kExtent{.width = 33, .height = 33};
    auto resources = create_lit_test_resources(gpu, c, kExtent);
    if (!resources) {
        return;
    }
    LitTestResources& r = *resources;

    // Camera on +Z looking at the origin; the sun shines from the camera's side, onto the boxes' +Z faces.
    const Camera camera{.position = {0.0f, 0.0f, 5.0f}};
    const SunLight sun{.direction = {0.0f, 0.3f, 1.0f}, .color = glm::vec3{3.0f}};
    const FrameData data = make_frame_data(camera, 1.0f, sun, 0.0f);
    if (r.frame_data.write(std::as_bytes(std::span{&data, 1})) != VK_SUCCESS) {
        c.check(false, "frame data written");
        return;
    }
    const MaterialParams near_material{.albedo = {0.8f, 0.1f, 0.1f}, .roughness = 0.4f};
    // The centre pixel looks straight down -Z onto the near box's +Z face at z = 0.5.
    const glm::vec3 expected = lit_reference(data, near_material, {0.0f, 0.0f, 0.5f}, {0.0f, 0.0f, 1.0f});
    for (const bool mirrored : {false, true}) {
        const glm::mat4 near_model = glm::scale(glm::mat4{1.0f}, glm::vec3{mirrored ? -0.5f : 0.5f, 0.5f, 0.5f});
        const auto pixels = render_lit_boxes(gpu, c, r, kExtent, near_model, near_material);
        if (!pixels) {
            return;
        }
        const auto [centre, corner] = *pixels;
        log::info("         {:8}: centre ({:.4f}, {:.4f}, {:.4f}), reference ({:.4f}, {:.4f}, {:.4f})",
                  mirrored ? "mirrored" : "normal", centre.r, centre.g, centre.b, expected.r, expected.g, expected.b);
        const glm::vec3 error = glm::abs(centre - expected) / glm::max(expected, glm::vec3{0.05f});
        c.check(glm::all(glm::lessThan(error, glm::vec3{1e-3f})),
                mirrored ? "mirrored near box: centre pixel is its lit front face"
                         : "centre pixel is the near box's lit front face (culling, depth and lighting match)");
        c.check(corner == glm::vec3{0.0f}, "pixels outside the boxes keep the clear color");
    }
}

// The physically based BRDF (brdf.glsl through lit.frag) on the GPU against the CPU reference, for a sweep of
// materials and geometry: the near box is turned about Y so its front face sees the camera at different angles (n·v),
// and the sun is placed per case, including the exact mirror direction (the highlight peak, n·h = 1) for a medium
// and a very smooth surface (the latter clamped to the sun disk's lobe width), grazing light, and light from behind.
void test_brdf(const GpuContext& gpu, Checker& c)
{
    log::info("Self test: physically based BRDF (GPU vs CPU reference)");
    constexpr VkExtent2D kExtent{.width = 33, .height = 33};
    auto resources = create_lit_test_resources(gpu, c, kExtent);
    if (!resources) {
        return;
    }
    LitTestResources& r = *resources;

    struct Case {
        std::string_view name;
        float turn;          // radians about +Y; the front face normal is (sin, 0, cos)
        glm::vec3 sun;       // towards the sun; zero: the mirror direction of the view about the normal
        MaterialParams material;
    };
    constexpr glm::vec3 kMirror{0.0f};
    const std::array cases{
        Case{.name = "rough dielectric", .turn = 0.3f, .sun = {0.4f, 0.5f, 1.0f},
             .material = {.albedo = {0.7f, 0.5f, 0.3f}, .roughness = 1.0f}},
        Case{.name = "peak, medium", .turn = 0.5f, .sun = kMirror,
             .material = {.albedo = {0.2f, 0.4f, 0.8f}, .roughness = 0.3f}},
        Case{.name = "peak, smooth (sun lobe)", .turn = 0.5f, .sun = kMirror,
             .material = {.albedo = {0.2f, 0.4f, 0.8f}, .roughness = 0.1f}},
        Case{.name = "metal, off-peak", .turn = -0.4f, .sun = {-0.2f, 0.6f, 1.0f},
             .material = {.albedo = {0.95f, 0.64f, 0.54f}, .roughness = 0.35f, .metallic = 1.0f}},
        Case{.name = "grazing view", .turn = 1.3f, .sun = {0.0f, 1.0f, 0.4f},
             .material = {.albedo = {0.5f, 0.5f, 0.5f}, .roughness = 0.6f, .metallic = 0.5f}},
        Case{.name = "sun behind", .turn = 0.0f, .sun = {0.0f, 0.2f, -1.0f},
             .material = {.albedo = {0.6f, 0.6f, 0.6f}, .roughness = 0.2f}},
    };
    const Camera camera{.position = {0.0f, 0.0f, 5.0f}};
    const glm::vec3 view{0.0f, 0.0f, 1.0f}; // towards the camera from the centre pixel's surface point
    for (const Case& test : cases) {
        const glm::vec3 normal{std::sin(test.turn), 0.0f, std::cos(test.turn)};
        const glm::vec3 sun_direction =
            test.sun == kMirror ? (2.0f * glm::dot(normal, view) * normal) - view : glm::normalize(test.sun);
        const FrameData data =
            make_frame_data(camera, 1.0f, SunLight{.direction = sun_direction, .color = glm::vec3{3.0f}}, 0.0f);
        if (r.frame_data.write(std::as_bytes(std::span{&data, 1})) != VK_SUCCESS) {
            c.check(false, "frame data written");
            return;
        }
        // Wide and thin, so the centre ray still meets the front face when it is turned far (n·v down to 0.27); the
        // non-uniform scale also exercises the normal matrix.
        const glm::mat4 near_model = glm::scale(glm::rotate(glm::mat4{1.0f}, test.turn, glm::vec3{0.0f, 1.0f, 0.0f}),
                                                glm::vec3{3.0f, 3.0f, 0.5f});
        const auto pixels = render_lit_boxes(gpu, c, r, kExtent, near_model, test.material);
        if (!pixels) {
            return;
        }
        // The centre ray (down -Z from the camera) meets the turned front face, n·p = 0.5, at z = 0.5 / cos(turn).
        const glm::vec3 position{0.0f, 0.0f, 0.5f / std::cos(test.turn)};
        const glm::vec3 expected = lit_reference(data, test.material, position, normal);
        const glm::vec3 actual = (*pixels)[0];
        log::info("         {:24}: centre ({:.4f}, {:.4f}, {:.4f}), reference ({:.4f}, {:.4f}, {:.4f})", test.name,
                  actual.r, actual.g, actual.b, expected.r, expected.g, expected.b);
        const glm::vec3 error = glm::abs(actual - expected) / glm::max(expected, glm::vec3{0.05f});
        c.check(glm::all(glm::lessThan(error, glm::vec3{1e-3f})),
                std::format("BRDF matches the CPU reference ({})", test.name));
    }
}

// A custom material through the production path: Kiln's lit_coated.frag, added with add_lit_material() as a game
// material would be, drawn by record_mesh_draws() with MeshDraw::material and params, against the CPU reference of
// the clear-coat model (direct and image-based). Also: a coat of strength 0 reproduces lit.frag, the coat changes the
// result clearly (so the test can't pass with it ignored), and a shader that doesn't exist is reported as an error.
void test_clear_coat(const GpuContext& gpu, Checker& c)
{
    log::info("Self test: custom material pipeline and clear coat (GPU vs CPU reference)");
    constexpr VkExtent2D kExtent{.width = 33, .height = 33};
    auto resources = create_lit_test_resources(gpu, c, kExtent);
    if (!resources) {
        return;
    }
    LitTestResources& r = *resources;
    const std::size_t materials_before = r.pipelines.materials.size(); // lit.frag and the resources' own
    auto coated = add_lit_material(gpu, r.cache, r.pipelines,
                                   {.fragment_shader = "lit_coated.frag", .debug_name = "self-test coated"});
    if (!c.expect(coated, "custom material (lit_coated.frag) added")) {
        return;
    }
    c.check(*coated == materials_before, "an added material gets the next index");
    auto missing = add_lit_material(gpu, r.cache, r.pipelines,
                                    {.fragment_shader = "no-such-shader.frag", .debug_name = "self-test missing"});
    c.check(!missing && r.pipelines.materials.size() == materials_before + 1,
            "a material whose shader doesn't exist fails without being added");

    struct Case {
        std::string_view name;
        float turn;    // radians about +Y; the front face normal is (sin, 0, cos)
        glm::vec3 sun; // towards the sun; zero: the mirror direction of the view about the normal
        MaterialParams material;
    };
    constexpr glm::vec3 kMirror{0.0f};
    // A rough red base, so the coat's sharp lobe and its environment reflection stand out.
    const auto base = [&](float coat, float coat_roughness) {
        return MaterialParams{.albedo = {0.6f, 0.15f, 0.1f}, .roughness = 0.8f, .coat = coat,
                              .coat_roughness = coat_roughness, .material = *coated};
    };
    const std::array cases{
        Case{.name = "coat peak", .turn = 0.5f, .sun = kMirror, .material = base(1.0f, 0.1f)},
        Case{.name = "coat off-peak", .turn = -0.3f, .sun = {0.4f, 0.5f, 1.0f}, .material = base(1.0f, 0.3f)},
        Case{.name = "half coat, grazing view", .turn = 1.2f, .sun = {0.0f, 1.0f, 0.4f}, .material = base(0.5f, 0.2f)},
        Case{.name = "no coat (= lit.frag)", .turn = 0.5f, .sun = kMirror, .material = base(0.0f, 0.1f)},
    };
    const Camera camera{.position = {0.0f, 0.0f, 5.0f}};
    const glm::vec3 view{0.0f, 0.0f, 1.0f}; // towards the camera from the centre pixel's surface point
    for (const Case& test : cases) {
        const glm::vec3 normal{std::sin(test.turn), 0.0f, std::cos(test.turn)};
        const glm::vec3 sun_direction =
            test.sun == kMirror ? (2.0f * glm::dot(normal, view) * normal) - view : glm::normalize(test.sun);
        const FrameData data =
            make_frame_data(camera, 1.0f, SunLight{.direction = sun_direction, .color = glm::vec3{3.0f}}, 0.0f);
        if (r.frame_data.write(std::as_bytes(std::span{&data, 1})) != VK_SUCCESS) {
            c.check(false, "frame data written");
            return;
        }
        const glm::mat4 near_model = glm::scale(glm::rotate(glm::mat4{1.0f}, test.turn, glm::vec3{0.0f, 1.0f, 0.0f}),
                                                glm::vec3{3.0f, 3.0f, 0.5f});
        const auto pixels = render_lit_boxes(gpu, c, r, kExtent, near_model, test.material);
        if (!pixels) {
            return;
        }
        const glm::vec3 position{0.0f, 0.0f, 0.5f / std::cos(test.turn)};
        const glm::vec3 expected = lit_reference(data, test.material, position, normal);
        MaterialParams uncoated = test.material;
        uncoated.coat = 0.0f;
        const glm::vec3 without_coat = lit_reference(data, uncoated, position, normal);
        const glm::vec3 actual = (*pixels)[0];
        log::info("         {:24}: centre ({:.4f}, {:.4f}, {:.4f}), reference ({:.4f}, {:.4f}, {:.4f})", test.name,
                  actual.r, actual.g, actual.b, expected.r, expected.g, expected.b);
        const glm::vec3 error = glm::abs(actual - expected) / glm::max(expected, glm::vec3{0.05f});
        c.check(glm::all(glm::lessThan(error, glm::vec3{1e-3f})),
                std::format("custom material matches the CPU reference ({})", test.name));
        if (test.material.coat > 0.0f) {
            const float change = glm::length(expected - without_coat) / glm::length(without_coat);
            c.check(change > 0.02f, std::format("the coat changes the result ({}: {:.1f}%)", test.name, change * 100.0f));
        }
    }
}

// The conductor model (HANDBOOK A-053): brdf.glsl's anisotropic GGX and F82 Fresnel, through lit_conductor.frag as a
// custom material.
// CPU, on the reference functions:
//   - anisotropic GGX is a normalized distribution (∫ D (n·h) dω = 1) for isotropic and strongly stretched lobes, and
//     a white conductor's directional albedo (sun only) stays <= 1;
//   - F82 equals Schlick at normal incidence and with tint 1, and tint × Schlick at 82°.
// GPU against the CPU reference: isotropic with tint 1 (= lit.frag's metal), tinted, anisotropic at the peak and off
// it, and grazing; and the highlight stretching along the tangent, not the bitangent.
void test_conductor(const GpuContext& gpu, Checker& c)
{
    log::info("Self test: conductors (anisotropic GGX, F82 Fresnel; GPU vs CPU reference)");
    // ∫ D cos θh dω = ∫ D cos⁴θh dx dy over the slopes (x, y) of h = normalize(-x, -y, 1).
    for (const glm::vec2 alphas : {glm::vec2{0.3f, 0.3f}, glm::vec2{0.6f, 0.06f}, glm::vec2{0.05f, 0.4f}}) {
        constexpr int kGrid = 600;
        const glm::vec2 extent = 40.0f * alphas; // the slopes beyond hold < 0.1% of the distribution
        double sum = 0.0;
        for (int j = 0; j < kGrid; ++j) {
            for (int i = 0; i < kGrid; ++i) {
                const glm::vec2 slope =
                    ((glm::vec2{i, j} + 0.5f) / static_cast<float>(kGrid) * 2.0f - 1.0f) * extent;
                const glm::vec3 h = glm::normalize(glm::vec3{-slope, 1.0f});
                sum += static_cast<double>(d_anisotropic_reference(h.z, h.x, h.y, alphas.x, alphas.y) *
                                           std::pow(h.z, 4.0f));
            }
        }
        const double cell = 4.0 * static_cast<double>(extent.x * extent.y) / (kGrid * kGrid);
        const double integral = sum * cell;
        log::info("         anisotropic GGX at ({}, {}): ∫ D cos dω = {:.5f}", alphas.x, alphas.y, integral);
        c.check(std::abs(integral - 1.0) < 3e-3,
                std::format("anisotropic GGX ({}, {}) is normalized", alphas.x, alphas.y));
    }
    {
        // Directional albedo of a white, strongly anisotropic conductor for a few views: a stratified grid over the
        // hemisphere of light directions (cos θ, φ).
        constexpr int kGrid = 384;
        const ConductorParams white{.roughness = 0.6f, .anisotropy = 0.6f};
        float worst = 0.0f;
        for (const float view_angle : {0.0f, 0.6f, 1.2f}) {
            const glm::vec3 v{std::sin(view_angle), 0.0f, std::cos(view_angle)};
            double sum = 0.0;
            for (int j = 0; j < kGrid; ++j) {
                for (int i = 0; i < kGrid; ++i) {
                    const float z = (static_cast<float>(j) + 0.5f) / kGrid;
                    const float phi = 2.0f * std::numbers::pi_v<float> * (static_cast<float>(i) + 0.5f) / kGrid;
                    const float r = std::sqrt(1.0f - (z * z));
                    const glm::vec3 l{r * std::cos(phi), r * std::sin(phi), z};
                    sum += static_cast<double>(
                        conductor_brdf_reference(white, {0.0f, 0.0f, 1.0f}, {1.0f, 0.0f, 0.0f}, v, l, 0.0f).x);
                }
            }
            // The BRDF times n·l, integrated over dω = dz dφ.
            worst = std::max(worst, static_cast<float>(sum * 2.0 * std::numbers::pi / (kGrid * kGrid)));
        }
        log::info("         white anisotropic conductor: directional albedo at most {:.4f}", worst);
        c.check(worst <= 1.0f && worst > 0.8f, "a white anisotropic conductor reflects at most what it receives");
    }
    {
        const glm::vec3 f0{0.53f, 0.51f, 0.50f};
        const glm::vec3 tint{0.9f, 0.92f, 0.95f};
        const glm::vec3 at_normal = f82_reference(f0, tint, 1.0f);
        const glm::vec3 at_82 = f82_reference(f0, tint, kF82Cosine);
        const glm::vec3 untinted = f82_reference(f0, glm::vec3{1.0f}, 0.3f);
        c.check(glm::all(glm::lessThan(glm::abs(at_normal - f0), glm::vec3{1e-6f})) &&
                    glm::all(glm::lessThan(glm::abs(at_82 - (tint * schlick_reference(f0, kF82Cosine))),
                                           glm::vec3{1e-6f})) &&
                    glm::all(glm::lessThan(glm::abs(untinted - schlick_reference(f0, 0.3f)), glm::vec3{1e-6f})),
                "F82 Fresnel: f0 at normal incidence, tint x Schlick at 82 degrees, Schlick with tint 1");
    }

    constexpr VkExtent2D kExtent{.width = 33, .height = 33};
    auto resources = create_lit_test_resources(gpu, c, kExtent);
    if (!resources) {
        return;
    }
    LitTestResources& r = *resources;
    auto conductor = add_lit_material(gpu, r.cache, r.pipelines,
                                      {.fragment_shader = "lit_conductor.frag", .debug_name = "self-test conductor"});
    if (!c.expect(conductor, "conductor material (lit_conductor.frag) added")) {
        return;
    }
    struct Case {
        std::string_view name;
        float turn;      // radians about +Y; the front face normal is (sin, 0, cos), its tangent (cos, 0, -sin)
        glm::vec3 sun;   // towards the sun; zero: the mirror direction of the view about the normal
        float sun_power; // sun color (white)
        ConductorParams material;
    };
    constexpr glm::vec3 kMirror{0.0f};
    const glm::vec3 steel{0.53f, 0.51f, 0.50f};
    const glm::vec3 steel_tint{0.92f, 0.94f, 0.97f};
    const std::array cases{
        Case{.name = "isotropic, Schlick", .turn = 0.5f, .sun = kMirror, .sun_power = 3.0f,
             .material = {.f0 = steel, .roughness = 0.3f}},
        Case{.name = "tinted, off-peak", .turn = -0.4f, .sun = {-0.2f, 0.6f, 1.0f}, .sun_power = 3.0f,
             .material = {.f0 = steel, .tint = steel_tint, .roughness = 0.35f}},
        Case{.name = "anisotropic peak", .turn = 0.3f, .sun = kMirror, .sun_power = 3.0f,
             .material = {.f0 = steel, .tint = steel_tint, .roughness = 0.4f, .anisotropy = 0.8f}},
        Case{.name = "anisotropic, off-peak", .turn = -0.3f, .sun = {0.5f, 0.4f, 1.0f}, .sun_power = 3.0f,
             .material = {.f0 = {0.9f, 0.8f, 0.45f}, .tint = {1.0f, 0.97f, 0.85f}, .roughness = 0.5f,
                          .anisotropy = -0.6f}},
        Case{.name = "grazing view", .turn = 1.25f, .sun = {0.0f, 1.0f, 0.4f}, .sun_power = 3.0f,
             .material = {.f0 = steel, .tint = {0.7f, 0.8f, 0.9f}, .roughness = 0.6f, .anisotropy = 0.4f}},
    };
    const Camera camera{.position = {0.0f, 0.0f, 5.0f}};
    const glm::vec3 view{0.0f, 0.0f, 1.0f};
    // Renders the centre pixel of a conductor box turned by `turn` under `sun`; nullopt on failure.
    const auto render = [&](float turn, glm::vec3 sun_direction, float sun_power,
                            const ConductorParams& m) -> std::optional<glm::vec3> {
        const FrameData data = make_frame_data(
            camera, 1.0f, SunLight{.direction = sun_direction, .color = glm::vec3{sun_power}}, 0.0f);
        if (r.frame_data.write(std::as_bytes(std::span{&data, 1})) != VK_SUCCESS) {
            c.check(false, "frame data written");
            return std::nullopt;
        }
        const glm::mat4 model =
            glm::scale(glm::rotate(glm::mat4{1.0f}, turn, glm::vec3{0.0f, 1.0f, 0.0f}), glm::vec3{3.0f, 3.0f, 0.5f});
        const MaterialParams params{.albedo = m.f0, .roughness = m.roughness, .material = *conductor,
                                    .params = glm::vec4{m.tint, m.anisotropy}};
        const auto pixels = render_lit_boxes(gpu, c, r, kExtent, model, params);
        if (!pixels) {
            return std::nullopt;
        }
        return (*pixels)[0];
    };
    for (const Case& test : cases) {
        const glm::vec3 normal{std::sin(test.turn), 0.0f, std::cos(test.turn)};
        const glm::vec3 tangent{std::cos(test.turn), 0.0f, -std::sin(test.turn)};
        const glm::vec3 sun_direction =
            test.sun == kMirror ? (2.0f * glm::dot(normal, view) * normal) - view : glm::normalize(test.sun);
        const auto actual = render(test.turn, sun_direction, test.sun_power, test.material);
        if (!actual) {
            return;
        }
        const glm::vec3 position{0.0f, 0.0f, 0.5f / std::cos(test.turn)};
        const FrameData data = make_frame_data(
            camera, 1.0f, SunLight{.direction = sun_direction, .color = glm::vec3{test.sun_power}}, 0.0f);
        const glm::vec3 expected = conductor_lit_reference(data, test.material, position, normal, tangent);
        log::info("         {:24}: centre ({:.4f}, {:.4f}, {:.4f}), reference ({:.4f}, {:.4f}, {:.4f})", test.name,
                  actual->r, actual->g, actual->b, expected.r, expected.g, expected.b);
        const glm::vec3 error = glm::abs(*actual - expected) / glm::max(expected, glm::vec3{0.05f});
        c.check(glm::all(glm::lessThan(error, glm::vec3{1e-3f})),
                std::format("conductor matches the CPU reference ({})", test.name));
        if (test.material.anisotropy == 0.0f && test.material.tint == glm::vec3{1.0f}) {
            // An isotropic conductor with tint 1 is lit.frag's metal of albedo f0, less its ambient light.
            const MaterialParams params{.albedo = test.material.f0, .roughness = test.material.roughness,
                                        .metallic = 1.0f};
            const FrameData dark =
                make_frame_data(camera, 1.0f, SunLight{.direction = sun_direction, .color = glm::vec3{0.0f}}, 0.0f);
            const glm::vec3 metal =
                lit_reference(data, params, position, normal) - lit_reference(dark, params, position, normal);
            c.check(glm::length(metal - expected) < 1e-4f * glm::length(metal),
                    "an isotropic conductor with tint 1 is the metallic/roughness metal");
        }
    }
    // The highlight stretches along the tangent with anisotropy > 0: the sun 0.35 rad off the mirror direction
    // along the tangent lights the surface more than the same offset along the bitangent.
    const float turn = 0.4f;
    const glm::vec3 normal{std::sin(turn), 0.0f, std::cos(turn)};
    const glm::vec3 tangent{std::cos(turn), 0.0f, -std::sin(turn)};
    const glm::vec3 mirror = (2.0f * glm::dot(normal, view) * normal) - view;
    const glm::vec3 bitangent = glm::cross(normal, tangent);
    const ConductorParams brushed{.f0 = steel, .tint = steel_tint, .roughness = 0.3f, .anisotropy = 0.8f};
    const auto along_t = render(turn, glm::normalize(mirror + (0.35f * tangent)), 3.0f, brushed);
    const auto along_b = render(turn, glm::normalize(mirror + (0.35f * bitangent)), 3.0f, brushed);
    if (!along_t || !along_b) {
        return;
    }
    log::info("         sun off the peak along the tangent: {:.4f}, along the bitangent: {:.4f}", along_t->g,
              along_b->g);
    c.check(along_t->g > 4.0f * along_b->g,
            "anisotropy > 0 stretches the highlight along the tangent");
}

// The scene color capture through the production path: opaque boxes drawn by record_mesh_draws(), then
// record_scene_color_capture(), then the transparent pass of the same draw list. A transparent box covering the whole
// view with scene_copy_test.frag must reproduce the opaque image at every pixel (the copies, the resumed pass with
// color loaded, bindings 5 and 6) and report the opaque depth (the near box's distance at the centre, the sky in a
// corner).
// Two transparent markers check the depth state: one between the two opaque boxes shows (the opaque depth is tested,
// the covering box wrote none), one behind the near box doesn't. The opaque pass must skip the transparent draws.
void test_scene_color_capture(const GpuContext& gpu, Checker& c)
{
    log::info("Self test: scene color capture and transparent pass");
    constexpr VkExtent2D kExtent{.width = 33, .height = 33};
    auto resources = create_lit_test_resources(gpu, c, kExtent);
    if (!resources) {
        return;
    }
    LitTestResources& r = *resources;
    auto copy = Image::create(gpu, {.format = r.output.format(),
                                    .extent = kExtent,
                                    .usage = kSceneColorCopyUsage,
                                    .debug_name = "self-test scene color copy"});
    auto depth_copy = Image::create(gpu, {.format = VK_FORMAT_D32_SFLOAT,
                                          .extent = kExtent,
                                          .usage = kSceneDepthCopyUsage,
                                          .aspect = VK_IMAGE_ASPECT_DEPTH_BIT,
                                          .debug_name = "self-test scene depth copy"});
    auto samplers = SceneSamplers::create(gpu);
    auto material = add_lit_material(gpu, r.cache, r.pipelines,
                                     {.fragment_shader = "scene_copy_test.frag",
                                      .debug_name = "self-test scene copy",
                                      .pass = MaterialPass::Transparent});
    if (!c.expect(copy, "scene color copy created") || !c.expect(depth_copy, "scene depth copy created") ||
        !c.expect(samplers, "scene samplers created") ||
        !c.expect(material, "transparent material (scene_copy_test.frag) added")) {
        return;
    }
    const Camera camera{.position = {0.0f, 0.0f, 5.0f}};
    const FrameData data =
        make_frame_data(camera, 1.0f, SunLight{.direction = {0.0f, 0.3f, 1.0f}, .color = glm::vec3{3.0f}}, 0.0f);
    if (r.frame_data.write(std::as_bytes(std::span{&data, 1})) != VK_SUCCESS) {
        c.check(false, "frame data written");
        return;
    }
    const auto box_at = [](glm::vec3 position, glm::vec3 scale) {
        return glm::scale(glm::translate(glm::mat4{1.0f}, position), scale);
    };
    constexpr glm::vec4 kMarker{1.0f, 0.0f, 1.0f, 1.0f};
    // The visible marker sits at x = 1 in front of the far box (front face z = 0.2): pixel (22, 16).
    constexpr std::size_t kMarkerPixel = (16 * 33) + 22;
    const std::array draws{
        // A transparent draw first: the opaque pass must skip it (it would otherwise write the copy of nothing).
        MeshDraw{.model = box_at({0.0f, 0.0f, 2.5f}, {4.0f, 4.0f, 1.0f}), .mesh = r.box, .material = *material},
        MeshDraw{.model = box_at({0.0f, 0.0f, 0.0f}, glm::vec3{0.5f}), .mesh = r.box,
                 .color = {0.8f, 0.1f, 0.1f, 1.0f}},
        MeshDraw{.model = box_at({0.0f, 0.0f, -3.0f}, glm::vec3{1.5f}), .mesh = r.box,
                 .color = {0.1f, 0.8f, 0.1f, 1.0f}},
        MeshDraw{.model = box_at({1.0f, 0.0f, 0.0f}, glm::vec3{0.2f}), .mesh = r.box, .material = *material,
                 .params = kMarker},
        MeshDraw{.model = box_at({0.0f, 0.0f, -1.0f}, glm::vec3{0.2f}), .mesh = r.box, .material = *material,
                 .params = kMarker},
    };
    const SceneInputs inputs = samplers->inputs(*copy, *depth_copy);
    const std::size_t pixel_count = std::size_t{kExtent.width} * kExtent.height;
    const auto render = [&](bool transparent) {
        const auto opaque_pass = [&](VkCommandBuffer cmd) {
            record_mesh_draws(cmd, r.pipelines, r.pool, r.environment, r.shadow_map, r.frame_data.device_address(),
                              draws);
        };
        const auto transparent_pass = [&](VkCommandBuffer cmd) {
            if (transparent) {
                record_mesh_draws(cmd, r.pipelines, r.pool, r.environment, r.shadow_map,
                                  r.frame_data.device_address(), draws, MaterialPass::Transparent, inputs);
            }
        };
        const std::vector<std::byte> bytes =
            read_back(gpu, c, pixel_count * sizeof(glm::vec4), [&](VkCommandBuffer cmd, VkBuffer dst) {
                record_offscreen_scene_test(cmd, dst, r.output, r.depth, *copy, *depth_copy, opaque_pass,
                                            transparent_pass);
            });
        std::vector<glm::vec4> pixels;
        if (bytes.size() == pixel_count * sizeof(glm::vec4)) {
            pixels.resize(pixel_count);
            std::memcpy(pixels.data(), bytes.data(), bytes.size());
        }
        return pixels;
    };
    const std::vector<glm::vec4> opaque = render(false);
    const std::vector<glm::vec4> composed = render(true);
    if (opaque.empty() || composed.empty()) {
        return;
    }
    // Every pixel but the visible marker's (a few pixels around kMarkerPixel) must be the opaque image.
    std::size_t mismatches = 0;
    std::size_t marker_pixels = 0;
    for (std::size_t i = 0; i < pixel_count; ++i) {
        if (glm::vec3{composed[i]} == glm::vec3{kMarker}) {
            ++marker_pixels;
        } else if (glm::vec3{composed[i]} != glm::vec3{opaque[i]}) {
            ++mismatches;
        }
    }
    c.check(mismatches == 0, std::format("the transparent pass reproduces the opaque image from the copy ({} of {} "
                                         "pixels differ)", mismatches, pixel_count));
    c.check(marker_pixels > 0 && marker_pixels < 16, std::format("only the visible marker differs ({} pixels)",
                                                                 marker_pixels));
    c.check(glm::vec3{opaque[pixel_count / 2]} != glm::vec3{0.0f} && glm::vec3{opaque[kMarkerPixel]} != glm::vec3{0.0f},
            "the opaque pass drew the boxes (and skipped the transparent draws)");
    const float centre_distance = composed[pixel_count / 2].a;
    log::info("         centre: scene depth as distance {:.5f} (near box front face: 4.5)", centre_distance);
    c.check(std::abs(centre_distance - 4.5f) < 1e-4f, "scene depth at the centre is the near box's distance");
    c.check(composed[0].a > 1e29f, "scene depth where nothing was drawn is the sky");
    c.check(glm::vec3{composed[kMarkerPixel]} == glm::vec3{kMarker},
            "a transparent draw in front of opaque geometry shows (the covering transparent box wrote no depth)");
    c.check(glm::vec3{composed[pixel_count / 2]} == glm::vec3{opaque[pixel_count / 2]},
            "a transparent draw behind opaque geometry is depth-tested away");
}

// lit.frag reads the specular mip of its roughness (lod = roughness × (mips − 1)): the lit tests' uniform specular
// cube is cleared to a distinct color per mip, and a smooth-enough metal box (sun behind it: ambient only) must show
// mip 2's color at roughness 0.5 (lod 2) and the even blend of mips 2 and 3 at roughness 0.625 (lod 2.5). Reading
// mip 0 regardless, or mapping roughness to mips differently, fails here; the uniform tests can't see it.
void test_specular_mips(const GpuContext& gpu, Checker& c)
{
    log::info("Self test: specular mip selection by roughness");
    constexpr VkExtent2D kExtent{.width = 33, .height = 33};
    auto resources = create_lit_test_resources(gpu, c, kExtent);
    if (!resources) {
        return;
    }
    LitTestResources& r = *resources;
    const Image& specular = r.environment.specular();
    if (specular.mip_levels() != 5) {
        c.check(false, std::format("lit test specular cube has {} mips, expected 5", specular.mip_levels()));
        return;
    }
    // fp16-exact, and different in every channel from mip to mip.
    const auto mip_color = [](std::uint32_t mip) {
        const auto m = static_cast<float>(mip);
        return glm::vec3{0.125f * (m + 1.0f), 1.0f - (0.125f * m), 0.25f + (0.0625f * m)};
    };
    auto commands = OneShotCommands::begin(gpu);
    if (!c.expect(commands, "one-shot command buffer begun")) {
        return;
    }
    const auto transition = [&](VkImageLayout from, VkImageLayout to, VkPipelineStageFlags2 src_stage,
                                VkAccessFlags2 src_access, VkPipelineStageFlags2 dst_stage, VkAccessFlags2 dst_access) {
        const VkImageMemoryBarrier2 image_barrier{
            .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2,
            .srcStageMask = src_stage,
            .srcAccessMask = src_access,
            .dstStageMask = dst_stage,
            .dstAccessMask = dst_access,
            .oldLayout = from,
            .newLayout = to,
            .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
            .image = specular.handle(),
            .subresourceRange = {.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                                 .levelCount = specular.mip_levels(),
                                 .layerCount = specular.array_layers()},
        };
        const VkDependencyInfo dependency{.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
                                          .imageMemoryBarrierCount = 1,
                                          .pImageMemoryBarriers = &image_barrier};
        vkCmdPipelineBarrier2(commands->cmd(), &dependency);
    };
    transition(VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_2_NONE,
               VK_ACCESS_2_NONE, VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);
    for (std::uint32_t mip = 0; mip < specular.mip_levels(); ++mip) {
        const glm::vec3 color = mip_color(mip);
        const VkClearColorValue clear{.float32 = {color.r, color.g, color.b, 1.0f}};
        const VkImageSubresourceRange range{.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT,
                                            .baseMipLevel = mip,
                                            .levelCount = 1,
                                            .layerCount = specular.array_layers()};
        vkCmdClearColorImage(commands->cmd(), specular.handle(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clear, 1,
                             &range);
    }
    transition(VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
               VK_PIPELINE_STAGE_2_CLEAR_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT,
               VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
    if (!c.expect(commands->submit_and_wait(), "specular mips cleared")) {
        return;
    }

    const Camera camera{.position = {0.0f, 0.0f, 5.0f}};
    const FrameData data = make_frame_data(
        camera, 1.0f, SunLight{.direction = {0.0f, 0.2f, -1.0f}, .color = glm::vec3{3.0f}}, 0.0f); // sun behind
    if (r.frame_data.write(std::as_bytes(std::span{&data, 1})) != VK_SUCCESS) {
        c.check(false, "frame data written");
        return;
    }
    struct Case {
        float roughness;
        glm::vec3 radiance; // what the specular cube returns at lod = roughness × 4
    };
    const std::array cases{Case{.roughness = 0.5f, .radiance = mip_color(2)},
                           Case{.roughness = 0.625f, .radiance = (mip_color(2) + mip_color(3)) * 0.5f}};
    for (const Case& test : cases) {
        const MaterialParams material{.albedo = {0.9f, 0.9f, 0.9f}, .roughness = test.roughness, .metallic = 1.0f};
        const auto pixels =
            render_lit_boxes(gpu, c, r, kExtent, glm::scale(glm::mat4{1.0f}, glm::vec3{0.5f}), material);
        if (!pixels) {
            return;
        }
        const glm::vec3 expected =
            lit_reference(data, material, {0.0f, 0.0f, 0.5f}, {0.0f, 0.0f, 1.0f}, test.radiance);
        const glm::vec3 mip0 = lit_reference(data, material, {0.0f, 0.0f, 0.5f}, {0.0f, 0.0f, 1.0f}, mip_color(0));
        const glm::vec3 actual = (*pixels)[0];
        log::info("         roughness {:.3f}: centre ({:.4f}, {:.4f}, {:.4f}), reference ({:.4f}, {:.4f}, {:.4f}), "
                  "with mip 0 ({:.4f}, {:.4f}, {:.4f})",
                  test.roughness, actual.r, actual.g, actual.b, expected.r, expected.g, expected.b, mip0.r, mip0.g,
                  mip0.b);
        const glm::vec3 error = glm::abs(actual - expected) / glm::max(expected, glm::vec3{0.05f});
        c.check(glm::all(glm::lessThan(error, glm::vec3{2e-3f})),
                std::format("roughness {} reads the specular cube at lod {}", test.roughness, test.roughness * 4.0f));
    }
}

} // namespace

void materials_tests(const GpuContext& gpu, Checker& c)
{
    test_lit_meshes(gpu, c);
    test_brdf(gpu, c);
    test_clear_coat(gpu, c);
    test_conductor(gpu, c);
    test_specular_mips(gpu, c);
    test_scene_color_capture(gpu, c);
}

} // namespace kiln::render_tests
