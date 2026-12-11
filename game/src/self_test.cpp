#include "self_test.hpp"

#include "marble_look.hpp"

#include <kiln/core/log.hpp>
#include <kiln/procgen/box.hpp>
#include <kiln/procgen/icosphere.hpp>
#include <kiln/render/camera.hpp>
#include <kiln/render/environment.hpp>
#include <kiln/render/gpu_context.hpp>
#include <kiln/render/gpu_memory.hpp>
#include <kiln/render/mesh.hpp>
#include <kiln/render/mesh_draw.hpp>
#include <kiln/render/pipeline.hpp>
#include <kiln/render/scene_color.hpp>
#include <kiln/render/shadow.hpp>
#include <kiln/render/test_support.hpp>
#include <kiln/render/upload.hpp>

#include <glm/common.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <glm/vector_relational.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <format>
#include <limits>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace taw {
namespace {

using kiln::testing::Checker;

constexpr VkExtent2D kExtent{.width = 65, .height = 65};
constexpr std::size_t kPixelCount = std::size_t{kExtent.width} * kExtent.height;
constexpr std::size_t kCentre = kPixelCount / 2;
constexpr VkFormat kFormat = VK_FORMAT_R32G32B32A32_SFLOAT;
// Camera on +Z looking down -Z at a unit glass sphere at the origin, a backdrop box behind it (front face z = -2.5).
constexpr glm::vec3 kCameraPosition{0.0f, 0.0f, 5.0f};
constexpr float kBackdropZ = -2.5f;

// glass_backdrop_test.frag's color at world point `p` (scale 1).
glm::vec3 backdrop_color(glm::vec3 p)
{
    return {0.4f + (0.1f * p.x), 0.5f + (0.1f * p.y), 0.3f + (0.02f * p.z)};
}

void test_marble_looks(Checker& c)
{
    kiln::log::info("Self test: marble looks from seeds (CPU)");
    bool in_range = true;
    bool deterministic = true;
    std::array<int, 3> ribbon_counts{};
    std::array<int, kMarblePalettes.size()> palettes{};
    std::array<int, kMarbleTints.size()> tints{};
    std::uint32_t differing_neighbours = 0;
    constexpr std::uint32_t kSeeds = 1000;
    for (std::uint32_t seed = 0; seed < kSeeds; ++seed) {
        const MarbleLook look = marble_look(seed);
        const MarbleLook again = marble_look(seed);
        deterministic = deterministic && look.ribbons == again.ribbons && look.palette == again.palette &&
                        look.twist == again.twist && look.thickness == again.thickness && look.tint == again.tint;
        in_range = in_range && look.ribbons >= 2 && look.ribbons <= 4 && look.palette < kMarblePalettes.size() &&
                   look.tint < kMarbleTints.size() && std::abs(look.twist) <= 3.0f && look.thickness >= 0.025f &&
                   look.thickness <= 0.07f && look.core >= 0.0f && look.core <= 0.6f && look.reach >= 0.35f &&
                   look.reach <= 0.65f;
        if (!in_range) {
            break;
        }
        ++ribbon_counts[look.ribbons - 2];
        ++palettes[look.palette];
        ++tints[look.tint];
        const MarbleLook next = marble_look(seed + 1);
        if (next.palette != look.palette || next.ribbons != look.ribbons || next.twist != look.twist) {
            ++differing_neighbours;
        }
    }
    c.check(deterministic, "a seed always decodes to the same look");
    c.check(in_range, "decoded looks stay in range (2-4 ribbons, palette, tint, twist, thickness, core, reach)");
    const auto all_used = [](std::span<const int> counts) {
        for (const int count : counts) {
            if (count == 0) {
                return false;
            }
        }
        return true;
    };
    c.check(all_used(ribbon_counts) && all_used(palettes) && all_used(tints),
            "every ribbon count, palette and tint occurs among the first 1000 seeds");
    c.check(differing_neighbours == kSeeds, "neighbouring seeds give different marbles");
}

struct GlassTestResources {
    kiln::MeshPool pool;
    kiln::Buffer frame_data;
    kiln::Image output;
    kiln::Image depth;
    kiln::Image copy;
    kiln::SceneSamplers samplers;
    kiln::PipelineCache cache;
    kiln::Environment environment;
    kiln::ShadowMap shadow_map;
    kiln::LitPipelines pipelines;
    std::uint32_t glass = 0;
    std::uint32_t backdrop = 0;
    kiln::MeshRange sphere;
    kiln::MeshRange box;
};

std::optional<GlassTestResources> create_glass_test_resources(const kiln::GpuContext& gpu, Checker& c)
{
    const kiln::MeshData sphere_data = kiln::procgen::icosphere(5);
    const kiln::MeshData box_data = kiln::procgen::box(glm::vec3{1.0f});
    auto pool = kiln::MeshPool::create(
        gpu, {.max_vertices = static_cast<std::uint32_t>(sphere_data.vertices.size() + box_data.vertices.size()),
              .max_indices = static_cast<std::uint32_t>(sphere_data.indices.size() + box_data.indices.size())});
    auto frame_data = kiln::Buffer::create(gpu, {.size = sizeof(kiln::FrameData),
                                                 .usage = VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                                 .memory = kiln::MemoryUsage::Dynamic,
                                                 .debug_name = "glass test frame data"});
    auto output = kiln::Image::create(gpu, {.format = kFormat,
                                            .extent = kExtent,
                                            .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                                                     VK_IMAGE_USAGE_TRANSFER_SRC_BIT | kiln::kSceneColorTargetUsage,
                                            .debug_name = "glass test output"});
    auto depth = kiln::Image::create(gpu, {.format = VK_FORMAT_D32_SFLOAT,
                                           .extent = kExtent,
                                           .usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT |
                                                    kiln::kSceneDepthTargetUsage,
                                           .aspect = VK_IMAGE_ASPECT_DEPTH_BIT,
                                           .debug_name = "glass test depth"});
    auto copy = kiln::Image::create(gpu, {.format = kFormat,
                                          .extent = kExtent,
                                          .usage = kiln::kSceneColorCopyUsage,
                                          .debug_name = "glass test scene color copy"});
    auto samplers = kiln::SceneSamplers::create(gpu);
    auto cache = kiln::PipelineCache::create(gpu, {});
    if (!c.expect(pool, "mesh pool created") || !c.expect(frame_data, "frame data buffer created") ||
        !c.expect(output, "output image created") || !c.expect(depth, "depth image created") ||
        !c.expect(copy, "scene color copy created") || !c.expect(samplers, "scene samplers created") ||
        !c.expect(cache, "pipeline cache created")) {
        return std::nullopt;
    }
    // A white environment: whatever the glass reflects or refracts into the environment is 1.
    auto environment = kiln::Environment::create(gpu, *cache,
                                                 {.size = 16,
                                                  .irradiance_size = 8,
                                                  .specular_size = 16,
                                                  .specular_mips = 5,
                                                  .brdf_lut_size = 16,
                                                  .uniform_radiance = glm::vec3{1.0f}});
    auto shadow_map = kiln::ShadowMap::create(gpu, *cache, {.size = 16});
    if (!c.expect(environment, "uniform white environment generated") ||
        !c.expect(shadow_map, "shadow map created")) {
        return std::nullopt;
    }
    auto pipelines = kiln::create_lit_pipelines(gpu, *cache, kFormat, VK_FORMAT_D32_SFLOAT, "glass test lit");
    if (!c.expect(pipelines, "lit pipelines created")) {
        return std::nullopt;
    }
    auto glass = kiln::add_lit_material(
        gpu, *cache, *pipelines,
        {.fragment_shader = "glass.frag", .debug_name = "glass test glass", .pass = kiln::MaterialPass::Transparent});
    auto backdrop = kiln::add_lit_material(
        gpu, *cache, *pipelines, {.fragment_shader = "glass_backdrop_test.frag", .debug_name = "glass test backdrop"});
    if (!c.expect(glass, "glass material (transparent) added") || !c.expect(backdrop, "backdrop material added")) {
        return std::nullopt;
    }
    kiln::UploadBatch upload{gpu};
    auto sphere = pool->add(upload, sphere_data);
    auto box = pool->add(upload, box_data);
    if (!c.expect(sphere, "icosphere added") || !c.expect(box, "box added")) {
        return std::nullopt;
    }
    auto uploaded = upload.submit();
    if (!c.expect(uploaded, "meshes uploaded")) {
        return std::nullopt;
    }
    return GlassTestResources{.pool = std::move(*pool),
                              .frame_data = std::move(*frame_data),
                              .output = std::move(*output),
                              .depth = std::move(*depth),
                              .copy = std::move(*copy),
                              .samplers = std::move(*samplers),
                              .cache = std::move(*cache),
                              .environment = std::move(*environment),
                              .shadow_map = std::move(*shadow_map),
                              .pipelines = std::move(*pipelines),
                              .glass = *glass,
                              .backdrop = *backdrop,
                              .sphere = *sphere,
                              .box = *box};
}

// Renders the backdrop (brightness `backdrop`) and, if `glass_params` is set, the glass sphere through the
// transparent pass. Returns every pixel, row after row; empty on failure.
std::vector<glm::vec4> render_glass(const kiln::GpuContext& gpu, Checker& c, GlassTestResources& r, float backdrop,
                                    std::optional<glm::vec4> glass_params)
{
    const glm::mat4 backdrop_model =
        glm::scale(glm::translate(glm::mat4{1.0f}, glm::vec3{0.0f, 0.0f, kBackdropZ - 0.5f}),
                   glm::vec3{6.0f, 6.0f, 0.5f});
    const std::array draws{
        kiln::MeshDraw{.model = glm::mat4{1.0f},
                       .mesh = r.sphere,
                       .material = r.glass,
                       .params = glass_params.value_or(glm::vec4{0.0f})},
        kiln::MeshDraw{.model = backdrop_model,
                       .mesh = r.box,
                       .material = r.backdrop,
                       .params = {backdrop, 0.0f, 0.0f, 0.0f}},
    };
    const VkDeviceAddress frame_data = r.frame_data.device_address();
    const kiln::SceneInputs inputs = r.samplers.inputs(r.copy, r.depth);
    const auto opaque = [&](VkCommandBuffer cmd) {
        kiln::record_mesh_draws(cmd, r.pipelines, r.pool, r.environment, r.shadow_map, frame_data, draws);
    };
    const auto transparent = [&](VkCommandBuffer cmd) {
        if (glass_params) {
            kiln::record_mesh_draws(cmd, r.pipelines, r.pool, r.environment, r.shadow_map, frame_data, draws,
                                    kiln::MaterialPass::Transparent, inputs);
        }
    };
    const std::vector<std::byte> bytes =
        kiln::testing::read_back(gpu, c, kPixelCount * sizeof(glm::vec4), [&](VkCommandBuffer cmd, VkBuffer dst) {
            kiln::testing::record_offscreen_scene_test(cmd, dst, r.output, r.depth, r.copy, opaque, transparent);
        });
    std::vector<glm::vec4> pixels;
    if (bytes.size() == kPixelCount * sizeof(glm::vec4)) {
        pixels.resize(kPixelCount);
        std::memcpy(pixels.data(), bytes.data(), bytes.size());
    }
    return pixels;
}

bool close(glm::vec3 a, glm::vec3 b, float tolerance)
{
    return glm::all(glm::lessThanEqual(glm::abs(a - b), glm::vec3{tolerance}));
}

std::string_view format_vec(std::string& buffer, glm::vec3 v)
{
    buffer = std::format("({:.4f}, {:.4f}, {:.4f})", v.x, v.y, v.z);
    return buffer;
}

// glass.frag through the production path (a transparent material after record_scene_color_capture()), against
// what optics says for a unit sphere in front of a known backdrop, with no sun and a white environment:
//   - the seed decodes on the GPU to the CPU's MarbleLook (debug output);
//   - IOR 1 and look strength 0: the glass is invisible (no reflection, no bending, no absorption);
//   - IOR 1.5: the centre ray passes straight through, so the centre shows the point straight behind, weighted by
//     (1 - F0)² for the two surfaces, plus F0 of the white environment; with a black backdrop only F0 = 0.04 remains;
//   - off centre, the image through the ball is flipped: to the right of the centre it shows what lies to the left.
void test_glass(const kiln::GpuContext& gpu, Checker& c)
{
    kiln::log::info("Self test: glass marble (glass.frag through the transparent pass)");
    auto resources = create_glass_test_resources(gpu, c);
    if (!resources) {
        return;
    }
    GlassTestResources& r = *resources;
    const kiln::Camera camera{.position = kCameraPosition};
    const kiln::FrameData data =
        kiln::make_frame_data(camera, 1.0f, kiln::SunLight{.direction = {0.0f, 1.0f, 0.0f}, .color = glm::vec3{0.0f}},
                              0.0f);
    if (r.frame_data.write(std::as_bytes(std::span{&data, 1})) != VK_SUCCESS) {
        c.check(false, "frame data written");
        return;
    }

    bool decoded = true;
    for (const std::uint32_t seed : {0U, 1U, 7U, 12345U, kMaxMarbleSeed}) {
        const std::vector<glm::vec4> pixels = render_glass(gpu, c, r, 1.0f, glass_params(seed, kGlassIor, 1.0f, 1.0f));
        if (pixels.empty()) {
            return;
        }
        const MarbleLook look = marble_look(seed);
        const glm::vec4 expected{static_cast<float>(look.ribbons), look.twist, look.thickness,
                                 static_cast<float>(look.palette)};
        const glm::vec4 actual = pixels[kCentre];
        decoded = decoded && glm::all(glm::lessThanEqual(glm::abs(actual - expected), glm::vec4{1e-5f}));
        kiln::log::info("         seed {:8}: GPU ({}, {:.5f}, {:.5f}, {}), CPU ({}, {:.5f}, {:.5f}, {})", seed,
                        actual.x, actual.y, actual.z, actual.w, look.ribbons, look.twist, look.thickness,
                        look.palette);
    }
    c.check(decoded, "glass.frag decodes each seed to the CPU's MarbleLook");

    const std::vector<glm::vec4> backdrop = render_glass(gpu, c, r, 1.0f, std::nullopt);
    const std::vector<glm::vec4> invisible = render_glass(gpu, c, r, 1.0f, glass_params(1, 1.0f, 0.0f));
    const std::vector<glm::vec4> glass = render_glass(gpu, c, r, 1.0f, glass_params(1, kGlassIor, 0.0f));
    const std::vector<glm::vec4> black = render_glass(gpu, c, r, 0.0f, glass_params(1, kGlassIor, 0.0f));
    if (backdrop.empty() || invisible.empty() || glass.empty() || black.empty()) {
        return;
    }

    float worst = 0.0f;
    for (std::size_t i = 0; i < kPixelCount; ++i) {
        const float error = glm::length(glm::vec3{invisible[i]} - glm::vec3{backdrop[i]});
        worst = std::isfinite(error) ? std::max(worst, error) : std::numeric_limits<float>::infinity(); // NaN fails
    }
    kiln::log::info("         IOR 1, clear: worst pixel difference from the backdrop alone {:.2e}", worst);
    c.check(worst < 1e-4f, "glass with IOR 1 and no look passes the scene through unchanged");

    constexpr float kF0 = 0.04f; // ((1.5 - 1) / (1.5 + 1))²
    std::string a;
    std::string b;
    const glm::vec3 straight_behind = backdrop_color({0.0f, 0.0f, kBackdropZ});
    const glm::vec3 expected_centre = (kF0 * glm::vec3{1.0f}) + ((1.0f - kF0) * (1.0f - kF0) * straight_behind);
    const glm::vec3 centre{glass[kCentre]};
    kiln::log::info("         IOR 1.5, centre: {}, expected {}", format_vec(a, centre), format_vec(b, expected_centre));
    c.check(close(centre, expected_centre, 1e-3f),
            "with IOR 1.5 the centre shows the point straight behind (through two surfaces, plus F0 reflection)");
    const glm::vec3 black_centre{black[kCentre]};
    kiln::log::info("         black backdrop, centre: {}", format_vec(a, black_centre));
    c.check(close(black_centre, glm::vec3{kF0}, 1e-3f), "Fresnel at normal incidence is 0.04 (IOR 1.5)");

    // Inside the sphere's image (radius ~11 pixels at this distance), 6 pixels either side of the centre.
    constexpr std::size_t kSide = 6;
    const glm::vec3 right{glass[kCentre + kSide]};
    const glm::vec3 left{glass[kCentre - kSide]};
    const glm::vec3 plain_right{backdrop[kCentre + kSide]};
    const glm::vec3 plain_left{backdrop[kCentre - kSide]};
    kiln::log::info("         red left/right of centre: through glass {:.4f} / {:.4f}, backdrop {:.4f} / {:.4f}",
                    left.r, right.r, plain_left.r, plain_right.r);
    c.check(plain_right.r > plain_left.r && right.r < left.r,
            "the image through the ball is flipped (right of the centre shows what lies to the left)");
}

} // namespace

bool run_game_self_test(const kiln::GpuContext& gpu)
{
    Checker checker;
    test_marble_looks(checker);
    test_glass(gpu, checker);
    if (checker.failures() == 0) {
        kiln::log::info("Taw self test: all checks passed");
        return true;
    }
    kiln::log::error("Taw self test: {} check(s) failed", checker.failures());
    return false;
}

} // namespace taw
