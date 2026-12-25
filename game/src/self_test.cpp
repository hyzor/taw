#include "self_test.hpp"

#include "benchmark.hpp"
#include "camera_turn.hpp"
#include "course_driver.hpp"
#include "course_files.hpp"
#include "course_generator.hpp"
#include "ghost.hpp"
#include "hash.hpp"
#include "hud.hpp"
#include "icons.hpp"
#include "level.hpp"
#include "marble.hpp"
#include "marble_look.hpp"
#include "menu.hpp"
#include "probe_anchor.hpp"
#include "progress.hpp"
#include "settings.hpp"
#include "run.hpp"
#include "shots.hpp"
#include "sounds.hpp"
#include "taw_game.hpp"
#include "wood.hpp"

#include <kiln/core/file.hpp>
#include <kiln/core/log.hpp>
#include <kiln/platform/events.hpp>
#include <kiln/platform/gamepad.hpp>
#include <kiln/platform/keyboard.hpp>
#include <kiln/platform/virtual_gamepad.hpp>
#include <kiln/platform/platform.hpp>
#include <kiln/platform/window.hpp>
#include <kiln/physics/physics.hpp>
#include <kiln/procgen/box.hpp>
#include <kiln/procgen/icosphere.hpp>
#include <kiln/procgen/rounded_prism.hpp>
#include <kiln/render/camera.hpp>
#include <kiln/render/environment.hpp>
#include <kiln/render/fly_camera.hpp>
#include <kiln/render/gpu_context.hpp>
#include <kiln/render/gpu_memory.hpp>
#include <kiln/render/mesh.hpp>
#include <kiln/render/mesh_draw.hpp>
#include <kiln/render/pipeline.hpp>
#include <kiln/render/renderer.hpp>
#include <kiln/render/scene_color.hpp>
#include <kiln/render/shadow.hpp>
#include <kiln/render/test_support.hpp>
#include <kiln/render/upload.hpp>
#include <kiln/ui/ui.hpp>

#include <glm/common.hpp>
#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>
#include <glm/vector_relational.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <numbers>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <limits>
#include <numeric>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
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
    std::array<int, 4> ribbon_counts{};
    std::array<int, kMarbleCores.size()> cores{};
    std::array<int, 5> threads{};
    std::array<int, kMarblePalettes.size()> palettes{};
    std::array<int, kMarbleTints.size()> tints{};
    std::uint32_t differing_neighbours = 0;
    constexpr std::uint32_t kSeeds = 1000;
    for (std::uint32_t seed = 0; seed < kSeeds; ++seed) {
        const MarbleLook look = marble_look(seed);
        const MarbleLook again = marble_look(seed);
        deterministic = deterministic && look.ribbons == again.ribbons && look.palette == again.palette &&
                        look.twist == again.twist && look.thickness == again.thickness && look.tint == again.tint;
        in_range = in_range && look.ribbons >= 3 && look.ribbons <= 6 && look.palette < kMarblePalettes.size() &&
                   look.tint < kMarbleTints.size() && std::abs(look.twist) >= 1.2f && std::abs(look.twist) <= 3.8f &&
                   look.thickness >= 0.025f && look.thickness <= 0.07f && look.core < kMarbleCores.size() &&
                   look.core_radius >= 0.07f && look.core_radius <= 0.26f && look.threads <= 4 &&
                   look.reach >= 0.55f && look.reach <= 0.74f;
        if (!in_range) {
            break;
        }
        ++ribbon_counts[look.ribbons - 3];
        ++cores[look.core];
        ++threads[look.threads];
        ++palettes[look.palette];
        ++tints[look.tint];
        const MarbleLook next = marble_look(seed + 1);
        if (next.palette != look.palette || next.ribbons != look.ribbons || next.twist != look.twist) {
            ++differing_neighbours;
        }
    }
    c.check(deterministic, "a seed always decodes to the same look");
    c.check(in_range,
            "decoded looks stay in range (3-6 ribbons, palette, tint, twist, thickness, core, threads, reach)");
    const auto all_used = [](std::span<const int> counts) {
        for (const int count : counts) {
            if (count == 0) {
                return false;
            }
        }
        return true;
    };
    c.check(all_used(ribbon_counts) && all_used(palettes) && all_used(tints) && all_used(cores) &&
                all_used(threads),
            "every ribbon count, palette, tint, core and thread count occurs among the first 1000 seeds");
    c.check(differing_neighbours == kSeeds, "neighbouring seeds give different marbles");
}

struct GlassTestResources {
    kiln::MeshPool pool;
    kiln::Buffer frame_data;
    kiln::Image output;
    kiln::Image depth;
    kiln::Image copy;
    kiln::Image depth_copy;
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
    auto depth_copy = kiln::Image::create(gpu, {.format = VK_FORMAT_D32_SFLOAT,
                                                .extent = kExtent,
                                                .usage = kiln::kSceneDepthCopyUsage,
                                                .aspect = VK_IMAGE_ASPECT_DEPTH_BIT,
                                                .debug_name = "glass test scene depth copy"});
    auto samplers = kiln::SceneSamplers::create(gpu);
    auto cache = kiln::PipelineCache::create(gpu, {});
    if (!c.expect(pool, "mesh pool created") || !c.expect(frame_data, "frame data buffer created") ||
        !c.expect(output, "output image created") || !c.expect(depth, "depth image created") ||
        !c.expect(copy, "scene color copy created") || !c.expect(depth_copy, "scene depth copy created") ||
        !c.expect(samplers, "scene samplers created") ||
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
                              .depth_copy = std::move(*depth_copy),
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
// transparent pass, at `opacity` (the race ghost's fade, PLAN 10.7). Returns every pixel, row after row; empty on
// failure.
std::vector<glm::vec4> render_glass(const kiln::GpuContext& gpu, Checker& c, GlassTestResources& r, float backdrop,
                                    std::optional<glm::vec4> glass_params, bool backdrop_present = true,
                                    float backdrop_offset_x = 0.0f, float opacity = 1.0f)
{
    const glm::mat4 backdrop_model =
        glm::scale(glm::translate(glm::mat4{1.0f}, glm::vec3{backdrop_offset_x, 0.0f, kBackdropZ - 0.5f}),
                   glm::vec3{6.0f, 6.0f, 0.5f});
    const std::array draws{
        kiln::MeshDraw{.model = glm::mat4{1.0f},
                       .mesh = r.sphere,
                       .color = glm::vec4{1.0f, 1.0f, 1.0f, opacity},
                       .material = r.glass,
                       .params = glass_params.value_or(glm::vec4{0.0f})},
        // Scaled to nothing when absent: the scene copy then holds only the clear colour at sky depth.
        kiln::MeshDraw{.model = backdrop_present ? backdrop_model : glm::scale(glm::mat4{1.0f}, glm::vec3{0.0f}),
                       .mesh = r.box,
                       .material = r.backdrop,
                       .params = {backdrop, 0.0f, 0.0f, 0.0f}},
    };
    const VkDeviceAddress frame_data = r.frame_data.device_address();
    const kiln::SceneInputs inputs = r.samplers.inputs(r.copy, r.depth_copy);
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
            kiln::testing::record_offscreen_scene_test(cmd, dst, r.output, r.depth, r.copy, r.depth_copy, opaque,
                                                       transparent);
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
//     (1 - F0)² for the two surfaces, plus what both sides reflect of the white environment, F0 + F0 (1 - F0)²: all
//     that remains with a black backdrop;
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
    for (const std::uint32_t seed : {0U, 1U, 7U, 12345U, kNamedMarbleFirst - 1U, kNamedMarbleFirst, kNamedMarbleFirst + 4U,
                                     kNamedMarbleFirst + 7U, kMaxMarbleSeed}) {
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
    // The white environment at the centre: off the near side, and off the far side's inside, out through the near one.
    constexpr float kReflected = kF0 + ((1.0f - kF0) * kF0 * (1.0f - kF0));
    std::string a;
    std::string b;
    const glm::vec3 straight_behind = backdrop_color({0.0f, 0.0f, kBackdropZ});
    const glm::vec3 expected_centre = (kReflected * glm::vec3{1.0f}) + ((1.0f - kF0) * (1.0f - kF0) * straight_behind);
    const glm::vec3 centre{glass[kCentre]};
    kiln::log::info("         IOR 1.5, centre: {}, expected {}", format_vec(a, centre), format_vec(b, expected_centre));
    c.check(close(centre, expected_centre, 1e-3f),
            "with IOR 1.5 the centre shows the point straight behind (through two surfaces, plus F0 reflection)");
    // The ghost's fade (PLAN 10.7): opacity 0 is the backdrop alone, a half blends the glass and the backdrop.
    const std::vector<glm::vec4> faded = render_glass(gpu, c, r, 1.0f, glass_params(1, kGlassIor, 0.0f), true, 0.0f, 0.5f);
    const std::vector<glm::vec4> gone = render_glass(gpu, c, r, 1.0f, glass_params(1, kGlassIor, 0.0f), true, 0.0f, 0.0f);
    if (faded.empty() || gone.empty()) {
        return;
    }
    float gone_worst = 0.0f;
    for (std::size_t i = 0; i < kPixelCount; ++i) {
        const float error = glm::length(glm::vec3{gone[i]} - glm::vec3{backdrop[i]});
        gone_worst = std::isfinite(error) ? std::max(gone_worst, error) : std::numeric_limits<float>::infinity();
    }
    const glm::vec3 expected_faded = glm::mix(glm::vec3{backdrop[kCentre]}, centre, 0.5f);
    kiln::log::info("         opacity 0: worst difference from the backdrop {:.2e}; 0.5, centre {}, expected {}",
                    gone_worst, format_vec(a, glm::vec3{faded[kCentre]}), format_vec(b, expected_faded));
    c.check(gone_worst < 1e-4f && close(glm::vec3{faded[kCentre]}, expected_faded, 1e-3f),
            "glass opacity fades the marble into the scene behind it (0: gone, 0.5: half the glass)");
    const glm::vec3 black_centre{black[kCentre]};
    kiln::log::info("         black backdrop, centre: {}", format_vec(a, black_centre));
    c.check(close(black_centre, glm::vec3{kReflected}, 1e-3f),
            "at normal incidence both sides of the ball reflect 0.04 (IOR 1.5)");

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

    // No backdrop: behind the ball is sky depth with the clear colour (black here; the visible sky and cloud
    // deck in the game). The refracted ray must take that sky colour from the copy, not the white environment:
    // substituting the environment -- whose below-horizon hemisphere is near-black ground -- is what made the
    // marble's upper half read dark grey against the bright cloud sea (G-046). Only the F0 reflection of the
    // environment remains at the centre.
    const std::vector<glm::vec4> sky = render_glass(gpu, c, r, 1.0f, glass_params(1, kGlassIor, 0.0f), false);
    if (sky.empty()) {
        return;
    }
    const glm::vec3 sky_centre{sky[kCentre]};
    kiln::log::info("         sky behind, centre: {}", format_vec(a, sky_centre));
    c.check(close(sky_centre, glm::vec3{kReflected}, 1e-3f),
            "sky-depth pixels refract the copy's sky colour, not the environment");

    // A platform edge behind the ball: the backdrop shifted so its edge runs through the centre, sky (black
    // clear) on the other side. The refracted edge must cross-fade over neighbouring pixels, not flip in one
    // pixel between the copy's backdrop and the fallback -- that hard validation switch drew a straight seam
    // down the marble where a platform edge sat behind it (G-048). The backdrop alone jumps by ~0.4 in red
    // across the edge; through the glass no adjacent pair inside the ball may jump by as much.
    // The box has half-extents 1 and X scale 6, so offset 6 puts its left edge at x = 0, through the
    // centre; offset 3 would put it at x = -3, clear of every refracted ray sampled below.
    constexpr float kEdgeOffsetX = 6.0f;
    const std::vector<glm::vec4> plain_edge = render_glass(gpu, c, r, 1.0f, std::nullopt, true, kEdgeOffsetX);
    const std::vector<glm::vec4> edge =
        render_glass(gpu, c, r, 1.0f, glass_params(1, kGlassIor, 0.0f), true, kEdgeOffsetX);
    if (plain_edge.empty() || edge.empty()) {
        return;
    }
    float worst_jump = 0.0f;
    float plain_worst_jump = 0.0f;
    float plain_min_red = std::numeric_limits<float>::max();
    float plain_max_red = std::numeric_limits<float>::lowest();
    float glass_min_red = std::numeric_limits<float>::max();
    float glass_max_red = std::numeric_limits<float>::lowest();
    for (std::size_t x = 24; x < 41; ++x) {
        const std::size_t i = (std::size_t{32} * kExtent.width) + x;
        worst_jump = std::max(worst_jump, std::abs(edge[i + 1].r - edge[i].r));
        plain_worst_jump = std::max(plain_worst_jump, std::abs(plain_edge[i + 1].r - plain_edge[i].r));
        plain_min_red = std::min(plain_min_red, plain_edge[i].r);
        plain_max_red = std::max(plain_max_red, plain_edge[i].r);
        glass_min_red = std::min(glass_min_red, edge[i].r);
        glass_max_red = std::max(glass_max_red, edge[i].r);
    }
    kiln::log::info("         backdrop edge alone: red {:.4f}..{:.4f}, worst adjacent jump {:.4f}; through glass: "
                    "red {:.4f}..{:.4f}, worst adjacent jump {:.4f}",
                    plain_min_red, plain_max_red, plain_worst_jump, glass_min_red, glass_max_red, worst_jump);
    c.check(plain_min_red < 0.05f && plain_max_red > 0.35f && plain_worst_jump > 0.25f,
            "the sampled region really straddles the backdrop edge (sky and backdrop, one hard jump)");
    c.check(glass_max_red - glass_min_red > 0.15f,
            "the edge is visible through the glass across the sampled region");
    c.check(worst_jump < 0.25f, "a backdrop edge refracts as a cross-fade, not a one-pixel seam");
}

// A small level using every piece type and every ramp direction.
constexpr std::string_view kTestLevel = R"(
name = "Test"
[start]
position = [0, 0, 0]
[goal]                       # on the platform along X: a line spans the platform it is on
position = [10, 0.5, 0]
direction = "right"
[[platform]]
position = [0, 0, -1.75]
size = [3, 0.3, 6.5]
[[platform]]                 # along X: planks run along its longer side
position = [10, 0.5, 0]       # clear of the ramps, so the ramp checks below only see ramp vertices
size = [9.5, 0.2, 2]
[[ramp]]
position = [0, 0, -5]
width = 3
length = 4
rise = 1
[[ramp]]
position = [2, 0, 0]
width = 1.5
length = 2.5
rise = 0.5
thickness = 0.2
direction = "right"
[[ramp]]
position = [-2, 0, 0]
width = 1
length = 2
rise = 0.4
direction = "left"
[[ramp]]
position = [0, 0, 3]
width = 1
length = 2
rise = 0.4
direction = "back"
[[block]]
position = [0.6, 1, -10.8]
size = [0.8, 0.8, 0.8]
)";

// The sharp (unrounded) axis-aligned bounds of a collision shape.
Bounds sharp_bounds(const CollisionShape& shape)
{
    glm::vec3 half = shape.half_extents;
    if (shape.kind == CollisionShape::Kind::Ramp) {
        half = {shape.ramp.width * 0.5f, (shape.ramp.low_height + shape.ramp.rise) * 0.5f, shape.ramp.length * 0.5f};
    }
    Bounds b = kEmptyBounds;
    for (int corner = 0; corner < 8; ++corner) {
        const glm::vec3 local{(corner & 1) != 0 ? half.x : -half.x, (corner & 2) != 0 ? half.y : -half.y,
                              (corner & 4) != 0 ? half.z : -half.z};
        const glm::vec3 p = shape.centre + (shape.rotation * local);
        b.min = glm::min(b.min, p);
        b.max = glm::max(b.max, p);
    }
    return b;
}

void test_level_parsing(Checker& c)
{
    kiln::log::info("Taw self test: level files");
    auto level = parse_level(kTestLevel, "test.toml");
    if (const Level* l = c.expect(level, "a valid level parses")) {
        c.check(l->name == "Test" && l->platforms.size() == 2 && l->ramps.size() == 4 && l->blocks.size() == 1 &&
                    !l->kill_height.has_value() && l->camera_yaw == 0.0f,
                "the level's name and pieces are read, with default kill height and camera heading");
        c.check(l->goal.position == glm::vec3{10.0f, 0.5f, 0.0f} && l->goal.across == glm::vec3{0.0f, 0.0f, 1.0f} && l->platforms[1].size == glm::vec3{9.5f, 0.2f, 2.0f},
                "positions and sizes are read (integers as numbers)");
        c.check(l->ramps[0].direction == Direction::Forward && l->ramps[0].thickness == Ramp{}.thickness &&
                    l->ramps[1].direction == Direction::Right && l->ramps[1].thickness == 0.2f &&
                    l->ramps[2].direction == Direction::Left && l->ramps[3].direction == Direction::Back,
                "ramp directions and thickness are read, with defaults");
    }

    // Each broken level must fail with the file, the line of the problem and a message naming it.
    struct BadLevel {
        std::string_view what;
        std::string_view text;
        std::string_view expected; // part of the error message
    };
    constexpr std::string_view kValid = "[start]\nposition = [0, 0, 0]\n[goal]\nposition = [0, 0, 0]\n";
    const std::array bad_levels{
        BadLevel{.what = "syntax error", .text = "[start\n", .expected = "bad.toml:1:"},
        BadLevel{.what = "unknown top-level key",
                 .text = "heigth = 2\n",
                 .expected = "bad.toml:1:1: unknown key 'heigth' in the level"},
        BadLevel{.what = "unknown piece key",
                 .text = "[[platform]]\nposition = [0, 0, 0]\nsize = [1, 1, 1]\nhieght = 1\n",
                 .expected = "bad.toml:4:1: unknown key 'hieght' in a [[platform]]"},
        BadLevel{.what = "missing key",
                 .text = "[[platform]]\nposition = [0, 0, 0]\n",
                 .expected = "is missing 'size'"},
        BadLevel{.what = "wrong type",
                 .text = "[[platform]]\nposition = [0, 0, 0]\nsize = \"big\"\n",
                 .expected = "bad.toml:3:8: 'size' must be an array [x, y, z]"},
        BadLevel{.what = "short vector",
                 .text = "[[block]]\nposition = [0, 0]\nsize = [1, 1, 1]\n",
                 .expected = "'position' must be an array"},
        BadLevel{.what = "out of range",
                 .text = "[[platform]]\nposition = [0, 0, 0]\nsize = [3, 0.3, 6000]\n",
                 .expected = "'size' = 6000 is out of range"},
        BadLevel{.what = "negative size",
                 .text = "[[block]]\nposition = [0, 0, 0]\nsize = [1, -1, 1]\n",
                 .expected = "out of range"},
        BadLevel{.what = "bad direction",
                 .text = "[[platform]]\nposition = [0, 0, 0]\nsize = [1, 1, 1]\n[[ramp]]\nposition = [0, 0, 0]\n"
                         "width = 1\nlength = 2\nrise = 1\ndirection = \"up\"\n",
                 .expected = "bad.toml:9:13: 'direction' must be"},
        BadLevel{.what = "too steep",
                 .text = "[[ramp]]\nposition = [0, 0, 0]\nwidth = 1\nlength = 1\nrise = 5\n",
                 .expected = "'rise' = 5"},
        BadLevel{.what = "single table for pieces",
                 .text = "[platform]\nposition = [0, 0, 0]\nsize = [1, 1, 1]\n",
                 .expected = "must be written as [[platform]] tables"},
        BadLevel{.what = "no platforms", .text = "", .expected = "needs at least one [[platform]]"},
        BadLevel{.what = "camera heading out of range",
                 .text = "camera_yaw = 400\n[[platform]]\nposition = [0, 0, 0]\nsize = [1, 1, 1]\n",
                 .expected = "bad.toml:1:14: 'camera_yaw' = 400 is out of range"},
        BadLevel{.what = "view without a camera",
                 .text = "[[view]]\nname = \"v\"\ntarget = [0, 0, -1]\nmarble = [0, 0, 0]\n",
                 .expected = "a [[view]] is missing 'camera'"},
        BadLevel{.what = "view without a name",
                 .text = "[[view]]\ncamera = [0, 1, 0]\ntarget = [0, 0, -1]\nmarble = [0, 0, 0]\n",
                 .expected = "a [[view]] is missing 'name'"},
        BadLevel{.what = "view with an empty name",
                 .text = "[[view]]\nname = \"\"\ncamera = [0, 1, 0]\ntarget = [0, 0, -1]\nmarble = [0, 0, 0]\n",
                 .expected = "bad.toml:2:8: 'name' must be a non-empty string"},
        BadLevel{.what = "view looking at its own camera",
                 .text = "[[view]]\nname = \"v\"\ncamera = [0, 1, 0]\ntarget = [0, 1, 0]\nmarble = [0, 0, 0]\n",
                 .expected = "'target' must differ from its 'camera'"},
        BadLevel{.what = "view name that would split a table cell",
                 .text = "[[view]]\nname = \"a | b\"\ncamera = [0, 1, 0]\ntarget = [0, 0, -1]\nmarble = [0, 0, 0]\n",
                 .expected = "bad.toml:2:8: 'name' may only use letters, digits"},
        BadLevel{.what = "view looking straight down",
                 .text = "[[view]]\nname = \"v\"\ncamera = [0, 10, 0]\ntarget = [0, 0, 0]\nmarble = [0, 0, 0]\n",
                 .expected = "a [[view]]'s direction may be at most 85.9 degrees up or down"},
        BadLevel{.what = "two views with one name",
                 .text = "[[view]]\nname = \"v\"\ncamera = [0, 1, 3]\ntarget = [0, 0, 0]\nmarble = [0, 0, 0]\n"
                         "[[view]]\nname = \"v\"\ncamera = [0, 1, 3]\ntarget = [0, 0, 0]\nmarble = [0, 0, 0]\n",
                 .expected = "bad.toml:6:1: a second [[view]] named 'v'"},
        BadLevel{.what = "too large",
                 .text = "[[platform]]\nposition = [0, 0, 0]\nsize = [200, 0.3, 200]\n",
                 .expected = "the level is too large"},
    };
    for (const BadLevel& bad : bad_levels) {
        // The valid start/goal go last, so the broken part keeps its line numbers.
        const std::string text = std::string{bad.text} + std::string{kValid};
        auto parsed = parse_level(text, "bad.toml");
        const bool ok = !parsed && parsed.error().starts_with("bad.toml:") &&
                        parsed.error().find(bad.expected) != std::string::npos;
        c.check(ok, std::format("rejected with a clear error: {}", bad.what));
        if (!ok) {
            kiln::log::error("         got: {}", parsed ? std::string{"(parsed)"} : parsed.error());
        }
    }
    // --screenshot passes any finite floats: a direction past float range must not slip through as horizontal.
    c.check(!check_view_direction(glm::vec3{0.0f}, glm::vec3{0.0f, 1e30f, 0.0f}) &&
                !check_view_direction(glm::vec3{0.0f}, glm::vec3{1e30f, 0.0f, 0.0f}) &&
                check_view_direction(glm::vec3{0.0f, 2.0f, 6.0f}, glm::vec3{0.0f, 0.5f, 0.0f}),
            "a view direction out of float range is rejected, an ordinary one accepted");
    // F12 logs whatever the fly camera shows, up to its pitch limit: that pose, rounded as logged, must be accepted.
    const float limit = kiln::FlySettings{}.max_pitch;
    const auto ahead = [](float pitch) { return glm::vec3{0.0f, std::sin(pitch), -std::cos(pitch)} * 10.0f; };
    const glm::vec3 logged = glm::round(ahead(limit) * 1000.0f) / 1000.0f;
    c.check(check_view_direction(glm::vec3{0.0f}, logged) && check_view_direction(glm::vec3{0.0f}, -logged) &&
                !check_view_direction(glm::vec3{0.0f}, ahead(limit + 0.01f)),
            "a view at the fly camera's pitch limit is accepted (as logged), a steeper one rejected");
    auto missing = parse_level("[start]\nposition = [0, 0, 0]\n[[platform]]\nposition = [0,0,0]\nsize = [1,1,1]\n",
                               "bad.toml");
    c.check(!missing && missing.error().find("[goal]") == std::string::npos &&
                missing.error().find("missing 'goal'") != std::string::npos,
            "rejected with a clear error: missing [goal]");
    auto turned = parse_level("camera_yaw = -90\n[[platform]]\nposition = [0, 0, 0]\nsize = [1, 1, 1]\n"
                              "[start]\nposition = [0, 0, 0]\n[goal]\nposition = [0, 0, 0]\n",
                              "turned.toml");
    c.check(turned && std::abs(turned->camera_yaw + (std::numbers::pi_v<float> / 2.0f)) < 1e-6f,
            "camera_yaw is read in degrees");
    c.check(turned && turned->views.empty(), "a level without [[view]]s has none");
    auto viewed = parse_level("[[platform]]\nposition = [0, 0, 0]\nsize = [1, 1, 1]\n"
                              "[start]\nposition = [0, 0, 0]\n[goal]\nposition = [0, 0, 0]\n"
                              "[[view]]\nname = \"first\"\ncamera = [0, 2, 3]\ntarget = [0, 0, -1]\nmarble = [1, 0, 0]\n"
                              "[[view]]\nname = \"second\"\ncamera = [4, 1, 0]\ntarget = [0, 1, 0]\nmarble = [0, 0, 0]\n",
                              "viewed.toml");
    c.check(viewed && viewed->views.size() == 2 && viewed->views[0].name == "first" &&
                viewed->views[0].camera == glm::vec3{0.0f, 2.0f, 3.0f} &&
                viewed->views[0].target == glm::vec3{0.0f, 0.0f, -1.0f} &&
                viewed->views[0].marble == glm::vec3{1.0f, 0.0f, 0.0f} && viewed->views[1].name == "second",
            "[[view]]s are read in file order: name, camera, target, marble");
    std::string crowded{"[[platform]]\nposition = [0, 0, 0]\nsize = [1, 1, 1]\n"
                        "[start]\nposition = [0, 0, 0]\n[goal]\nposition = [0, 0, 0]\n"};
    for (int i = 0; i < 65; ++i) {
        crowded += std::format("[[view]]\nname = \"v{}\"\n", i);
        crowded += "camera = [0, 1, 3]\ntarget = [0, 0, 0]\nmarble = [0, 0, 0]\n";
    }
    const auto revised = [](std::string_view value) {
        return parse_level(std::format("revision = {}\n{}", value, kTestLevel), "revision.toml");
    };
    auto revision_seven = revised("7");
    auto default_revision = parse_level(kTestLevel, "test.toml");
    c.check(revision_seven && revision_seven->revision == 7 && default_revision && default_revision->revision == 1,
            "a level's revision parses, and is 1 when absent");
    c.check(!revised("0") && !revised("2.0") && !revised("true") && !revised("\"3\"") && !revised("4294967296"),
            "a revision that isn't a positive 32-bit integer is rejected");
    // Difficulty and medals (PLAN 10.10, 10.5).
    const auto rated = [](std::string_view value) {
        return parse_level(std::format("difficulty = {}\n{}", value, kTestLevel), "rated.toml");
    };
    auto rated_five = rated("5");
    c.check(rated_five && rated_five->difficulty == std::uint8_t{5} && default_revision && !default_revision->difficulty &&
                !rated("0") && !rated("6") && !rated("2.0") && !rated("\"easy\""),
            "a difficulty is an integer from 1 to 5, and absent when not rated");
    c.check(difficulty_name(1) == "very easy" && difficulty_name(5) == "insane" && difficulty_name(0).empty() &&
                difficulty_name(6).empty(),
            "difficulties 1 to 5 have names");
    const auto with_medals = [](std::string_view keys) {
        return parse_level(std::format("{}\n[medals]\n{}\n", kTestLevel, keys), "medals.toml");
    };
    auto medals = with_medals("gold = 9\nsilver = 10.0\nbronze = 16.5\ncreator = 8.458");
    c.check(medals && medals->medals && medals->medals->gold == 9.0 && medals->medals->silver == 10.0 &&
                medals->medals->bronze == 16.5 && medals->medals->creator == 8.458 && !default_revision->medals,
            "[medals] parses, and is absent when not stated");
    c.check(!with_medals("gold = 9\nsilver = 10\nbronze = 16.5") &&
                !with_medals("gold = 9\nsilver = 9\nbronze = 16.5\ncreator = 8") &&
                !with_medals("gold = 9\nsilver = 10\nbronze = 16.5\ncreator = 9.5") &&
                !with_medals("gold = 9\nsilver = 10\nbronze = 16.5\ncreator = 0") &&
                !with_medals("gold = 9\nsilver = 10\nbronze = inf\ncreator = 8") &&
                !with_medals("gold = 9\nsilver = 10\nbronze = 16.5\ncreator = 8\nplatinum = 7"),
            "medal times missing, out of order, not positive, not finite or unknown are rejected");
    c.check(with_medals("creator = 8\ngold = 9\nsilver = 10\nbronze = 3600") &&
                !with_medals("creator = 8\ngold = 9\nsilver = 10\nbronze = 3600.5"),
            "a medal time is at most an hour");
    auto too_many = parse_level(crowded, "crowded.toml");
    c.check(!too_many && too_many.error().find("at most 64 [[view]]s") != std::string::npos,
            "a level with more than 64 [[view]]s is rejected (the frame tag holds the view index)");

    // The shipped levels must load (they're copied next to the executable).
    auto directory = levels_directory();
    if (const std::filesystem::path* dir = c.expect(directory, "the levels directory is found")) {
        auto shipped1 = load_level(*dir / "level1.toml");
        c.expect(shipped1, "level1.toml loads");
        auto shipped2 = load_level(*dir / "level2.toml");
        c.expect(shipped2, "level2.toml loads");
        auto shipped3 = load_level(*dir / "level3.toml");
        c.expect(shipped3, "level3.toml loads");
        auto shipped4 = load_level(*dir / "level4.toml");
        c.expect(shipped4, "level4.toml loads");
        auto shipped5 = load_level(*dir / "level5.toml");
        c.expect(shipped5, "level5.toml loads");
        // Every course states its revision (PLAN 10.9): the default of 1 would silently wipe nothing or everything.
        const CourseRevisions revisions = read_course_revisions(*dir);
        for (std::size_t i = 0; i < kCourses.size(); ++i) {
            const auto text = kiln::read_file(*dir / kCourses[i].file, std::size_t{1} << 20);
            const std::string_view view = text ? std::string_view{reinterpret_cast<const char*>(text->data()),
                                                                  text->size()}
                                               : std::string_view{};
            const bool declared = view.starts_with("revision = ") || view.find("\nrevision = ") != std::string_view::npos;
            const auto loaded = load_level(*dir / kCourses[i].file);
            c.check(declared && loaded && revisions[i] == loaded->revision,
                    std::format("{} declares its revision, and read_course_revisions reads it", kCourses[i].id));
            c.check(loaded && loaded->difficulty, std::format("{} has a difficulty", kCourses[i].id));
        }
        auto benchmark = load_level(*dir / "benchmark.toml");
        if (const Level* b = c.expect(benchmark, "benchmark.toml loads")) {
            c.check(!b->views.empty() && !b->pegs.empty() && !b->movers.empty() && !b->spinners.empty() &&
                        !b->ramps.empty() && !b->blocks.empty(),
                    "benchmark.toml has views and every piece type");
        }
        auto playground = load_level(*dir / "playground.toml");
        if (c.expect(playground, "playground.toml loads")) {
            const LevelGeometry g = build_level(*playground);
            c.check(g.shapes.size() == playground->platforms.size() + playground->ramps.size() +
                                           playground->blocks.size() + playground->rails.size(),
                    "the playground builds one collision shape per piece");
        }
    }
}

// The level writer: every shipped level and one with every kind of piece read back from their text as the same level.
void test_level_writing(Checker& c)
{
    kiln::log::info("Taw self test: writing level files");
    auto directory = levels_directory();
    if (!c.expect(directory, "levels directory found")) {
        return;
    }
    for (const std::string_view file : {"level1.toml", "level2.toml", "level3.toml", "level4.toml", "level5.toml",
                                        "playground.toml", "benchmark.toml"}) {
        auto level = load_level(*directory / file);
        if (!c.expect(level, std::format("{} loads", file))) {
            continue;
        }
        const std::string text = serialize_level(*level, "a comment\nof two lines");
        auto read = parse_level(text, "written.toml");
        if (!c.expect(read, std::format("{} reads back", file))) {
            continue;
        }
        const LevelGeometry before = build_level(*level);
        const LevelGeometry after = build_level(*read);
        bool same = text.starts_with("# a comment\n# of two lines\nname") && read->name == level->name &&
                    read->revision == level->revision && read->difficulty == level->difficulty &&
                    read->medals.has_value() == level->medals.has_value() && close(read->start, level->start, 0.0f) &&
                    close(read->goal.position, level->goal.position, 0.0f) && read->goal.across == level->goal.across &&
                    read->checkpoints.size() == level->checkpoints.size() && read->views.size() == level->views.size() &&
                    read->pegs.size() == level->pegs.size() && read->movers.size() == level->movers.size() &&
                    read->spinners.size() == level->spinners.size() && before.kill_height == after.kill_height &&
                    before.shapes.size() == after.shapes.size();
        const auto same_line = [](const CourseLine& x, const CourseLine& y) {
            return x.position == y.position && x.across == y.across && x.half_length == y.half_length && x.room == y.room;
        };
        same = same && std::abs(read->camera_yaw - level->camera_yaw) < 1e-6f && same_line(read->goal, level->goal) &&
               std::ranges::equal(read->checkpoints, level->checkpoints, same_line) &&
               std::ranges::equal(read->views, level->views, [](const View& x, const View& y) {
                   return x.name == y.name && x.camera == y.camera && x.target == y.target && x.marble == y.marble;
               });
        if (same && level->medals) {
            same = read->medals && read->medals->gold == level->medals->gold &&
                   read->medals->silver == level->medals->silver && read->medals->bronze == level->medals->bronze &&
                   read->medals->creator == level->medals->creator;
        }
        for (std::size_t i = 0; same && i < before.shapes.size(); ++i) {
            // Banks and yaws pass through degrees, so turned pieces may differ in the last digits.
            same = close(before.piece_bounds[i].min, after.piece_bounds[i].min, 1e-4f) &&
                   close(before.piece_bounds[i].max, after.piece_bounds[i].max, 1e-4f);
        }
        for (std::size_t i = 0; same && i < level->movers.size(); ++i) {
            const Mover& a = level->movers[i];
            const Mover& b = read->movers[i];
            same = a.position == b.position && a.size == b.size && a.travel == b.travel && a.period == b.period &&
                   a.dwell == b.dwell && a.phase == b.phase;
        }
        for (std::size_t i = 0; same && i < level->spinners.size(); ++i) {
            const Spinner& a = level->spinners[i];
            const Spinner& b = read->spinners[i];
            same = a.position == b.position && a.length == b.length && a.width == b.width && a.height == b.height &&
                   a.speed == b.speed && a.clockwise == b.clockwise && a.angle == b.angle && a.arms == b.arms;
        }
        for (std::size_t i = 0; same && i < level->pegs.size(); ++i) {
            same = level->pegs[i].position == read->pegs[i].position && level->pegs[i].radius == read->pegs[i].radius &&
                   level->pegs[i].height == read->pegs[i].height;
        }
        c.check(same, std::format("{} is the same level after writing and reading it", file));
    }
    auto quoted = parse_level(kTestLevel, "test.toml");
    if (c.expect(quoted, "the test level parses")) {
        quoted->name = "a \"quoted\" \\ name\nof two lines";
        auto read = parse_level(serialize_level(*quoted, ""), "quoted.toml");
        c.check(read && read->name == quoted->name, "a name with quotes, a backslash and a line break reads back");
    }
}

// Generated courses (PLAN Step 15): the same everywhere, finishable by the test driver, kept as a few temporary files.
void test_course_generator(Checker& c)
{
    kiln::log::info("Taw self test: generated courses");
    const auto text_of = [](const CourseRecipe& recipe) { return serialize_level(generate_course(recipe).level, ""); };
    const CourseRecipe recipe{.difficulty = 3, .seed = 48213};
    const std::string text = text_of(recipe);
    c.check(text == text_of(recipe) && text != text_of({.difficulty = 3, .seed = 48214}) &&
                text != text_of({.difficulty = 4, .seed = 48213}),
            "a recipe always gives the same course; another seed or difficulty another");
    // The course itself, pinned: it fails when Linux and Windows disagree, and when a change to the generator alters
    // the courses players' seeds name, which must bump kGeneratorVersion (then update the number here).
    std::uint32_t digest = kGeneratorVersion;
    for (const char ch : text) {
        digest = hash32(digest ^ static_cast<unsigned char>(ch));
    }
    constexpr std::uint32_t kPinned = 0x1224378b;
    c.check(digest == kPinned, std::format("the pinned recipe gives the pinned course (digest {:#010x})", digest));
    c.check(course_name(recipe) == "Random 3 · 48213" && recipe_text(recipe) == "3-48213" &&
                parse_recipe("3-48213").has_value() && !parse_recipe("6-1") && !parse_recipe("3-") && !parse_recipe("3-01"),
            "a generated course is named by its recipe");

    // Two of every difficulty, both ways through, on seeds of their own (--generator-sweep runs as many as asked).
    c.check(sweep_courses(1, 10), "the test driver finishes every generated course, read back from its file");
    // The driver must be able to fail: without the track after the start pad it falls.
    GeneratedCourse broken = generate_course(recipe);
    broken.level.platforms.resize(1);
    broken.level.ramps.clear();
    const auto fallen = drive_course(broken.level, broken.safe_route);
    c.check(fallen && !fallen->finished && fallen->seconds < 30.0, "the test driver falls where the track is missing");
    // Falling never skips a section (sweep_courses() probes for it above); the probe must be able to find one: a last
    // section moved to just below the start.
    GeneratedCourse folded = generate_course(recipe);
    const auto none = find_skip(folded);
    folded.level.platforms.back().position = folded.level.start + glm::vec3{4.0f, -3.0f, 0.0f};
    const auto skip = find_skip(folded);
    c.check(none && !*none && skip && *skip && (*skip)->from_section == 0 &&
                (*skip)->to_section == folded.platform_sections.back(),
            "a fall onto a later section below is found, and the generator leaves none");

    const std::filesystem::path root =
        std::filesystem::temp_directory_path() /
        std::format("taw-generated-test-{}", std::chrono::steady_clock::now().time_since_epoch().count());
    std::error_code ignored;
    std::filesystem::create_directories(root, ignored);
    const std::filesystem::path foreign = root / "random-3-mine.toml";
    std::ofstream{foreign} << "# the user's\n";
    std::filesystem::path oldest;
    std::filesystem::path newest;
    bool written = true;
    for (std::uint32_t seed = 0; seed < kGeneratedCoursesKept + 2; ++seed) {
        auto file = write_generated_course(root, {.difficulty = 1, .seed = seed});
        written = written && file.has_value();
        if (!file) {
            break;
        }
        // An hour apart in order, whatever the filesystem's time resolution.
        std::filesystem::last_write_time(
            *file, std::filesystem::file_time_type::clock::now() - std::chrono::hours{100 - static_cast<int>(seed)}, ignored);
        oldest = seed == 0 ? *file : oldest;
        newest = *file;
    }
    std::size_t kept = 0;
    for (const auto& entry : std::filesystem::directory_iterator{root, ignored}) {
        kept += is_generated_file_name(kiln::to_utf8(entry.path().filename())) ? 1U : 0U;
    }
    c.check(written && kept == kGeneratedCoursesKept && !std::filesystem::exists(oldest) &&
                std::filesystem::exists(foreign) && load_level(newest).has_value(),
            "the newest generated courses are kept, older ones deleted, other files left alone");
    c.check(is_generated_file_name("random-5-4294967295.toml") && !is_generated_file_name("random-6-1.toml") &&
                !is_generated_file_name("random-1-.toml") && !is_generated_file_name("random-1-4294967296.toml") &&
                !is_generated_file_name("random-1-007.toml") && !is_generated_file_name("random-.toml") &&
                !is_generated_file_name("level1.toml"),
            "only names the generator writes count as generated files");
    // Saving: a copy in a directory of its own, never written over.
    const auto kept_file = written ? keep_course(newest, root / "courses") : std::unexpected(std::string{});
    bool saved = kept_file && load_level(*kept_file).has_value();
    if (saved) {
        std::ofstream{*kept_file} << "# edited\n";
        const auto size = std::filesystem::file_size(*kept_file, ignored);
        saved = keep_course(newest, root / "courses").has_value() && std::filesystem::file_size(*kept_file, ignored) == size;
    }
    c.check(saved, "saving a course copies it, and never over one already there");
    std::filesystem::remove_all(root, ignored);
}

void test_level_building(Checker& c)
{
    kiln::log::info("Taw self test: level geometry");
    auto level = parse_level(kTestLevel, "test.toml");
    if (!level) {
        c.check(false, "the test level parses");
        return;
    }
    const LevelGeometry g = build_level(*level);
    c.check(g.shapes.size() == 7 && g.piece_bounds.size() == g.shapes.size(),
            "one collision shape per platform, ramp and block");
    const kiln::MeshData& mesh = g.mesh;
    const auto vertex_count = static_cast<std::uint32_t>(mesh.vertices.size());
    c.check(!mesh.indices.empty() && mesh.indices.size() % 3 == 0 &&
                std::ranges::all_of(mesh.indices, [&](std::uint32_t i) { return i < vertex_count; }),
            "the merged mesh is one valid triangle list");
    c.check(std::ranges::all_of(mesh.vertices,
                                [](const kiln::Vertex& v) { return std::abs(glm::length(v.normal) - 1.0f) < 1e-4f; }),
            "merged normals are unit length");

    // Render pieces and collision shapes come from the same numbers: their bounds agree. A ramp's rounded high edge
    // dips below the sharp shape's top (procgen::ramp()), by less than its radius.
    bool bounds_ok = true;
    for (std::size_t i = 0; i < g.shapes.size(); ++i) {
        const CollisionShape& shape = g.shapes[i];
        const Bounds sharp = sharp_bounds(shape);
        const Bounds& rendered = g.piece_bounds[i];
        const bool ramp = shape.kind == CollisionShape::Kind::Ramp;
        const float top_tolerance = ramp ? shape.convex_radius : 1e-4f;
        const bool ok = glm::all(glm::lessThan(glm::abs(rendered.min - sharp.min), glm::vec3{1e-4f})) &&
                        std::abs(rendered.max.x - sharp.max.x) < 1e-4f &&
                        std::abs(rendered.max.z - sharp.max.z) < 1e-4f && rendered.max.y <= sharp.max.y + 1e-4f &&
                        rendered.max.y >= sharp.max.y - top_tolerance;
        if (!ok) {
            kiln::log::error("         shape {}: rendered ({:.4f} {:.4f} {:.4f})..({:.4f} {:.4f} {:.4f}), sharp "
                             "({:.4f} {:.4f} {:.4f})..({:.4f} {:.4f} {:.4f})",
                             i, rendered.min.x, rendered.min.y, rendered.min.z, rendered.max.x, rendered.max.y,
                             rendered.max.z, sharp.min.x, sharp.min.y, sharp.min.z, sharp.max.x, sharp.max.y,
                             sharp.max.z);
        }
        bounds_ok = bounds_ok && ok;
    }
    c.check(bounds_ok, "each collision shape's bounds match its render pieces");

    // Placement: platforms hang below their top face, blocks stand on their bottom face, and each ramp's low edge
    // starts at its position (top surface there) and rises towards its direction.
    c.check(std::abs(g.piece_bounds[0].max.y - 0.0f) < 1e-4f && std::abs(g.piece_bounds[0].min.y + 0.3f) < 1e-4f &&
                std::abs(g.piece_bounds[6].min.y - 1.0f) < 1e-4f && std::abs(g.piece_bounds[6].max.y - 1.8f) < 1e-4f,
            "platforms are placed by their top face, blocks by their bottom face");
    bool ramps_ok = true;
    for (std::size_t r = 0; r < level->ramps.size(); ++r) {
        const Ramp& ramp = level->ramps[r];
        const Bounds& rendered = g.piece_bounds[level->platforms.size() + r];
        const float radius = g.shapes[level->platforms.size() + r].convex_radius;
        constexpr std::array<glm::vec3, 4> kAxes{{{0, 0, -1}, {0, 0, 1}, {-1, 0, 0}, {1, 0, 0}}};
        const glm::vec3 axis = kAxes[static_cast<std::size_t>(ramp.direction)];
        // The rendered ramp's extent along its direction: from its position (low edge) to `length` further on.
        const float low = std::min(glm::dot(rendered.min, axis), glm::dot(rendered.max, axis));
        const float high = std::max(glm::dot(rendered.min, axis), glm::dot(rendered.max, axis));
        const float start = glm::dot(ramp.position, axis);
        ramps_ok = ramps_ok && std::abs(low - start) < 1e-4f && std::abs(high - (start + ramp.length)) < 1e-4f &&
                   std::abs(rendered.min.y - (ramp.position.y - ramp.thickness)) < 1e-4f &&
                   rendered.max.y > ramp.position.y + ramp.rise - (2.0f * radius);
        // The highest vertex lies at the far end, so it rises towards the direction rather than away from it.
        float top = std::numeric_limits<float>::lowest();
        glm::vec3 top_position{0.0f};
        for (const kiln::Vertex& v : mesh.vertices) {
            if (v.position.y > top && glm::all(glm::greaterThanEqual(v.position, rendered.min - 1e-5f)) &&
                glm::all(glm::lessThanEqual(v.position, rendered.max + 1e-5f))) {
                top = v.position.y;
                top_position = v.position;
            }
        }
        ramps_ok = ramps_ok && glm::dot(top_position, axis) > start + (0.5f * ramp.length);
    }
    c.check(ramps_ok, "ramps start at their position and rise towards their direction");
    c.check(std::abs(g.kill_height - (g.bounds.min.y - kKillDepth)) < 1e-5f,
            "the default kill height lies below the level's lowest point");

    // A length whose float cuts used to leave a sliver of a plank (0.1 mm, below the bevel's minimum; PR #34 review):
    // plank cuts are whole thirds of a plank, and the last one ends exactly at the platform's end.
    auto long_level = parse_level("[start]\nposition = [0, 0, 0]\n[goal]\nposition = [0, 0, 0]\n[[platform]]\n"
                                  "position = [0, 0, 0]\nsize = [0.5, 0.3, 159.01]\n",
                                  "long.toml");
    if (const Level* l = c.expect(long_level, "a long platform parses")) {
        const LevelGeometry long_geometry = build_level(*l);
        const Bounds sharp = sharp_bounds(long_geometry.shapes[0]);
        const Bounds& rendered = long_geometry.piece_bounds[0];
        // 54 planks of 2.94 m: the mesh is exactly 54 bevelled boxes (the finish line is drawn on its own).
        const std::size_t box_vertices =
            kiln::procgen::bevelled_box(glm::vec3{0.25f, 0.15f, 1.0f}, 0.015f).vertices.size();
        c.check(glm::all(glm::lessThan(glm::abs(rendered.min - sharp.min), glm::vec3{1e-3f})) &&
                    glm::all(glm::lessThan(glm::abs(rendered.max - sharp.max), glm::vec3{1e-3f})) &&
                    long_geometry.mesh.vertices.size() == 54 * box_vertices,
                "a long platform is laid from whole planks, without a sliver at its end");
    }
}

// The marble on level 1's collision body: it rests on the start platform, the push accelerates it as intended, it
// climbs the ramp onto the upper platform, and released on the ramp it rolls down onto the start platform with the
// speed rolling without slipping gives (energy conserved through the joint between ramp and platform).
void test_level_physics(Checker& c)
{
    kiln::log::info("Taw self test: the marble on level 1");
    auto directory = levels_directory();
    if (!c.expect(directory, "levels directory found")) {
        return;
    }
    auto level = load_level(*directory / "level1.toml");
    if (!c.expect(level, "level 1 loads")) {
        return;
    }
    const LevelGeometry geometry = build_level(*level);
    constexpr float kDt = 1.0f / 240.0f;

    // A fresh world with the level body and a marble at `centre`.
    struct Setup {
        kiln::physics::World world;
        kiln::physics::BodyId marble;
    };
    const auto setup = [&](const glm::vec3& centre) -> std::optional<Setup> {
        auto world = kiln::physics::World::create();
        if (!c.expect(world, "physics world created")) {
            return std::nullopt;
        }
        auto body = add_level_body(*world, geometry);
        if (!c.expect(body, "level body added")) {
            return std::nullopt;
        }
        auto marble = add_marble(*world, centre);
        if (!c.expect(marble, "marble added")) {
            return std::nullopt;
        }
        return Setup{.world = std::move(*world), .marble = *marble};
    };

    {
        auto s = setup(level->start + glm::vec3{0.0f, kMarbleRadius + 0.5f, 0.0f});
        if (!s) {
            return;
        }
        // Beside the marble, which is above the start point.
        const auto ray = s->world.cast_ray(level->start + glm::vec3{1.0f, 5.0f, 0.0f}, {0.0f, -10.0f, 0.0f});
        c.check(ray && std::abs(ray->point.y - level->start.y) < 1e-4f, "a ray down beside the start hits the platform");
        for (int i = 0; i < 3 * 240; ++i) {
            s->world.step(kDt);
        }
        const float y = s->world.position(s->marble).y;
        c.check(std::abs(y - (level->start.y + kMarbleRadius)) < 0.001f,
                std::format("dropped at the start, the marble rests on the platform (centre {:.4f} m)", y));
        // The finish band has no collision (6 mm of walnut): the platform under it carries the marble.
        const auto goal_ray = s->world.cast_ray(level->goal.position + glm::vec3{0.0f, 5.0f, 0.0f}, {0.0f, -10.0f, 0.0f});
        c.check(goal_ray && std::abs(goal_ray->point.y - level->goal.position.y) < 1e-4f,
                "the goal lies on a surface (a ray down at it hits the platform)");
    }
    {
        // The push fades to nothing at its top speed, but pushing against the motion (braking) gets all of it, and on
        // the ground the reverse brake on top.
        const auto magnitude = [](const Push& p) { return glm::length(p.force) + glm::length(p.torque); };
        const Push full = push({0.0f, -1.0f}, 1.0f, glm::vec3{0.0f}, true);
        const Push at_top = push({0.0f, -1.0f}, 1.0f, {0.0f, 0.0f, -kPushTopSpeed}, true);
        const Push against_air = push({0.0f, -1.0f}, 1.0f, {0.0f, 0.0f, kPushTopSpeed}, false);
        const Push against_ground = push({0.0f, -1.0f}, 1.0f, {0.0f, 0.0f, kPushTopSpeed}, true);
        c.check(magnitude(at_top) == 0.0f && against_air.force == full.force && against_air.torque == full.torque &&
                    magnitude(full) > 0.0f && magnitude(against_ground) > magnitude(full),
                std::format("the push fades out at {} m/s along it, is whole against the motion, and more on the "
                            "ground", kPushTopSpeed));
        // The debug panel's tuning (PLAN 10.3b): the defaults are the constants; a doubled push pushes twice as hard,
        // and a push tuned to nothing pushes not at all (no division by zero).
        MarbleTuning doubled;
        doubled.push_acceleration *= 2.0f;
        doubled.assist_acceleration *= 2.0f;
        MarbleTuning none;
        none.push_acceleration = 0.0f;
        none.push_top_speed = 0.0f;
        const Push tuned = push({0.0f, -1.0f}, 1.0f, glm::vec3{0.0f}, true, doubled);
        const Push stopped = push({0.0f, -1.0f}, 1.0f, glm::vec3{0.0f}, true, none);
        const Push defaults = push({0.0f, -1.0f}, 1.0f, glm::vec3{0.0f}, true, MarbleTuning{});
        c.check(defaults.force == full.force && defaults.torque == full.torque &&
                    std::abs(magnitude(tuned) - (2.0f * magnitude(full))) < 1e-5f && magnitude(stopped) == 0.0f &&
                    SoundTuning{}.rolling_max_gain == kRollingMaxGain,
                "tuning: defaults are the constants, a doubled push is twice as strong, none is none");
    }
    {
        // Rumble: a hit dies away, a harder one is stronger, steel is felt in the light motor.
        constexpr float kTick = 1.0f / 240.0f;
        const RumbleTuning tuning;
        MarbleRumble rumble;
        const RumbleLevel rest = rumble.update(kTick, tuning);
        rumble.hit(kImpactFullDelta, kImpactWoodMinDelta, false);
        rumble.hit(kImpactWoodMinDelta, kImpactWoodMinDelta, false); // a weaker one straight after changes nothing
        const RumbleLevel hard = rumble.update(kTick, tuning);
        const RumbleLevel later = rumble.update(kRumbleWoodSeconds, tuning);
        const RumbleLevel gone = rumble.update(kTick, tuning);
        rumble.hit(kImpactWoodMinDelta, kImpactWoodMinDelta, false);
        const RumbleLevel soft = rumble.update(kRumbleWoodSeconds * 2.0f, tuning);
        rumble.hit(kImpactFullDelta, kRumbleSteelMinDelta, true);
        const RumbleLevel steel = rumble.update(kTick, tuning);
        c.check(rest.low == 0.0f && rest.high == 0.0f && hard.low == 1.0f && later.low < hard.low && gone.low == 0.0f &&
                    std::abs(soft.low - kRumbleSoftestHit) < 1e-5f && steel.high == 1.0f && steel.low < 0.5f,
                "rumble: hits thump by their strength and die away, steel taps");
        c.check(rumble_min_delta(ImpactSurface::Floor, 0.0f) == kImpactWoodMinDelta &&
                    rumble_min_delta(ImpactSurface::Floor, 0.2f) == kRumbleLandingMinDelta &&
                    rumble_min_delta(ImpactSurface::Walnut, 0.0f) < kImpactWoodMinDelta &&
                    rumble_min_delta(ImpactSurface::Steel, 0.2f) == kRumbleSteelMinDelta,
                "rumble: a landing and a piece hit are felt from gentler impacts than rolling over an edge");
    }
    {
        // Arrow keys in screen directions: at heading 0 forward is -Z; turned 90° left (looking along -X), forward is
        // -X and right is -Z. Diagonals are no stronger.
        const auto near = [](glm::vec2 a, glm::vec2 b) { return glm::length(a - b) < 1e-6f; };
        constexpr float kQuarter = std::numbers::pi_v<float> / 2.0f;
        c.check(near(camera_relative({0.0f, 1.0f}, 0.0f), {0.0f, -1.0f}) &&
                    near(camera_relative({1.0f, 0.0f}, 0.0f), {1.0f, 0.0f}) &&
                    near(camera_relative({0.0f, 1.0f}, kQuarter), {-1.0f, 0.0f}) &&
                    near(camera_relative({1.0f, 0.0f}, kQuarter), {0.0f, -1.0f}) &&
                    std::abs(glm::length(camera_relative({1.0f, 1.0f}, 0.4f)) - 1.0f) < 1e-6f,
                "the push follows the camera's heading, diagonals no stronger");
    }
    {
        // Beside the walnut block (x 0.2 to 1.0), so the marble passes it.
        const glm::vec3 start{-0.8f, kMarbleRadius, 0.0f};
        auto s = setup(start);
        if (!s) {
            return;
        }
        const float mass = s->world.mass(s->marble);
        constexpr glm::vec2 kForward{0.0f, -1.0f};
        constexpr int kPushTicks = 120; // half a second, on the flat
        // As the game ticks: push, rolling resistance, step.
        const auto tick = [&](bool pushing) {
            if (pushing) {
                const bool grounded = ground_contact(s->world, s->marble).has_value();
                const Push p = push(kForward, mass, s->world.linear_velocity(s->marble), grounded);
                s->world.add_force(s->marble, p.force);
                s->world.add_torque(s->marble, p.torque);
            }
            apply_rolling_resistance(s->world, s->marble, mass, kDt, !pushing);
            s->world.step(kDt);
        };
        for (int i = 0; i < kPushTicks; ++i) {
            tick(true);
        }
        const float speed = -s->world.linear_velocity(s->marble).z;
        // dv/dt = A - k v with A = push - constant resistance and k = drag + the push's fade (push / top speed):
        // v(t) = A / k (1 - e^(-k t)).
        constexpr float kNet = kPushAcceleration - kRollingResistance;
        constexpr float kFade = kRollingDrag + (kPushAcceleration / kPushTopSpeed);
        const float expected = kNet / kFade * (1.0f - std::exp(-kFade * kPushTicks * kDt));
        c.check(std::abs(speed - expected) < 0.05f * expected,
                std::format("the push minus rolling resistance accelerates the marble to {:.3f} m/s in 0.5 s "
                            "(expected {:.3f})", speed, expected));
        // Keep pushing up the ramp (z -5 to -9) onto the upper platform (top y = 1). The surface under the centre:
        // flat, then the slope, then flat again; on the slope the centre sits r / cos θ above it.
        float highest_above = 0.0f;
        int ticks = 0;
        for (; ticks < 8 * 240 && s->world.position(s->marble).z > -11.0f; ++ticks) {
            tick(true);
            const glm::vec3 p = s->world.position(s->marble);
            const float surface = std::clamp((-5.0f - p.z) / 4.0f, 0.0f, 1.0f);
            highest_above = std::max(highest_above, p.y - surface);
        }
        const glm::vec3 end = s->world.position(s->marble);
        c.check(end.z <= -11.0f && std::abs(end.y - (1.0f + kMarbleRadius)) < 0.005f,
                std::format("pushed forward, it climbs the ramp onto the upper platform in {:.2f} s (at y {:.3f})",
                            static_cast<float>(ticks) * kDt, end.y));
        // On the slope the centre is r / cos θ = 0.515 m above the surface below it, and cresting the top at speed
        // it hops a few centimetres (measured: 0.58 m); a ghost contact at a seam would throw it well above that.
        c.check(highest_above < 0.65f,
                std::format("it stays on the surface on the way ({:.3f} m above it at most)", highest_above));

    }
    {
        // Rolling at 3 m/s towards the ramp from the back of the start platform, then released (the brake on, on the
        // flat). With dv/dt = -(a + k v) it stops after T = ln(1 + k v0 / a) / k (1.68 s), having rolled
        // (v0 - a T) / k (2.20 m), short of the ramp (z -5).
        const glm::vec3 release{-0.8f, kMarbleRadius, 1.0f};
        constexpr float kSpeed = 3.0f;
        auto s = setup(release);
        if (!s) {
            return;
        }
        const float mass = s->world.mass(s->marble);
        s->world.set_linear_velocity(s->marble, {0.0f, 0.0f, -kSpeed});
        s->world.set_angular_velocity(s->marble, {-kSpeed / kMarbleRadius, 0.0f, 0.0f}); // rolling, not sliding
        int ticks = 0;
        for (; ticks < 8 * 240 && glm::length(s->world.linear_velocity(s->marble)) > 0.01f; ++ticks) {
            apply_rolling_resistance(s->world, s->marble, mass, kDt, true);
            s->world.step(kDt);
        }
        const float rolled = glm::length(s->world.position(s->marble) - release);
        constexpr float kResistance = kRollingResistance + kBrakeResistance; // released, on the flat: braking
        constexpr float kDrag = kRollingDrag + kBrakeDrag;
        const float expected_time = std::log(1.0f + (kDrag * kSpeed / kResistance)) / kDrag;
        const float expected_roll = (kSpeed - (kResistance * expected_time)) / kDrag;
        const float time = static_cast<float>(ticks) * kDt;
        c.check(std::abs(rolled - expected_roll) < 0.05f * expected_roll &&
                    std::abs(time - expected_time) < 0.05f * expected_time,
                std::format("released rolling at {} m/s, it stops after {:.2f} m in {:.2f} s (expected {:.2f} m, "
                            "{:.2f} s)", kSpeed, rolled, time, expected_roll, expected_time));
        for (int i = 0; i < 2 * 240; ++i) {
            apply_rolling_resistance(s->world, s->marble, mass, kDt, true);
            s->world.step(kDt);
        }
        c.check(!s->world.active(s->marble), "then it falls asleep: nothing keeps waking it");
    }
    {
        // Rolling forward at 4 m/s on the start platform, the player pushes back: the reverse brake adds to the push
        // and rolling resistance, dv/dt = -(A + k v), so slowing to kReverseMinSpeed (below which the brake fades)
        // takes T = ln((A + k v0) / (A + k v1)) / k. Without the brake (as in the air) it takes longer.
        constexpr float kSpeed = 4.0f;
        const auto slow_down = [&](bool reverse_brake) -> std::optional<float> {
            auto s = setup({-0.8f, kMarbleRadius, 1.0f});
            if (!s) {
                return std::nullopt;
            }
            const float mass = s->world.mass(s->marble);
            s->world.set_linear_velocity(s->marble, {0.0f, 0.0f, -kSpeed});
            s->world.set_angular_velocity(s->marble, {-kSpeed / kMarbleRadius, 0.0f, 0.0f});
            int ticks = 0;
            for (; ticks < 4 * 240 && -s->world.linear_velocity(s->marble).z > kReverseMinSpeed; ++ticks) {
                const bool grounded = reverse_brake && ground_contact(s->world, s->marble).has_value();
                const Push p = push({0.0f, 1.0f}, mass, s->world.linear_velocity(s->marble), grounded);
                s->world.add_force(s->marble, p.force);
                s->world.add_torque(s->marble, p.torque);
                apply_rolling_resistance(s->world, s->marble, mass, kDt, false);
                s->world.step(kDt);
            }
            return static_cast<float>(ticks) * kDt;
        };
        const std::optional<float> braked = slow_down(true);
        const std::optional<float> plain = slow_down(false);
        if (braked && plain) {
            constexpr float kA = kPushAcceleration + kReverseAcceleration + kRollingResistance;
            const float expected =
                std::log((kA + (kRollingDrag * kSpeed)) / (kA + (kRollingDrag * kReverseMinSpeed))) / kRollingDrag;
            c.check(std::abs(*braked - expected) < 0.05f * expected && *plain > 1.3f * *braked,
                    std::format("pushing back at {} m/s, the reverse brake slows it in {:.3f} s (expected {:.3f}; "
                                "{:.3f} s without it)", kSpeed, *braked, expected, *plain));
        }
    }
    {
        // In the air (beyond the start platform's near end, falling), only the assist moves the marble sideways.
        auto s = setup({0.0f, 3.0f, 6.0f});
        if (!s) {
            return;
        }
        const float mass = s->world.mass(s->marble);
        constexpr int kTicks = 60; // a quarter second
        bool airborne = true;
        for (int i = 0; i < kTicks; ++i) {
            airborne = airborne && !ground_contact(s->world, s->marble).has_value();
            const Push p = push({1.0f, 0.0f}, mass, s->world.linear_velocity(s->marble), false);
            s->world.add_force(s->marble, p.force);
            s->world.add_torque(s->marble, p.torque);
            s->world.step(kDt);
        }
        const float sideways = s->world.linear_velocity(s->marble).x;
        // Fading towards the push's top speed, as on the ground.
        const float expected = kPushTopSpeed * (1.0f - std::exp(-kAssistAcceleration * kTicks * kDt / kPushTopSpeed));
        c.check(airborne && std::abs(sideways - expected) < 0.02f * expected,
                std::format("in the air, the assist steers it at {} m/s² ({:.4f} m/s after 0.25 s, expected {:.4f})",
                            kAssistAcceleration, sideways, expected));
    }
    {
        // On the steepest ramp a level allows (2:1, rising towards -Z from z 0 to -1), the touching marble's centre is
        // r / cos θ = 1.12 m above the surface: the ground probe still finds it (it gates the reverse brake).
        auto steep = parse_level("[[platform]]\nposition = [0, 0, 3]\nsize = [2, 0.3, 2]\n[[ramp]]\n"
                                 "position = [0, 0, 0]\nwidth = 2\nlength = 1\nrise = 2\n"
                                 "[start]\nposition = [0, 0, 3]\n[goal]\nposition = [0, 0, 3]\n",
                                 "steep.toml");
        auto world = kiln::physics::World::create();
        if (c.expect(steep, "a level with a 2:1 ramp parses") && c.expect(world, "physics world created")) {
            auto body = add_level_body(*world, build_level(*steep));
            c.expect(body, "steep level body added");
            const glm::vec3 normal = glm::normalize(glm::vec3{0.0f, 1.0f, 2.0f});
            auto marble = add_marble(*world, glm::vec3{0.0f, 1.0f, -0.5f} + (normal * kMarbleRadius));
            if (c.expect(marble, "marble added")) {
                const std::optional<Ground> ground = ground_contact(*world, *marble);
                c.check(ground && glm::dot(ground->normal, normal) > 0.999f,
                        "on a 2:1 ramp the marble touches the ground (the probe reaches the slope)");
            }
        }
    }
    {
        // Rolling into the walnut block's corner at a glancing angle (it stands on the upper platform, x 0.2 to 1.0,
        // z -10.4 to -11.2): the contact sets it spinning. Left alone, it must come fully to rest, not spin in place.
        const glm::vec3 release{-0.15f, 1.0f + kMarbleRadius, -13.0f};
        constexpr float kSpeed = 3.0f;
        auto s = setup(release);
        if (!s) {
            return;
        }
        const float mass = s->world.mass(s->marble);
        s->world.set_linear_velocity(s->marble, {0.0f, 0.0f, kSpeed});
        s->world.set_angular_velocity(s->marble, {kSpeed / kMarbleRadius, 0.0f, 0.0f}); // rolling towards +Z
        float most_spin = 0.0f; // about the vertical, after the hit
        for (int i = 0; i < 6 * 240; ++i) {
            apply_rolling_resistance(s->world, s->marble, mass, kDt, true);
            s->world.step(kDt);
            most_spin = std::max(most_spin, std::abs(s->world.angular_velocity(s->marble).y));
        }
        const glm::vec3 omega = s->world.angular_velocity(s->marble);
        const float speed = glm::length(s->world.linear_velocity(s->marble));
        c.check(speed < 0.01f && glm::length(omega) < 0.05f && !s->world.active(s->marble),
                std::format("glancing off the block (spin up to {:.2f} rad/s), it comes fully to rest within 6 s "
                            "({:.3f} m/s, {:.3f} rad/s left)", most_spin, speed, glm::length(omega)));
    }
    {
        // Stopped halfway up the ramp and left alone (the playtest: it barely got going): it rolls down at
        // dv/dt = A - k v with A = 5/7 g sin θ - a cos θ, so v(t) = A / k (1 - e^(-k t)). Slope: normal (0, 4, 1) / √17.
        const glm::vec3 normal = glm::normalize(glm::vec3{0.0f, 4.0f, 1.0f});
        auto s = setup(glm::vec3{-0.8f, 0.5f, -7.0f} + (normal * kMarbleRadius));
        if (!s) {
            return;
        }
        const float mass = s->world.mass(s->marble);
        constexpr int kTicks = 240; // 1 s, still on the ramp
        for (int i = 0; i < kTicks; ++i) {
            apply_rolling_resistance(s->world, s->marble, mass, kDt, true);
            s->world.step(kDt);
        }
        const float sin_slope = normal.z;
        const float cos_slope = normal.y;
        const float pull = (5.0f / 7.0f * 9.81f * sin_slope) - (kRollingResistance * cos_slope);
        const float expected = pull / kRollingDrag * (1.0f - std::exp(-kRollingDrag * kTicks * kDt));
        const float speed = glm::length(s->world.linear_velocity(s->marble));
        c.check(std::abs(speed - expected) < 0.05f * expected,
                std::format("stopped on the ramp, it rolls off at {:.2f} m/s² and reaches {:.3f} m/s after 1 s "
                            "(expected {:.3f})", pull, speed, expected));
    }
    {
        // At rest halfway up the ramp: the slope there is at y 0.5, its normal (0, 4, 1) / sqrt(17).
        const glm::vec3 normal = glm::normalize(glm::vec3{0.0f, 4.0f, 1.0f});
        const glm::vec3 start = glm::vec3{-0.8f, 0.5f, -7.0f} + (normal * kMarbleRadius);
        auto s = setup(start);
        if (!s) {
            return;
        }
        constexpr int kTicks = 600; // 2.5 s: down the ramp (about 1.6 s) and some way along the platform
        for (int i = 0; i < kTicks; ++i) {
            s->world.step(kDt);
        }
        const glm::vec3 end = s->world.position(s->marble);
        const float speed = glm::length(s->world.linear_velocity(s->marble));
        // Rolling without slipping turns a drop h into v = sqrt(10/7 g h). Rolling resistance isn't applied here
        // (the game applies it per tick), so this checks that no energy is lost elsewhere.
        const float drop = start.y - kMarbleRadius;
        const float expected = std::sqrt(10.0f / 7.0f * 9.81f * drop);
        c.check(end.z > -5.0f && end.z < 1.5f && std::abs(end.y - kMarbleRadius) < 0.005f,
                std::format("released on the ramp, it rolls down onto the start platform (z {:.2f}, y {:.3f})",
                            end.z, end.y));
        c.check(std::abs(speed - expected) < 0.03f * expected,
                std::format("with the speed rolling without slipping gives, so no energy is lost at the joint: "
                            "{:.3f} m/s (expected {:.3f})", speed, expected));
    }
}

// Rails and banked platforms (Step 10.2e): parsing, geometry from the same numbers as collision, the grain turned with
// a rail, and the marble against them: a rail catches a slow marble, a fast one hops it, an angled one turns it aside,
// and a bank pulls it towards its low side as a slope does.
void test_rails_and_banks(Checker& c)
{
    kiln::log::info("Taw self test: rails and banked platforms");
    // A floor (x -15..15, z -5..5) with a straight rail along X and one at 45° on it, and two banked platforms
    // away from it: one along Z (its +X side up) and one along X (its +Z side up).
    constexpr std::string_view kText = "[start]\nposition = [0, 0, 0]\n[goal]\nposition = [0, 0, 0]\n"
                                       "[[platform]]\nposition = [0, 0, 0]\nsize = [30, 0.3, 10]\n"
                                       "[[platform]]\nposition = [30, 0, 0]\nsize = [3, 0.3, 8]\nbank = 20\n"
                                       "[[platform]]\nposition = [30, 0, 20]\nsize = [8, 0.3, 3]\nbank = 20\n"
                                       "[[rail]]\nposition = [-8, 0, -3]\nlength = 6\nyaw = 90\n"
                                       "[[rail]]\nposition = [8, 0, -3]\nlength = 6\nheight = 0.2\nwidth = 0.1\n"
                                       "yaw = 45\n";
    auto level = parse_level(kText, "rails.toml");
    const Level* l = c.expect(level, "a level with rails and banked platforms parses");
    if (l == nullptr) {
        return;
    }
    const float bank = glm::radians(20.0f);
    c.check(l->rails.size() == 2 && l->rails[0].height == Rail{}.height && l->rails[0].width == Rail{}.width &&
                std::abs(l->rails[0].yaw - glm::radians(90.0f)) < 1e-6f && l->rails[1].height == 0.2f &&
                l->rails[1].width == 0.1f && l->platforms[0].bank == 0.0f &&
                std::abs(l->platforms[1].bank - bank) < 1e-6f,
            "rails are read with default height and width, yaw and bank in degrees");
    for (const auto& [what, text, expected] :
         {std::tuple{"a bank steeper than 45 degrees", "[[platform]]\nposition = [0, 0, 0]\nsize = [1, 1, 1]\nbank = 50\n",
                     "bad.toml:4:8: 'bank' = 50 is out of range"},
          std::tuple{"a rail taller than the marble",
                     "[[rail]]\nposition = [0, 0, 0]\nlength = 2\nheight = 1.5\n", "'height' = 1.5 is out of range"},
          std::tuple{"a rail without a length", "[[rail]]\nposition = [0, 0, 0]\n", "a [[rail]] is missing 'length'"},
          std::tuple{"a rail with a direction", "[[rail]]\nposition = [0, 0, 0]\nlength = 2\ndirection = \"left\"\n",
                     "unknown key 'direction' in a [[rail]]"}}) {
        const std::string bad = std::string{text} + "[[platform]]\nposition = [0, 0, 0]\nsize = [1, 1, 1]\n" +
                                "[start]\nposition = [0, 0, 0]\n[goal]\nposition = [0, 0, 0]\n";
        auto parsed = parse_level(bad, "bad.toml");
        const bool ok = !parsed && parsed.error().find(expected) != std::string::npos;
        c.check(ok, std::format("rejected with a clear error: {}", what));
        if (!ok) {
            kiln::log::error("         got: {}", parsed ? std::string{"(parsed)"} : parsed.error());
        }
    }

    const LevelGeometry g = build_level(*l);
    c.check(g.shapes.size() == 5 && g.shapes[3].walnut && g.shapes[4].walnut && !g.shapes[1].walnut,
            "one collision shape per platform and rail, the rails of walnut");
    // Turned shapes: the rendered pieces lie within the sharp shape's bounds, and reach them but for the rounding
    // (a bevelled corner turned off the axes falls short of the sharp corner by less than its radius).
    bool bounds_ok = true;
    for (std::size_t i = 0; i < g.shapes.size(); ++i) {
        const Bounds sharp = sharp_bounds(g.shapes[i]);
        const Bounds& rendered = g.piece_bounds[i];
        const glm::vec3 slack{g.shapes[i].convex_radius + 1e-4f};
        bounds_ok = bounds_ok && glm::all(glm::greaterThanEqual(rendered.min, sharp.min - 1e-4f)) &&
                    glm::all(glm::lessThanEqual(rendered.max, sharp.max + 1e-4f)) &&
                    glm::all(glm::lessThanEqual(rendered.min, sharp.min + slack)) &&
                    glm::all(glm::greaterThanEqual(rendered.max, sharp.max - slack));
    }
    c.check(bounds_ok, "each turned shape's bounds match its render pieces");
    // The highest point of a piece's vertices (within its bounds: pieces don't overlap here).
    const auto highest = [&](std::size_t shape) {
        glm::vec3 top{0.0f, std::numeric_limits<float>::lowest(), 0.0f};
        for (const kiln::Vertex& v : g.mesh.vertices) {
            if (v.position.y > top.y && glm::all(glm::greaterThanEqual(v.position, g.piece_bounds[shape].min)) &&
                glm::all(glm::lessThanEqual(v.position, g.piece_bounds[shape].max))) {
                top = v.position;
            }
        }
        return top;
    };
    const float rise = 1.5f * std::sin(bank); // half the 3 m width
    c.check(highest(1).x > 31.0f && std::abs(highest(1).y - rise) < 0.01f && highest(2).z > 21.0f &&
                std::abs(highest(2).y - rise) < 0.01f,
            "a positive bank raises the platform's +X side (along Z) or +Z side (along X), about its centre line");
    // Each plank's uv names the sides it shares with a neighbour, and the bank it lies at (wood.frag darkens those
    // grooves, not the platform's outer edges). A lone plank has none.
    auto seamed = parse_level("[start]\nposition = [9, 0, 0]\n[goal]\nposition = [9, 0, 0]\n"
                              "[[platform]]\nposition = [0, 0, 0]\nsize = [1.5, 0.3, 2.0]\nbank = 20\n"
                              "[[platform]]\nposition = [9, 0, 0]\nsize = [0.5, 0.3, 2.0]\n",
                              "seams.toml");
    if (const Level* planks = c.expect(seamed, "a banked platform of three planks parses")) {
        const LevelGeometry s = build_level(*planks);
        const std::size_t plank = kiln::procgen::bevelled_box(glm::vec3{0.25f, 0.15f, 1.0f}, 0.015f).vertices.size();
        // The uv less the seams is the vertex's place on its plank: within its edges, and reaching both.
        const auto painted = [&](std::size_t index, const PlankSeams& seams) {
            if (s.mesh.vertices.size() < (index + 1) * plank) {
                return false;
            }
            glm::vec2 low{2.0f};
            glm::vec2 high{-2.0f};
            for (const kiln::Vertex& v : std::span{s.mesh.vertices}.subspan(index * plank, plank)) {
                low = glm::min(low, v.uv - seam_offset(seams));
                high = glm::max(high, v.uv - seam_offset(seams));
            }
            return glm::all(glm::lessThan(glm::abs(low + 1.0f), glm::vec2{0.01f})) &&
                   glm::all(glm::lessThan(glm::abs(high - 1.0f), glm::vec2{0.01f}));
        };
        const float tilt = glm::radians(20.0f);
        c.check(painted(0, {.across_high = true, .bank = tilt}) &&
                    painted(1, {.across_low = true, .across_high = true, .bank = tilt}) &&
                    painted(2, {.across_low = true, .bank = tilt}) &&
                    std::ranges::all_of(std::span{s.mesh.vertices}.subspan(3 * plank),
                                        [](const kiln::Vertex& v) { return v.uv == glm::vec2{1.0f, 0.0f}; }),
                "planks know their seams and bank; outer edges have none");
    }

    // The 45° rail's -Z end turns towards -X, and its grain turns with it (wood.frag reads the yaw from the uv). Its
    // vertices: within its bounds, above the floor's top face (y = 0), which its bounds' bottom also touches.
    const Bounds& angled = g.piece_bounds[4];
    glm::vec3 far_end{0.0f, 0.0f, std::numeric_limits<float>::max()};
    bool grain_turned = true;
    for (const kiln::Vertex& v : g.mesh.vertices) {
        if (v.position.y > 1e-3f && glm::all(glm::greaterThanEqual(v.position, angled.min)) &&
            glm::all(glm::lessThanEqual(v.position, angled.max))) {
            far_end = v.position.z < far_end.z ? v.position : far_end;
            grain_turned = grain_turned && glm::all(glm::lessThan(
                                               glm::abs(v.uv - glm::vec2{std::cos(glm::radians(45.0f)),
                                                                          std::sin(glm::radians(45.0f))}),
                                               glm::vec2{1e-5f}));
        }
    }
    c.check(far_end.x < 8.0f - 1.5f && grain_turned, "a rail's yaw turns its -Z end towards -X, and its grain with it");
    c.check(std::ranges::all_of(std::span{g.mesh.vertices}.first(100),
                                [](const kiln::Vertex& v) { return v.uv.x > 2.0f || v.uv == glm::vec2{1.0f, 0.0f}; }),
            "pieces on the level's axes keep their grain unturned");

    constexpr float kDt = 1.0f / 240.0f;
    struct Setup {
        kiln::physics::World world;
        kiln::physics::BodyId marble;
    };
    const auto setup = [&](const glm::vec3& centre) -> std::optional<Setup> {
        auto world = kiln::physics::World::create();
        if (!c.expect(world, "physics world created")) {
            return std::nullopt;
        }
        auto body = add_level_body(*world, g);
        if (!c.expect(body, "level body added")) {
            return std::nullopt;
        }
        auto marble = add_marble(*world, centre);
        if (!c.expect(marble, "marble added")) {
            return std::nullopt;
        }
        return Setup{.world = std::move(*world), .marble = *marble};
    };
    // Rolls the marble from `start` (on the floor) towards -Z at `speed` for `seconds`, rolling freely (no release
    // brake, as when the player pushes), and returns where it ends.
    const auto roll = [&](const glm::vec3& start, float speed, float seconds) -> std::optional<glm::vec3> {
        auto s = setup(start + glm::vec3{0.0f, kMarbleRadius, 0.0f});
        if (!s) {
            return std::nullopt;
        }
        const float mass = s->world.mass(s->marble);
        s->world.set_linear_velocity(s->marble, {0.0f, 0.0f, -speed});
        s->world.set_angular_velocity(s->marble, {-speed / kMarbleRadius, 0.0f, 0.0f});
        for (int i = 0; i < static_cast<int>(seconds * 240.0f); ++i) {
            apply_rolling_resistance(s->world, s->marble, mass, kDt, false);
            s->world.step(kDt);
        }
        return s->world.position(s->marble);
    };
    // The straight rail's near face is at z = -2.96; the marble touching its top edge has its centre 0.36 m short.
    if (const auto end = roll({-8.0f, 0.0f, 0.0f}, 1.0f, 4.0f)) {
        c.check(end->z > -2.9f && std::abs(end->y - kMarbleRadius) < 0.01f,
                std::format("rolled slowly into a rail, the marble stays on the floor before it (z {:.2f})", end->z));
    }
    if (const auto end = roll({-8.0f, 0.0f, 0.0f}, 5.0f, 1.5f)) {
        c.check(end->z < -3.5f,
                std::format("rolled fast into a rail, the marble hops it (z {:.2f})", end->z));
    }
    // Into the 45° rail (through (8, -3) along (1, 0, 1)), slowly: turned aside along it, towards -X, without crossing.
    if (const auto end = roll({8.0f, 0.0f, 0.0f}, 1.5f, 3.0f)) {
        const float across = (end->z + 3.0f) - (end->x - 8.0f); // > 0 on the marble's side of the rail
        c.check(end->x < 7.5f && across > 0.0f,
                std::format("an angled rail turns the marble aside without letting it over ({:.2f}, {:.2f})", end->x,
                            end->z));
    }
    {
        // Released on the bank's centre line: it rolls towards the low (-X) side as down a 20° slope would, at
        // 5/7 g sin θ (no rolling resistance applied: that is the slope tests' business).
        const glm::vec3 normal = glm::angleAxis(bank, glm::vec3{0.0f, 0.0f, 1.0f}) * glm::vec3{0.0f, 1.0f, 0.0f};
        auto s = setup(glm::vec3{30.0f, 0.0f, 0.0f} + (normal * kMarbleRadius));
        if (s) {
            const auto ray = s->world.cast_ray(glm::vec3{30.0f, 5.0f, 2.0f}, {0.0f, -10.0f, 0.0f});
            c.check(ray && std::abs(ray->point.y) < 1e-3f, "a banked platform's centre line keeps its height");
            constexpr int kTicks = 120; // 0.5 s, still on the bank
            for (int i = 0; i < kTicks; ++i) {
                s->world.step(kDt);
            }
            const glm::vec3 velocity = s->world.linear_velocity(s->marble);
            const float expected = 5.0f / 7.0f * 9.81f * std::sin(bank) * kTicks * kDt;
            c.check(velocity.x < 0.0f && std::abs(glm::length(velocity) - expected) < 0.05f * expected,
                    std::format("on a 20° bank the marble rolls to the low side at {:.3f} m/s after 0.5 s "
                                "(expected {:.3f})", glm::length(velocity), expected));
        }
    }
}

// Movers (Step 10.2b): parsing, the motion function, geometry, and a marble riding one as the game ticks it.
void test_movers(Checker& c)
{
    kiln::log::info("Taw self test: movers");
    // A shuttle 4 m along -Z: period 6 s, dwell 1 s, so each leg takes 2 s.
    constexpr std::string_view kMoverLevel = "[[platform]]\nposition = [0, 0, 0]\nsize = [3, 0.3, 3]\n"
                                             "[[mover]]\nposition = [0, 0, -3]\nsize = [2, 0.3, 2]\n"
                                             "travel = [0, 0, -4]\nperiod = 6\ndwell = 1\n"
                                             "[start]\nposition = [0, 0, 0]\n[goal]\nposition = [0, 0, 0]\n";
    auto level = parse_level(kMoverLevel, "mover.toml");
    if (!c.expect(level, "a level with a mover parses")) {
        return;
    }
    c.check(level->movers.size() == 1, "it has one mover");
    if (level->movers.size() != 1) {
        return;
    }
    const Mover& m = level->movers.front();
    const auto near = [](const glm::vec3& a, const glm::vec3& b) { return glm::length(a - b) < 1e-5f; };
    c.check(near(mover_offset(m, 0.0), glm::vec3{0.0f}) && near(mover_offset(m, 1.0), glm::vec3{0.0f}) &&
                near(mover_offset(m, 2.0), {0.0f, 0.0f, -2.0f}) && near(mover_offset(m, 3.0), {0.0f, 0.0f, -4.0f}) &&
                near(mover_offset(m, 4.0), {0.0f, 0.0f, -4.0f}) && near(mover_offset(m, 5.0), {0.0f, 0.0f, -2.0f}) &&
                near(mover_offset(m, 6.0), glm::vec3{0.0f}),
            "a mover dwells at its start, eases out (halfway at mid-leg), dwells at the end, and comes back");
    c.check(near(mover_offset(m, 600.0 + 2.0), mover_offset(m, 2.0)) && near(mover_offset(m, -4.0), mover_offset(m, 2.0)),
            "its motion repeats every period, for negative times too");
    Mover shifted = m;
    shifted.phase = 3.0f;
    c.check(near(mover_offset(shifted, 0.0), mover_offset(m, 3.0)), "phase advances the cycle");
    const MoverPeaks peaks = mover_peaks(m);
    c.check(std::abs(peaks.speed - 3.0f) < 1e-5f && std::abs(peaks.acceleration - 6.0f) < 1e-5f,
            "peak speed and acceleration of a smoothstep leg: 1.5 and 6 x travel / time (squared)");
    c.check(!parse_level("[[platform]]\nposition = [0, 0, 0]\nsize = [3, 0.3, 3]\n[[mover]]\nposition = [0, 0, -3]\n"
                         "size = [2, 0.3, 2]\ntravel = [0, 0, -4]\nperiod = 2\ndwell = 0.9\n"
                         "[start]\nposition = [0, 0, 0]\n[goal]\nposition = [0, 0, 0]\n",
                         "short.toml"),
            "a dwell leaving less than a quarter second of travel is rejected");

    const LevelGeometry geometry = build_level(*level);
    c.check(geometry.movers.size() == 1 && geometry.shapes.size() == 1 &&
                near(geometry.movers.front().shape.half_extents, {1.0f, 0.15f, 1.0f}) &&
                near(geometry.movers.front().shape.centre, {0.0f, -0.15f, 0.0f}),
            "a mover is its own geometry, not part of the static body: a box under its top face at its origin");
    c.check(geometry.bounds.min.z < -7.9f, "the level's bounds cover the mover's whole travel");

    // The marble resting on the shuttle, ticked like the game (rolling resistance and brake, move, step), rides a whole
    // cycle without rolling off, and moves with it. Peak acceleration 6 m/s² is beyond what the grip holds (4.5), so
    // this one is gentler: 3 m in 2.5 s legs (2.9 m/s²).
    Mover ride = m;
    ride.travel = {0.0f, 0.0f, -3.0f};
    ride.period = 7.0f;
    auto world = kiln::physics::World::create();
    if (!c.expect(world, "physics world created")) {
        return;
    }
    auto shuttle = add_mover_body(*world, ride, geometry.movers.front());
    auto marble = shuttle ? add_marble(*world, ride.position + glm::vec3{0.0f, kMarbleRadius, 0.0f})
                          : std::expected<kiln::physics::BodyId, std::string>{std::unexpected("no shuttle")};
    if (!c.expect(shuttle, "shuttle body added") || !c.expect(marble, "marble added on it")) {
        return;
    }
    const float mass = world->mass(*marble);
    constexpr double kDt = 1.0 / 240.0;
    float worst_drift = 0.0f;
    float worst_relative_speed = 0.0f;
    bool grounded = true;
    for (int i = 0; i < 7 * 240; ++i) {
        apply_rolling_resistance(*world, *marble, mass, static_cast<float>(kDt), true);
        world->move_kinematic(*shuttle, ride.position + mover_offset(ride, static_cast<double>(i + 1) * kDt),
                              glm::quat{1.0f, 0.0f, 0.0f, 0.0f}, static_cast<float>(kDt));
        world->step(static_cast<float>(kDt));
        const glm::vec3 offset = world->position(*marble) - world->position(*shuttle);
        worst_drift = std::max(worst_drift, glm::length(glm::vec2{offset.x, offset.z}));
        worst_relative_speed = std::max(
            worst_relative_speed, glm::length(world->linear_velocity(*marble) - world->linear_velocity(*shuttle)));
        grounded = grounded && ground_contact(*world, *marble).has_value();
    }
    c.check(grounded && worst_drift < 0.25f,
            std::format("the released marble rides a shuttle's whole cycle on it (drifts {:.3f} m at most)",
                        worst_drift));
    c.check(worst_relative_speed < 0.3f,
            std::format("and moves with it ({:.3f} m/s relative at most)", worst_relative_speed));
    const auto contact = ground_contact(*world, *marble);
    c.check(contact && contact->moving, "the ground contact reports a moving surface");
}

// Spinners (Step 10.2c): parsing, the motion function, geometry, and a marble swept off its spot by one.
void test_spinners(Checker& c)
{
    kiln::log::info("Taw self test: spinners");
    // Two arms of 2 m at 60 degrees/s: a quarter turn in 1.5 s, a pass every 3 s.
    constexpr std::string_view kSpinnerLevel = "[[platform]]\nposition = [0, 0, 0]\nsize = [8, 0.3, 8]\n"
                                               "[[spinner]]\nposition = [0, 0, 0]\nlength = 2\nspeed = 60\narms = 2\n"
                                               "[start]\nposition = [0, 0, 3]\n[goal]\nposition = [0, 0, 3]\n";
    auto level = parse_level(kSpinnerLevel, "spinner.toml");
    if (!c.expect(level, "a level with a spinner parses")) {
        return;
    }
    c.check(level->spinners.size() == 1 && level->spinners.front().arms == 2, "it has one two-armed spinner");
    if (level->spinners.size() != 1) {
        return;
    }
    const Spinner& s = level->spinners.front();
    // Its cherry arm knocks as plain wood, its walnut hub in walnut.
    const LevelGeometry built = build_level(*level);
    c.check(built.spinners.size() == 1 && built.spinners.front().shapes.size() == 2 &&
                !built.spinners.front().shapes.front().walnut && built.spinners.front().shapes.back().walnut,
            "a spinner's arm is plain wood for impact sounds, its hub walnut");
    const auto near = [](const glm::vec3& a, const glm::vec3& b) { return glm::length(a - b) < 1e-4f; };
    const glm::vec3 arm{1.0f, 0.0f, 0.0f};
    c.check(near(spinner_rotation(s, 0.0) * arm, arm) && near(spinner_rotation(s, 1.5) * arm, {0.0f, 0.0f, -1.0f}),
            "a spinner starts along +X and turns counterclockwise seen from above (+X towards -Z)");
    auto clockwise = parse_level(std::string{kSpinnerLevel}.replace(kSpinnerLevel.find("arms = 2"), 8,
                                                                    "arms = 2\ndirection = \"clockwise\"\nangle = 90"),
                                 "clockwise.toml");
    c.check(clockwise && clockwise->spinners.size() == 1 && clockwise->spinners.front().clockwise &&
                near(spinner_rotation(clockwise->spinners.front(), 0.0) * arm, {0.0f, 0.0f, -1.0f}) &&
                near(spinner_rotation(clockwise->spinners.front(), 1.5) * arm, arm),
            "angle sets where it starts, direction = \"clockwise\" turns it the other way");
    // Across the 720 degree wrap (12 s at 60 degrees/s) and after a long run, consecutive ticks stay close as
    // quaternions, not just as rotations: no sign flip that the physics would read as a whole extra turn.
    constexpr double kDt = 1.0 / 240.0;
    bool continuous = true;
    for (const double t : {12.0, 24.0, 3600.0 * 12.0}) {
        continuous = continuous && glm::dot(spinner_rotation(s, t - kDt), spinner_rotation(s, t)) > 0.99f;
    }
    c.check(continuous, "its rotation is continuous over the wrap, also after hours");
    const SpinnerPeaks peaks = spinner_peaks(s);
    c.check(std::abs(peaks.tip_speed - (glm::radians(60.0f) * 2.0f)) < 1e-4f &&
                std::abs(peaks.pass_interval - 3.0f) < 1e-4f,
            std::format("tip speed {:.2f} m/s, a pass every {:.1f} s", peaks.tip_speed, peaks.pass_interval));
    const auto rejected = [](std::string_view spinner) {
        const std::string text = std::format("[[platform]]\nposition = [0, 0, 0]\nsize = [8, 0.3, 8]\n[[spinner]]\n{}"
                                             "[start]\nposition = [0, 0, 3]\n[goal]\nposition = [0, 0, 3]\n",
                                             spinner);
        return !parse_level(text, "bad.toml").has_value();
    };
    c.check(rejected("position = [0, 0, 0]\nlength = 2\nspeed = 1\n") &&
                rejected("position = [0, 0, 0]\nlength = 2\nspeed = 60\narms = 3\n") &&
                rejected("position = [0, 0, 0]\nlength = 2\nspeed = 60\narms = 1.5\n") &&
                rejected("position = [0, 0, 0]\nlength = 0.5\nwidth = 1\nspeed = 60\n") &&
                rejected("position = [0, 0, 0]\nlength = 2\nspeed = -60\n") &&
                rejected("position = [0, 0, 0]\nlength = 2\nspeed = 60\ndirection = \"left\"\n") &&
                rejected("position = [0, 0, 0]\nspeed = 60\n"),
            "a spinner too slow to read, with a negative speed or an unknown direction, with 3 or 1.5 arms, wider "
            "than long, or without a length is rejected");

    const LevelGeometry geometry = build_level(*level);
    c.check(geometry.spinners.size() == 1 && geometry.spinners.front().shapes.size() == 2 &&
                geometry.shapes.size() == 1,
            "a spinner is its own geometry (arm and hub), not part of the static body");
    if (geometry.spinners.size() != 1 || geometry.spinners.front().shapes.size() != 2) {
        return;
    }
    const CollisionShape& arm_shape = geometry.spinners.front().shapes.front();
    c.check(near(arm_shape.half_extents, {2.0f, s.height * 0.5f, s.width * 0.5f}) &&
                std::abs((arm_shape.centre.y - arm_shape.half_extents.y) - kSpinnerClearance) < 1e-5f &&
                arm_shape.centre.y + arm_shape.half_extents.y > kMarbleRadius,
            "two arms make one bar through the axis, clear of the surface and above the marble's centre");

    // A marble resting in the arm's path, ticked like the game (rolling resistance and brake, move, step), is swept
    // along: it ends up moving away, and never ends up inside or on top of the arm.
    auto world = kiln::physics::World::create();
    if (!c.expect(world, "physics world created")) {
        return;
    }
    const glm::vec3 rest{1.5f * std::numbers::sqrt2_v<float> / 2.0f, kMarbleRadius,
                         -1.5f * std::numbers::sqrt2_v<float> / 2.0f}; // 45 degrees round, 1.5 m out
    auto floor = add_level_body(*world, geometry);
    auto spinner = floor ? add_spinner_body(*world, s, geometry.spinners.front())
                         : std::expected<kiln::physics::BodyId, std::string>{std::unexpected("no floor")};
    auto marble = spinner ? add_marble(*world, rest)
                          : std::expected<kiln::physics::BodyId, std::string>{std::unexpected("no spinner")};
    if (!c.expect(floor, "floor added") || !c.expect(spinner, "spinner body added") ||
        !c.expect(marble, "marble added in its path")) {
        return;
    }
    const float mass = world->mass(*marble);
    float fastest = 0.0f;
    float highest = 0.0f;
    for (int i = 0; i < 2 * 240; ++i) {
        apply_rolling_resistance(*world, *marble, mass, static_cast<float>(kDt), true);
        world->move_kinematic(*spinner, s.position, spinner_rotation(s, static_cast<double>(i + 1) * kDt),
                              static_cast<float>(kDt));
        world->step(static_cast<float>(kDt));
        fastest = std::max(fastest, glm::length(world->linear_velocity(*marble)));
        highest = std::max(highest, world->position(*marble).y);
    }
    const glm::vec3 end = world->position(*marble);
    c.check(fastest > 1.0f && glm::length(end - rest) > 0.5f,
            std::format("the arm sweeps a resting marble along (up to {:.2f} m/s, {:.2f} m from its spot)", fastest,
                        glm::length(end - rest)));
    c.check(highest < kMarbleRadius + 0.1f,
            std::format("it is pushed, not lifted onto the arm (centre at most {:.3f} m up)", highest));
}

// Pegs (Step 10.2d): parsing with defaults and rejection, the mesh and the collision cylinder from the same numbers,
// a separate steel body, and steel's livelier bounce: a marble dropped onto a peg's cap rebounds with steel's
// restitution, onto wood with wood's, measured as the rebound over the impact speed.
void test_pegs(Checker& c)
{
    kiln::log::info("Taw self test: steel pegs");
    constexpr std::string_view kPegLevel = "[[platform]]\nposition = [0, 0, 0]\nsize = [8, 0.3, 8]\n"
                                           "[[peg]]\nposition = [1, 0, -1]\n"
                                           "[[peg]]\nposition = [-2, 0, 2]\nradius = 0.6\nheight = 0.4\n"
                                           "[start]\nposition = [0, 0, 3]\n[goal]\nposition = [0, 0, 3]\n";
    auto level = parse_level(kPegLevel, "pegs.toml");
    if (!c.expect(level, "a level with pegs parses")) {
        return;
    }
    c.check(level->pegs.size() == 2 && level->pegs[0].radius == Peg{}.radius && level->pegs[0].height == Peg{}.height &&
                level->pegs[1].radius == 0.6f && level->pegs[1].height == 0.4f,
            "pegs are read, with a default radius and height");
    const auto rejected = [](std::string_view peg) {
        const std::string text = std::format("[[platform]]\nposition = [0, 0, 0]\nsize = [8, 0.3, 8]\n[[peg]]\n{}"
                                             "[start]\nposition = [0, 0, 3]\n[goal]\nposition = [0, 0, 3]\n",
                                             peg);
        return !parse_level(text, "bad.toml").has_value();
    };
    c.check(rejected("radius = 0.2\n") && rejected("position = [0, 0, 0]\nradius = 0.01\n") &&
                rejected("position = [0, 0, 0]\nheight = 0.05\n") && rejected("position = [0, 0, 0]\nwidth = 1\n"),
            "a peg without a position, too thin, too short or with an unknown key is rejected");

    const LevelGeometry geometry = build_level(*level);
    c.check(geometry.pegs.size() == 2 && geometry.shapes.size() == 1,
            "pegs are their own geometry, not part of the wooden body");
    if (geometry.pegs.size() != 2) {
        return;
    }
    bool agree = true;
    for (std::size_t i = 0; i < geometry.pegs.size(); ++i) {
        const Peg& peg = level->pegs[i];
        const PegGeometry& g = geometry.pegs[i];
        Bounds rendered = kEmptyBounds;
        for (const kiln::Vertex& v : g.mesh.vertices) {
            rendered.min = glm::min(rendered.min, v.position + peg.position);
            rendered.max = glm::max(rendered.max, v.position + peg.position);
        }
        const glm::vec3 half{g.shape.radius, g.shape.half_height, g.shape.radius};
        agree = agree && g.shape.kind == CollisionShape::Kind::Cylinder && std::abs(g.shape.radius - peg.radius) < 1e-6f &&
                std::abs(g.shape.convex_radius - kPegRimRadius) < 1e-6f &&
                std::abs((2.0f * g.shape.half_height) - peg.height) < 1e-6f &&
                glm::all(glm::lessThan(glm::abs(rendered.min - (g.shape.centre - half)), glm::vec3{1e-4f})) &&
                glm::all(glm::lessThan(glm::abs(rendered.max - (g.shape.centre + half)), glm::vec3{1e-4f})) &&
                std::abs(rendered.min.y - peg.position.y) < 1e-5f;
    }
    c.check(agree, "each peg's mesh and collision cylinder agree, standing on its position");
    c.check(geometry.bounds.max.y >= 0.6f - 1e-4f, "the level's bounds include the pegs");

    // Drops onto a 0.6 m peg's cap and onto the bare wooden floor, from 0.8 m, at the game's tick.
    constexpr float kDt = 1.0f / 240.0f;
    const auto rebound = [&](bool onto_peg) -> std::optional<float> {
        auto world = kiln::physics::World::create();
        if (!world) {
            return std::nullopt;
        }
        auto floor = add_level_body(*world, geometry);
        auto pegs = add_peg_body(*world, geometry);
        if (!floor || !pegs || !pegs->has_value()) {
            return std::nullopt;
        }
        const glm::vec3 surface = onto_peg ? glm::vec3{-2.0f, 0.4f, 2.0f} : glm::vec3{2.0f, 0.0f, 2.0f};
        auto marble = add_marble(*world, surface + glm::vec3{0.0f, kMarbleRadius + 0.8f, 0.0f});
        if (!marble) {
            return std::nullopt;
        }
        float impact = 0.0f;
        float up = 0.0f;
        for (int i = 0; i < 240; ++i) {
            const float before = world->linear_velocity(*marble).y;
            world->step(static_cast<float>(kDt));
            const float after = world->linear_velocity(*marble).y;
            if (before < 0.0f && after > 0.0f && impact == 0.0f) {
                impact = -before;
                up = after;
            }
        }
        return impact > 0.0f ? std::optional{up / impact} : std::nullopt;
    };
    const std::optional<float> steel = rebound(true);
    const std::optional<float> wood = rebound(false);
    if (!steel || !wood) {
        c.check(false, "marble dropped onto steel and onto wood, and both bounce");
        return;
    }
    kiln::log::info("         rebound over impact speed: steel {:.3f}, wood {:.3f}", *steel, *wood);
    c.check(std::abs(*steel - kSteelMaterial.restitution) < 0.05f &&
                std::abs(*wood - std::max(kWoodMaterial.restitution, kGlassMaterial.restitution)) < 0.05f,
            "the marble bounces off steel with steel's restitution, off wood with wood's");
}

// The run: the clock starts on the first push and stops at the goal, falls count until then, R restarts; the title bar
// text. (The finish line's crossing is test_checkpoints()': the same swept line.)
void test_run(Checker& c)
{
    kiln::log::info("Taw self test: run, goal, title");
    constexpr double kDt = 1.0 / 240.0;
    Run run;
    run.tick(kDt);
    c.check(run.state() == RunState::Ready && run.seconds() == 0.0 && !run.finish(),
            "before the first push the clock stands still and the goal doesn't count");
    run.pushed();
    for (int i = 0; i < 240; ++i) {
        run.tick(kDt);
    }
    run.fell();
    run.fell();
    c.check(run.state() == RunState::Running && std::abs(run.seconds() - 1.0) < 1e-9 && run.falls() == 2,
            "the first push starts the clock; falls are counted");
    const bool first = run.finish();
    const bool second = run.finish();
    run.tick(kDt);
    run.fell();
    c.check(first && !second && run.state() == RunState::Finished && std::abs(run.seconds() - 1.0) < 1e-9 &&
                run.falls() == 2,
            "reaching the goal stops the clock once; falls after it don't count");
    std::array<char, 128> buffer{};
    const std::string finished{format_run_title(buffer, "First steps", run)};
    run.restart();
    const std::string ready{format_run_title(buffer, "First steps", run)};
    c.check(run.state() == RunState::Ready && run.seconds() == 0.0 && run.falls() == 0, "restart resets everything");

    run.pushed();
    for (int i = 0; i < 2999; ++i) { // 12.496 s: shown rounded down
        run.tick(kDt);
    }
    run.fell();
    const std::string running{format_run_title(buffer, "First steps", run)};
    c.check(ready == "Taw · First steps · WASD to start" && running == "Taw · First steps · 12.4 s · 1 fall" &&
                finished == "Taw · First steps · finished in 1.00 s · 2 falls · R to restart",
            std::format("the title shows the run ('{}', '{}', '{}')", ready, running, finished));
    std::array<char, 10> small{};
    std::array<char, 5> tiny{}; // "Taw " and the first of the two bytes of '·'
    const InputHints pad_keys{.roll = "left stick", .restart = "Triangle", .next = "Cross", .menu = "Options"};
    Run pad_run;
    const std::string pad_ready{format_run_title(buffer, "First steps", pad_run, pad_keys)};
    pad_run.pushed();
    pad_run.finish();
    c.check(pad_ready == "Taw · First steps · left stick to start" &&
                format_run_title(buffer, "First steps", pad_run, pad_keys) ==
                    "Taw · First steps · finished in 0.00 s · 0 falls · Triangle to restart",
            "with a controller in use, the title names its controls");
    c.check(format_run_title(small, "First steps", run) == "Taw · Fir" && format_run_title(tiny, "x", run) == "Taw ",
            "a title too long for its buffer is cut short, never in the middle of a UTF-8 character");
    // A long level name is cut short (never splitting a character), so the run's status still fits in 128 bytes.
    const std::string long_name(200, 'x');
    const std::string accented = std::string(kMaxTitleNameLength - 1, 'x') + "é"; // 'é' is bytes 48 and 49
    const std::string long_title{format_run_title(buffer, long_name, run)};
    const std::string accented_title{format_run_title(buffer, accented, run)};
    c.check(long_title == "Taw · " + std::string(kMaxTitleNameLength, 'x') + " · 12.4 s · 1 fall" &&
                accented_title == "Taw · " + std::string(kMaxTitleNameLength - 1, 'x') + " · 12.4 s · 1 fall",
            "a long level name is shortened so the time and falls still show");

}

void test_checkpoints(Checker& c)
{
    kiln::log::info("Taw self test: checkpoint lines (PLAN 10.3a, 10.8a)");
    // A floor (x -5..5, z -20..2) with a checkpoint across it, then a 2 m wide arm heading left (x -11..-5,
    // z -13..-11) with the second, and the goal on the floor beyond them.
    constexpr std::string_view kText = "[start]\nposition = [0, 0, 0]\n[goal]\nposition = [0, 0, -18]\n"
                                       "[[platform]]\nposition = [0, 0, -9]\nsize = [10, 0.3, 22]\n"
                                       "[[platform]]\nposition = [-8, 0, -12]\nsize = [6, 0.3, 2]\n"
                                       "[[checkpoint]]\nposition = [0, 0, -6]\n"
                                       "[[checkpoint]]\nposition = [-8, 0.005, -12]\ndirection = \"left\"\n";
    auto level = parse_level(kText, "checkpoints.toml");
    const Level* l = c.expect(level, "a level with checkpoints parses");
    if (l == nullptr) {
        return;
    }
    c.check(l->checkpoints.size() == 2 && l->checkpoints[0].position == glm::vec3{0.0f, 0.0f, -6.0f} &&
                l->checkpoints[0].across == glm::vec3{1.0f, 0.0f, 0.0f} && l->checkpoints[0].half_length == 5.0f &&
                l->checkpoints[1].position == glm::vec3{-8.0f, 0.005f, -12.0f} &&
                l->checkpoints[1].across == glm::vec3{0.0f, 0.0f, 1.0f} && l->checkpoints[1].half_length == 1.0f,
            "checkpoints are read in file (course) order, each a line across its platform's whole width");

    std::string too_many;
    for (std::size_t i = 0; i <= kMaxCheckpoints; ++i) {
        too_many += "[[checkpoint]]\nposition = [0, 0, 0]\n";
    }
    for (const auto& [what, text, expected] :
         {std::tuple{"a checkpoint without a position", std::string{"[[checkpoint]]\n"},
                     std::string{"a [[checkpoint]] is missing 'position'"}},
          std::tuple{"a checkpoint with a size", std::string{"[[checkpoint]]\nposition = [0, 0, 0]\nsize = 2\n"},
                     std::string{"unknown key 'size' in a [[checkpoint]]"}},
          std::tuple{"a checkpoint with a wrong direction",
                     std::string{"[[checkpoint]]\nposition = [0, 0, 0]\ndirection = \"up\"\n"},
                     std::string{R"('direction' must be "forward", "back", "left" or "right")"}},
          std::tuple{"a checkpoint off every platform", std::string{"[[checkpoint]]\nposition = [0, 0, 3]\n"},
                     std::string{"a [[checkpoint]] must stand on the top face of a flat (unbanked) [[platform]]"}},
          std::tuple{"a checkpoint above a platform", std::string{"[[checkpoint]]\nposition = [0, 0.05, 0]\n"},
                     std::string{"a [[checkpoint]] must stand on the top face of a flat (unbanked) [[platform]]"}},
          std::tuple{"a checkpoint on a banked platform",
                     std::string{"[[checkpoint]]\nposition = [10, 0, 0]\n"
                                 "[[platform]]\nposition = [10, 0, 0]\nsize = [2, 0.3, 2]\nbank = 10\n"},
                     std::string{"a [[checkpoint]] must stand on the top face of a flat (unbanked) [[platform]]"}},
          std::tuple{"a checkpoint off its platform's centre", std::string{"[[checkpoint]]\nposition = [0.3, 0, 0]\n"},
                     std::string{"a [[checkpoint]] must be centred across its platform: it is 0.300 m off x = 0.000"}},
          std::tuple{"a checkpoint heading left, off centre",
                     std::string{"[[checkpoint]]\nposition = [0, 0, -0.2]\ndirection = \"left\"\n"},
                     std::string{"it is -0.200 m off z = 0.000"}},
          std::tuple{"too many checkpoints", too_many,
                     std::format("a level may have at most {} [[checkpoint]]s", kMaxCheckpoints)}}) {
        const std::string bad = text + "[[platform]]\nposition = [0, 0, 0]\nsize = [1, 1, 1]\n" +
                                "[start]\nposition = [0, 0, 0]\n[goal]\nposition = [0, 0, 0]\n";
        auto parsed = parse_level(bad, "bad.toml");
        const bool ok = !parsed && parsed.error().find(expected) != std::string::npos;
        c.check(ok, std::format("rejected with a clear error: {}", what));
        if (!ok) {
            kiln::log::error("         got: {}", parsed ? std::string{"(parsed)"} : parsed.error());
        }
    }

    // The crossing: swept between two ticks' centres, so no speed skips it; either way; the whole width.
    const CourseLine& across_x = l->checkpoints[0];
    const CourseLine& across_z = l->checkpoints[1];
    constexpr float kR = kMarbleRadius;
    const auto at = [](float x, float y, float z) { return glm::vec3{x, y, z}; };
    const float edge = across_x.half_length + kR; // the marble's side touching the line's end
    const float top = kLineHeight + kR;     // its underside touching the poles' top
    c.check(crosses_line(across_x, at(0, kR, -5.99f), at(0, kR, -6.01f), kR) &&
                crosses_line(across_x, at(0, kR, -5.9f), at(0, kR, -6.025f), kR) && // 30 m/s, one tick
                crosses_line(across_x, at(0, kR, 0.0f), at(0, kR, -12.0f), kR) &&   // a whole run in one tick
                crosses_line(across_x, at(0, kR, -6.1f), at(0, kR, -5.9f), kR) &&   // backwards
                crosses_line(across_x, at(0, kR, -5.9f), at(0, kR, -6.0f), kR) &&   // ending on it
                crosses_line(across_x, at(edge - 0.001f, kR, -5.9f), at(edge - 0.001f, kR, -6.1f), kR) &&
                crosses_line(across_x, at(-(edge - 0.001f), kR, -5.9f), at(-(edge - 0.001f), kR, -6.1f), kR) &&
                crosses_line(across_x, at(0, top - 0.001f, -5.9f), at(0, top - 0.001f, -6.1f), kR) && // a hop
                crosses_line(across_x, at(3, kR, -5.0f), at(-3, 1.0f, -7.0f), kR) && // diagonal, in the air
                crosses_line(across_z, at(-7.9f, kR, -12.0f), at(-8.1f, kR, -12.0f), kR) &&
                crosses_line(across_z, at(-7.9f, kR, -13.49f), at(-8.1f, kR, -13.49f), kR),
            "a checkpoint line is crossed at any speed, either way, across the platform's whole width and on a hop");
    c.check(!crosses_line(across_x, at(0, kR, -5.0f), at(0, kR, -5.9f), kR) &&  // short of it
                !crosses_line(across_x, at(0, kR, -6.0f), at(0, kR, -6.1f), kR) && // starting on it
                !crosses_line(across_x, at(0, kR, -6.1f), at(0, kR, -7.0f), kR) && // beyond it
                !crosses_line(across_x, at(edge + 0.01f, kR, -5.9f), at(edge + 0.01f, kR, -6.1f), kR) &&
                !crosses_line(across_x, at(0, top + 0.01f, -5.9f), at(0, top + 0.01f, -6.1f), kR) &&
                !crosses_line(across_x, at(0, -kR - 0.01f, -5.9f), at(0, -kR - 0.01f, -6.1f), kR) &&
                !crosses_line(across_z, at(-7.9f, kR, -13.51f), at(-8.1f, kR, -13.51f), kR) &&
                !crosses_line(across_z, at(-7.0f, kR, -11.0f), at(-7.0f, kR, -13.0f), kR), // along it
            "not beside the platform, above the poles, under the surface, short of the line, along it or starting on it");

    // The finish is a line like the checkpoints, read from [goal] with the same rules.
    c.check(l->goal.position == glm::vec3{0.0f, 0.0f, -18.0f} && l->goal.across == glm::vec3{1.0f, 0.0f, 0.0f} &&
                l->goal.half_length == 5.0f && crosses_line(l->goal, at(0, kR, -17.9f), at(0, kR, -18.1f), kR) &&
                !crosses_line(l->goal, at(5.6f, kR, -17.9f), at(5.6f, kR, -18.1f), kR),
            "the finish is a line across its platform, crossed like a checkpoint's");
    for (const auto& [what, text, expected] :
         {std::tuple{"a finish off every platform", std::string{"[goal]\nposition = [0, 0, 3]\n"},
                     std::string{"the [goal] must stand on the top face of a flat (unbanked) [[platform]]"}},
          std::tuple{"a finish off its platform's centre", std::string{"[goal]\nposition = [0.3, 0, 0]\n"},
                     std::string{"the [goal] must be centred across its platform: it is 0.300 m off x = 0.000"}},
          std::tuple{"a finish with a size", std::string{"[goal]\nposition = [0, 0, 0]\nsize = 2\n"},
                     std::string{"unknown key 'size' in the [goal]"}}}) {
        const std::string bad =
            text + "[[platform]]\nposition = [0, 0, 0]\nsize = [1, 1, 1]\n[start]\nposition = [0, 0, 0]\n";
        auto parsed = parse_level(bad, "bad.toml");
        const bool ok = !parsed && parsed.error().find(expected) != std::string::npos;
        c.check(ok, std::format("rejected with a clear error: {}", what));
        if (!ok) {
            kiln::log::error("         got: {}", parsed ? std::string{"(parsed)"} : parsed.error());
        }
    }

    // The bands are drawn on their own (so their look can change): not in the merged level mesh, no collision shape.
    // A band is 6 mm thin and its platform's width less the inset across it.
    const LevelGeometry g = build_level(*l);
    const bool merged = std::ranges::any_of(g.mesh.vertices, [](const kiln::Vertex& v) { return v.position.y > 1e-4f; });
    const auto bounds_of = [](const kiln::MeshData& mesh) {
        Bounds b = kEmptyBounds;
        for (const kiln::Vertex& v : mesh.vertices) {
            b.min = glm::min(b.min, v.position);
            b.max = glm::max(b.max, v.position);
        }
        return b;
    };
    const kiln::MeshData finish_band = line_band_mesh(l->goal, true);
    const Bounds finish_bounds = bounds_of(finish_band);
    const Bounds band_x = bounds_of(line_band_mesh(across_x, false));
    const Bounds band_z = bounds_of(line_band_mesh(across_z, false));
    const auto near = [](float a, float b) { return std::abs(a - b) < 1e-4f; };
    // The mesh reaches past the paint by the filter's room, but not past the platform's edges, however near they are.
    CourseLine at_edge = across_x;
    at_edge.room = 0.1f;
    CourseLine roomy = across_x;
    roomy.room = 5.0f;
    const float half_stripe = kCheckpointBandWidth * 0.5f;
    c.check(near(bounds_of(line_band_mesh(at_edge, false)).max.z, 0.1f - kLineBandInset) &&
                near(bounds_of(line_band_mesh(roomy, false)).max.z, half_stripe + kLineBlendRoom),
            "a line's mesh has room to blend its paint, but stays on its platform");
    const auto half_band = [&](const CourseLine& line) {
        return std::min(half_stripe + kLineBlendRoom, line.room - kLineBandInset);
    };
    c.check(!merged && g.shapes.size() == 2 && g.pegs.empty() && near(band_x.min.y, 0.0f) &&
                near(band_x.max.y, 0.006f) && near(band_x.max.x, 5.0f - kLineBandInset) &&
                near(band_x.min.x, -(5.0f - kLineBandInset)) && near(band_x.max.z, half_band(across_x)) &&
                near(band_z.max.z, 1.0f - kLineBandInset) && near(band_z.max.x, half_band(across_z)),
            "a checkpoint's line is 6 mm thin across its platform, drawn on its own without collision; no line "
            "adds a peg");
    const bool finish_along_x = std::abs(l->goal.across.x) > 0.5f;
    const float finish_length = finish_along_x ? finish_bounds.max.x : finish_bounds.max.z;
    const float finish_width = finish_along_x ? finish_bounds.max.z : finish_bounds.max.x;
    // The paint itself is line.frag's, from the uv (metres along and across the line) and the params.
    const glm::vec4 paint = line_band_params(l->goal, true);
    const glm::vec4 stripe = line_band_params(across_x, false);
    const float painted_length = 2.0f * (l->goal.half_length - kLineBandInset);
    const float columns = painted_length / paint.z;
    const bool uv_in_metres = std::ranges::all_of(finish_band.vertices, [&](const kiln::Vertex& v) {
        const float along = finish_along_x ? v.position.x : v.position.z;
        const float across = finish_along_x ? v.position.z : v.position.x;
        return near(v.uv.x, along + (0.5f * painted_length)) && near(v.uv.y, across);
    });
    c.check(near(finish_bounds.min.y, 0.0f) && near(finish_bounds.max.y, 0.006f) &&
                near(finish_length, l->goal.half_length - kLineBandInset) &&
                near(finish_width, std::min(paint.x + kLineBlendRoom, l->goal.room - kLineBandInset)) && uv_in_metres &&
                near(paint.x, 0.5f * kFinishSquare * static_cast<float>(kFinishRows)) && near(paint.y, kFinishSquare) &&
                std::abs(columns - std::round(columns)) < 1e-3f && std::abs(paint.z - kFinishSquare) < 0.03f &&
                near(stripe.x, kCheckpointBandWidth * 0.5f) && stripe.y == 0.0f,
            "the finish line is checkered in whole squares across its platform, a checkpoint's line plain");

    // Flags: two on thin poles near each line's ends, only drawn (no peg, no collision).
    const std::array<glm::vec3, 2> poles = line_poles(across_x);
    const float reach = 5.0f - kLinePoleInset;
    const Bounds rod = bounds_of(line_pole_mesh());
    const Bounds cap = bounds_of(line_pole_cap_mesh());
    c.check(poles[0] == glm::vec3{-reach, 0.0f, -6.0f} && poles[1] == glm::vec3{reach, 0.0f, -6.0f} &&
                line_poles(across_z)[1] == glm::vec3{-8.0f, 0.005f, -12.0f + 1.0f - kLinePoleInset} &&
                near(rod.min.y, 0.0f) && near(rod.max.x, kLinePoleRadius) && near(cap.max.y, kFlagPoleHeight) &&
                rod.max.y > cap.min.y && rod.max.y < cap.max.y && near(cap.max.x, kLineCapRadius),
            "a line's capped poles stand on it inside both ends, thin, as tall as a hop that still counts");
    // Each flag points along its line, towards the middle, whatever way the line runs.
    bool inward = true;
    for (const CourseLine* line : {&across_x, &across_z, &l->goal}) {
        for (const glm::vec3& base : line_poles(*line)) {
            const glm::vec3 pointing = line_flag_rotation(*line, base) * glm::vec3{1.0f, 0.0f, 0.0f};
            inward = inward && glm::dot(pointing, glm::normalize(line->position - base)) > 0.9999f;
        }
    }
    c.check(inward, "a line's flags point along it towards its middle");
    const auto flag_ok = [](const kiln::MeshData& flag, glm::vec2 size) {
        Bounds b = kEmptyBounds;
        for (const kiln::Vertex& v : flag.vertices) {
            b.min = glm::min(b.min, v.position);
            b.max = glm::max(b.max, v.position);
        }
        // Every triangle's winding agrees with its normals, or culling would drop the wrong side.
        bool wound = !flag.indices.empty();
        for (std::size_t i = 0; i + 2 < flag.indices.size(); i += 3) {
            const kiln::Vertex& first = flag.vertices[flag.indices[i]];
            const glm::vec3 face = glm::cross(flag.vertices[flag.indices[i + 1]].position - first.position,
                                              flag.vertices[flag.indices[i + 2]].position - first.position);
            wound = wound && glm::dot(face, first.normal) > -1e-7f; // the pennant's tip: no area
        }
        return wound && std::abs(b.min.x - kLinePoleRadius) < 1e-3f &&
               std::abs(b.max.x - (kLinePoleRadius + size.x)) < 1e-3f && std::abs(b.max.y + kFlagDrop) < 1e-3f &&
               std::abs(b.min.y + kFlagDrop + size.y) < 1e-3f && b.min.z == 0.0f && b.max.z == 0.0f;
    };
    const kiln::MeshData checkered = checkered_flag_mesh();
    const auto dark = std::ranges::count_if(checkered.vertices, [](const kiln::Vertex& v) {
        return v.color == kiln::pack_rgba8(glm::vec4{0.02f, 0.02f, 0.02f, 1.0f});
    });
    c.check(flag_ok(checkered, kCheckeredFlagSize) && flag_ok(pennant_mesh(), kPennantSize) &&
                dark * 2 == static_cast<std::ptrdiff_t>(checkered.vertices.size()),
            "flags hang below the pole's cap towards +X, flat; the checkered one is half black, half cream");
    float widest = 0.0f;
    float apart = 0.0f;
    for (int i = 0; i < 2400; ++i) { // 10 s at 240 Hz
        const double t = i / 240.0;
        widest = std::max(widest, std::abs(flag_sway(t, 0.0f)));
        apart = std::max(apart, std::abs(flag_sway(t, 0.0f) - flag_sway(t, 1.7f)));
    }
    c.check(widest <= kFlagSwayMax && widest > 0.5f * kFlagSwayMax && apart > 0.05f,
            std::format("flags sway slightly (at most {:.2f} rad, {:.2f} seen) and not in step", kFlagSwayMax, widest));

    const double period = 1.0 / kFlagRippleRate;
    c.check(flag_ripple_clock(0.0) == 0.0f &&
                std::abs(flag_ripple_clock(period * 0.5) - std::numbers::pi_v<float>) < 1e-4f &&
                std::abs(flag_ripple_clock((36000.0 * period) + (period * 0.25)) -
                         flag_ripple_clock(period * 0.25)) < 1e-4f,
            "the flags' ripple clock turns once a wave and stays exact after hours");

    // The run: which checkpoint a fall respawns on.
    const glm::vec3 start = l->start;
    constexpr double kDt = 1.0 / 240.0;
    Run run;
    run.pushed();
    const glm::vec3 before = respawn_point(start, l->checkpoints, run);
    const bool took_second = run.reach_checkpoint(1);
    const bool took_first = run.reach_checkpoint(0); // rolled back over the first line
    const bool again = run.reach_checkpoint(1);      // still on the second
    c.check(before == start && took_second && !took_first && !again && run.checkpoint() == 1u,
            "only a later checkpoint moves the respawn point (rolling back over an earlier line doesn't)");
    for (int i = 0; i < 480; ++i) {
        run.tick(kDt);
    }
    run.fell();
    c.check(respawn_point(start, l->checkpoints, run) == l->checkpoints[1].position && run.falls() == 1 &&
                std::abs(run.seconds() - 2.0) < 1e-9 && run.state() == RunState::Running,
            "a fall after a checkpoint respawns on its line's middle: a fall counted, the clock still running");
    Run fresh;
    const bool first_of_fresh = fresh.reach_checkpoint(0);
    run.restart();
    c.check(first_of_fresh && fresh.checkpoint() == 0u && !run.checkpoint().has_value() &&
                respawn_point(start, l->checkpoints, run) == start,
            "a checkpoint counts before the first push too; a restart (R) clears it: back to the start");
    run.pushed();
    (void)run.finish();
    c.check(!run.reach_checkpoint(0) && !run.checkpoint().has_value(), "after the goal, checkpoints are ignored");
    Run stale;
    (void)stale.reach_checkpoint(5);
    c.check(respawn_point(start, l->checkpoints, stale) == start,
            "a checkpoint index beyond the level's checkpoints respawns at the start");
}

void test_probe_anchor(Checker& c)
{
    kiln::log::info("Taw self test: reflection probe anchor and cadence (CPU)");
    const auto near = [](glm::vec3 a, glm::vec3 b, float tolerance) {
        return glm::length(a - b) <= tolerance;
    };
    // The target: 1.6 m towards the camera (against the fixed heading) and 0.8 m up, ~1.8 m away. Yaw 0
    // looks along -Z, so towards the camera is +Z; yaw +90 degrees looks along -X, towards the camera +X.
    const glm::vec3 marble{2.0f, 1.0f, -3.0f};
    c.check(near(probe_anchor_target(marble, 0.0f), marble + glm::vec3{0.0f, kProbeAnchorUp, kProbeAnchorBack},
                 1e-6f) &&
                near(probe_anchor_target(marble, std::numbers::pi_v<float> * 0.5f),
                     marble + glm::vec3{kProbeAnchorBack, kProbeAnchorUp, 0.0f}, 1e-6f) &&
                std::abs(glm::length(probe_anchor_target(marble, 0.7f) - marble) - 1.7889f) < 1e-3f,
            "the anchor target sits 1.6 m towards the camera and 0.8 m up (~1.8 m from the centre)");

    // Place snaps (respawn/teleport): no interpolation from the old anchor, at rest.
    ProbeAnchor anchor;
    anchor.place(marble, 0.0f);
    const glm::vec3 placed = probe_anchor_target(marble, 0.0f);
    c.check(anchor.anchor() == placed && anchor.interpolated(0.0f) == placed && anchor.interpolated(1.0f) == placed,
            "place() snaps the anchor to the target with no interpolation span");

    // The spring chases a moved marble without overshooting, settles on the target, and its result does
    // not depend on how the time is split into ticks (exact solve, like the follow camera).
    const glm::vec3 moved = marble + glm::vec3{3.0f, 1.0f, 0.0f};
    const glm::vec3 moved_target = probe_anchor_target(moved, 0.0f);
    ProbeAnchor coarse;
    coarse.place(marble, 0.0f);
    coarse.update(moved, 0.0f, 0.5f);
    ProbeAnchor fine;
    fine.place(marble, 0.0f);
    for (int tick = 0; tick < 120; ++tick) { // 0.5 s at 240 Hz
        fine.update(moved, 0.0f, 1.0f / 240.0f);
    }
    c.check(near(coarse.anchor(), fine.anchor(), 1e-4f),
            "the anchor spring gives the same result however the time is split into ticks");
    bool overshoot = false;
    float closest = glm::length(placed - moved_target);
    ProbeAnchor settling;
    settling.place(marble, 0.0f);
    for (int tick = 0; tick < 240 * 3; ++tick) {
        settling.update(moved, 0.0f, 1.0f / 240.0f);
        const float distance = glm::length(settling.anchor() - moved_target);
        overshoot = overshoot || distance > closest + 1e-6f;
        closest = std::min(closest, distance);
    }
    c.check(!overshoot && near(settling.anchor(), moved_target, 1e-3f),
            "the anchor spring settles on the target without overshooting");
    // Interpolation spans the last tick only.
    ProbeAnchor span;
    span.place(marble, 0.0f);
    span.update(moved, 0.0f, 1.0f / 240.0f);
    c.check(span.interpolated(0.0f) == placed && span.interpolated(1.0f) == span.anchor() &&
                near(span.interpolated(0.5f), (placed + span.anchor()) * 0.5f, 1e-6f),
            "the rendered anchor interpolates across the last tick");

    // Cadence: interval 1 is every frame; a larger interval waits, forced always captures, 0 means 1.
    c.check(probe_capture_due(1, 1, false) && !probe_capture_due(1, 4, false) && !probe_capture_due(3, 4, false) &&
                probe_capture_due(4, 4, false) && probe_capture_due(1, 4, true) && probe_capture_due(1, 0, false),
            "capture cadence: every frame at interval 1, forced ignores the interval");

    // The last capture, for frames without one and after a failed one: its anchor, enabled; disabled if there is none.
    c.check(probe_last_capture(true, placed) == glm::vec4{placed, kiln::kProbeFlagEnabled} &&
                probe_last_capture(false, placed) == glm::vec4{0.0f},
            "the last capture's anchor is enabled, and no completed capture disables the probe");
}

// The player's camera turn: right is a smaller yaw, it eases to a stop, and the swing back goes the shorter way round.
void test_camera_turn(Checker& c)
{
    kiln::log::info("Taw self test: turning the camera");
    constexpr float kDt = 1.0f / 240.0f;
    constexpr float kCircle = 2.0f * std::numbers::pi_v<float>;
    CameraTurn turn;
    turn.set_heading(0.5f);
    const auto run = [&](float input, bool recentre, int ticks) {
        for (int i = 0; i < ticks; ++i) {
            turn.update({.turn = input, .recentre = recentre && i == 0}, kDt);
        }
    };
    run(0.0f, false, 240);
    const bool still = turn.yaw() == 0.5f;
    run(1.0f, false, 240);
    const float right = turn.yaw() - 0.5f;
    run(0.0f, false, 240);
    const float rest = turn.yaw();
    run(0.0f, false, 240);
    c.check(still && right < -0.9f * kCameraTurnSpeed && right > -kCameraTurnSpeed && turn.yaw() == rest &&
                rest - 0.5f - right > -0.3f,
            std::format("the camera turns while held ({:.2f} rad in 1 s) and stops soon after", right));

    // 1.6 circles to the left: the nearest heading is two circles on, and nothing jumps on the way.
    turn.set_heading(0.0f);
    while (turn.yaw() < 1.6f * kCircle) {
        turn.update({.turn = -1.0f}, kDt);
    }
    float fastest = 0.0f;
    for (int i = 0; i < 120; ++i) {
        const float before = turn.yaw();
        turn.update({.turn = 0.1f, .recentre = i == 0}, kDt); // the click's own small tilt doesn't stop it
        fastest = std::max(fastest, std::abs(turn.yaw() - before));
    }
    run(0.0f, false, 240);
    c.check(std::abs(turn.yaw() - (2.0f * kCircle)) < 0.01f && fastest < 0.1f,
            std::format("recentring swings the shorter way round, without a jump ({:.3f} rad, {:.3f} a tick at most)",
                        turn.yaw(), fastest));

    turn.set_heading(0.0f);
    run(1.0f, false, 240);
    run(0.0f, true, 12);
    const float swinging = turn.yaw();
    run(1.0f, false, 120);
    c.check(turn.yaw() < swinging, "turning takes over from the swing back");
    turn.reset();
    c.check(turn.yaw() == 0.0f, "a reset looks along the course's heading at once");

    // Tilting: up looks up, no further than its ends, and the swing back levels it again.
    turn.reset();
    const auto tilt = [&](float input, int ticks) {
        for (int i = 0; i < ticks; ++i) {
            turn.update({.tilt = input}, kDt);
        }
        return turn.tilt();
    };
    const float a_little = tilt(1.0f, 60);
    const float highest = tilt(1.0f, 480);
    const float lowest_tilt = tilt(-1.0f, 960);
    run(0.0f, true, 480);
    c.check(a_little > 0.1f && a_little < kCameraTiltUp && highest == kCameraTiltUp && lowest_tilt == kCameraTiltDown &&
                turn.tilt() == 0.0f && turn.yaw() == 0.0f,
            "the camera tilts up and down to its ends, and the swing back levels it");

    // The mouse moves it at once, also during the swing back, which then ends that much further on.
    turn.update({.look_right = 0.2f, .look_up = 0.1f}, kDt);
    const bool at_once = std::abs(turn.yaw() + 0.2f) < 1e-6f && std::abs(turn.tilt() - 0.1f) < 1e-6f;
    run(1.0f, false, 240);
    run(0.0f, true, 24);
    turn.update({.look_right = 0.1f}, kDt);
    run(0.0f, false, 480);
    const float nudged = turn.yaw();
    turn.update({.look_up = -9.0f}, kDt);
    c.check(at_once && std::abs(nudged + 0.1f) < 1e-4f && turn.tilt() == kCameraTiltDown,
            std::format("the mouse turns and tilts at once, and the swing back goes on under it ({:.3f} rad)", nudged));
}

// The rolling sound's volume: silent at rest and in the air, fading in at a crawl, the clip's own level at the reference
// speed, capped when fast.
void test_rolling_sound(Checker& c)
{
    kiln::log::info("Taw self test: rolling sound volume and rate");
    c.check(rolling_gain(0.0f, true) == 0.0f && rolling_gain(5.0f, false) == 0.0f, "silent at rest and in the air");
    const float crawl = rolling_gain(0.5f * kRollingSilentBelow, true);
    const float slow = rolling_gain(kRollingSilentBelow, true);
    c.check(crawl > 0.0f && crawl < 0.5f * slow, std::format("fades in at a crawl ({:.3f} then {:.3f})", crawl, slow));
    const float one = rolling_gain(1.0f, true);
    const float three = rolling_gain(3.0f, true);
    c.check(one < 0.03f && three < 0.15f && three > 3.0f * one,
            std::format("quiet at low speed, rising steeply ({:.3f} at 1 m/s, {:.3f} at 3 m/s)", one, three));
    c.check(std::abs(rolling_gain(kPushTopSpeed, true) - kRollingMaxGain) < 1e-6f &&
                rolling_gain(100.0f, true) == kRollingMaxGain,
            "the maximum at the push's top speed, capped beyond");
    c.check(rolling_rate(0.0f) == kRollingMinRate && rolling_rate(kRollingFullSpeed) == kRollingMaxRate &&
                rolling_rate(100.0f) == kRollingMaxRate && rolling_rate(4.0f) > rolling_rate(3.0f) &&
                std::abs(rolling_rate(0.75f * kRollingFullSpeed) - 1.0f) < 1e-5f,
            "the playback rate rises with speed (the clip's own tempo at three-quarters of top speed), capped");
    // The speed it follows: rolling without slipping, both motions agree; sliding, the travel wins; turning
    // without travelling, the rotation wins; a hop's normal velocity and drilling spin don't count (G-052).
    const glm::vec3 up{0.0f, 1.0f, 0.0f};
    const auto near = [](float a, float b) { return std::abs(a - b) < 1e-3f; };
    c.check(near(rolling_speed({3.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -6.0f}, up, kMarbleRadius), 3.0f) &&
                near(rolling_speed({3.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}, up, kMarbleRadius), 3.0f) &&
                near(rolling_speed({0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -6.0f}, up, kMarbleRadius), 3.0f) &&
                near(rolling_speed({3.0f, 2.0f, 0.0f}, {0.0f, 0.0f, -6.0f}, up, kMarbleRadius), 3.0f) &&
                rolling_speed({0.0f, 0.0f, 0.0f}, {0.0f, 8.0f, 0.0f}, up, kMarbleRadius) == 0.0f,
            "rolling speed follows the travel or the rotation, whichever the marble does");
    // On a 30° slope rolling down it: travel and rotation along the slope still agree.
    const glm::vec3 slope_normal{0.0f, 0.8660254f, 0.5f};
    c.check(near(rolling_speed({0.0f, -1.5f, 2.5980762f}, {6.0f, 0.0f, 0.0f}, slope_normal, kMarbleRadius), 3.0f),
            "rolling speed on a slope, from travel and rotation along it");
}

// The impact knock: rolling, resting, flying and pushing don't knock; a bump and a landing do, louder when harder; one
// impact spread over two steps knocks once; a second impact after the cooldown knocks again; a gentle touch knocks
// on steel but not on wood (per-surface thresholds, G-052).
void test_impact_sound(Checker& c)
{
    kiln::log::info("Taw self test: impact detection");
    constexpr float kDt = 1.0f / 240.0f;
    const glm::vec3 gravity = kiln::physics::WorldConfig{}.gravity;
    ImpactDetector detector;
    const glm::vec3 rolling{3.0f, 0.0f, 0.0f};
    const bool quiet = !detector.update(rolling, rolling, gravity, kDt) &&                       // rolling on
                       !detector.update(glm::vec3{0.0f}, glm::vec3{0.0f}, gravity, kDt) &&       // at rest
                       !detector.update(rolling, rolling + (gravity * kDt), gravity, kDt) &&    // flying
                       !detector.update(rolling, rolling + glm::vec3{kPushAcceleration * kDt, 0.0f, 0.0f}, gravity,
                                        kDt); // pushed
    c.check(quiet, "rolling, resting, flying and pushing make no knock");

    const auto bump = detector.update(glm::vec3{2.0f, 0.0f, 0.0f}, glm::vec3{-0.6f, 0.0f, 0.0f}, gravity, kDt);
    const auto echo = detector.update(glm::vec3{-0.6f, 0.0f, 0.0f}, glm::vec3{-1.5f, 0.0f, 0.0f}, gravity, kDt);
    c.check(bump && std::abs(*bump - 2.6f) < 0.05f && !echo,
            std::format("a 2 m/s bump into a block knocks once ({:.2f} m/s), even spread over two steps",
                        bump.value_or(0.0f)));
    for (int i = 0; i < static_cast<int>(kImpactCooldown / kDt) + 1; ++i) {
        static_cast<void>(detector.update(rolling, rolling, gravity, kDt));
    }
    const auto landing = detector.update(glm::vec3{1.0f, -2.4f, 0.0f}, glm::vec3{1.0f, 0.7f, 0.0f}, gravity, kDt);
    c.check(landing.has_value(), "landing from a 0.3 m drop knocks, after the cooldown");
    for (int i = 0; i < static_cast<int>(kImpactCooldown / kDt) + 1; ++i) {
        static_cast<void>(detector.update(rolling, rolling, gravity, kDt));
    }
    // A 1 m/s touch (≈ 1.3 m/s change): too gentle for wood, a knock against a steel peg.
    const bool soft_wood = !detector.update(glm::vec3{1.0f, 0.0f, 0.0f}, glm::vec3{-0.3f, 0.0f, 0.0f}, gravity, kDt);
    const auto steel_tap = detector.update(glm::vec3{1.0f, 0.0f, 0.0f}, glm::vec3{-0.3f, 0.0f, 0.0f}, gravity, kDt,
                                           kImpactSteelMinDelta);
    c.check(soft_wood && steel_tap.has_value() && std::abs(*steel_tap - 1.3f) < 0.05f,
            "a gentle touch knocks on steel but not on wood");
    // A peg and a 1 m walnut block on a platform top at y = 1. Against the peg's side and pushed off it, the marble
    // knocks in steel; against the block's side or landing on its top, in walnut. On the floor beside either, landing
    // (pushed up, as when falling off the block's top), in the air above the peg, or without an impact, on the floor.
    const std::array pegs{Peg{.position = {2.0f, 1.0f, -3.0f}, .radius = 0.15f, .height = 0.6f}};
    const std::array walnut{walnut_box(Block{.position = {5.0f, 1.0f, -3.0f}, .size = {1.0f, 1.0f, 1.0f}})};
    const float touching = 0.15f + kMarbleRadius; // centre to axis when the marble touches the peg's side
    const float resting = 1.0f + kMarbleRadius;   // centre height of a marble on the platform
    const glm::vec3 east{2.0f, 0.0f, 0.0f};
    const glm::vec3 west{-2.0f, 0.0f, 0.0f};
    const glm::vec3 north{0.0f, 0.0f, -2.0f};
    const glm::vec3 up{0.0f, 3.0f, 0.0f};
    const auto surface = [&](float x, float y, float z, const glm::vec3& push) {
        return impact_surface(glm::vec3{x, y, z}, kMarbleRadius, push, pegs, walnut).surface;
    };
    c.check(surface(2.0f + touching, resting, -3.0f, east) == ImpactSurface::Steel &&
                surface(2.0f, resting, -3.0f - touching - 0.04f, north) == ImpactSurface::Steel &&
                surface(2.0f + touching, resting, -3.0f, east + (0.25f * up)) == ImpactSurface::Steel,
            "against a peg's side and pushed off it (straight, bouncing, or a little up), it knocks in steel");
    c.check(surface(5.5f + kMarbleRadius, resting, -3.0f, east) == ImpactSurface::Walnut &&
                surface(5.0f, 2.0f + kMarbleRadius, -3.0f, up) == ImpactSurface::Walnut &&
                surface(4.5f - kMarbleRadius - 0.04f, resting, -2.5f, west) == ImpactSurface::Walnut,
            "against a block's side, landing on its top, or bouncing just off it, in walnut");
    c.check(surface(5.5f + kMarbleRadius + 0.02f, resting, -3.0f, up) == ImpactSurface::Floor &&
                surface(2.0f + touching, resting, -3.0f, up) == ImpactSurface::Floor,
            "landing on the floor right beside a block (falling off its top) or a peg, on the floor");
    // A walnut speed bump (0.18 m tall, its far side at z = 3.3) on the same platform: rolled off it, the marble lands
    // on the floor 0.42 m past it, within the slack of the bump's top edge, which lies ≈ 50° from straight up; it knocks
    // on the floor. Landing on that edge itself (pushed along the edge's normal, tilted by friction), in walnut.
    const std::array speed_bump{walnut_box(Block{.position = {5.0f, 1.0f, 3.0f}, .size = {3.0f, 0.18f, 0.6f}})};
    const glm::vec3 edge{5.0f, 1.18f, 3.3f};
    const glm::vec3 edge_normal{0.0f, 0.6f, 0.8f};
    const glm::vec3 edge_tangent{0.0f, 0.8f, -0.6f};
    c.check(impact_surface({5.0f, resting, 3.3f + 0.42f}, kMarbleRadius, up, {}, speed_bump).surface == ImpactSurface::Floor &&
                impact_surface(edge + (0.51f * edge_normal), kMarbleRadius, (3.0f * edge_normal) + edge_tangent, {},
                               speed_bump).surface == ImpactSurface::Walnut,
            "rolled off a speed bump onto the floor beside it, on the floor; landing on its edge, in walnut");
    // A spinner's walnut box posed by its body (here a 2 m box along +X, 0.15 m half-thick, turned a quarter turn about
    // Y at (10, 1, 0)): it now reaches along -Z, so the marble beside its tip there, pushed off it, knocks in walnut,
    // and where the box pointed before doesn't.
    const CollisionShape arm{.kind = CollisionShape::Kind::Box,
                             .centre = {1.0f, 0.32f, 0.0f},
                             .half_extents = {1.0f, 0.3f, 0.15f}};
    const glm::quat quarter = glm::angleAxis(glm::radians(90.0f), glm::vec3{0.0f, 1.0f, 0.0f});
    const std::array spinner{walnut_box(arm, glm::vec3{10.0f, 1.0f, 0.0f}, quarter)};
    c.check(impact_surface({10.0f + 0.15f + kMarbleRadius, resting, -1.5f}, kMarbleRadius, east, {}, spinner).surface == ImpactSurface::Walnut &&
                impact_surface({11.5f, resting, 0.15f + kMarbleRadius + 0.3f}, kMarbleRadius, east, {}, spinner).surface == ImpactSurface::Floor,
            "against a turned spinner box, in walnut; where it no longer is, on the floor");
    c.check(surface(2.0f + touching + 0.3f, resting, -3.0f, up) == ImpactSurface::Floor &&
                surface(2.0f, 1.0f + 0.6f + kMarbleRadius + 0.3f, -3.0f, up) == ImpactSurface::Floor &&
                surface(5.5f + kMarbleRadius + 0.3f, resting, -3.0f, east) == ImpactSurface::Floor &&
                surface(2.0f + touching, resting, -3.0f, glm::vec3{0.0f}) == ImpactSurface::Floor &&
                impact_surface(glm::vec3{2.0f + touching, resting, -3.0f}, kMarbleRadius, east, {}, {}).surface == ImpactSurface::Floor,
            "away from a peg or a block, above a peg, without an impact, or in a level without either, on the floor");
    // The knock's pitch follows the size of what was hit: the thinnest peg as recorded, never higher, a 0.2 m peg
    // clearly lower and the 0.5 m one at the floor; a 0.8 m block lower and a thin speed bump higher than 0.4 m of
    // walnut, within ±4 semitones; the floor plays as recorded.
    const auto rate = [](ImpactSurface on, float size) { return knock_rate(ImpactHit{.surface = on, .size = size}); };
    c.check(rate(ImpactSurface::Steel, 0.15f) == 1.0f && rate(ImpactSurface::Steel, 0.05f) == 1.0f &&
                rate(ImpactSurface::Steel, 0.2f) < 0.86f && rate(ImpactSurface::Steel, 0.5f) == kPegMinRate,
            std::format("pegs: 0.15 m as recorded, 0.2 m lower ({:.3f}), 0.5 m lowest ({:.3f}), none higher",
                        rate(ImpactSurface::Steel, 0.2f), rate(ImpactSurface::Steel, 0.5f)));
    c.check(rate(ImpactSurface::Walnut, 0.8f) < rate(ImpactSurface::Walnut, 0.6f) &&
                rate(ImpactSurface::Walnut, 0.6f) < 1.0f && rate(ImpactSurface::Walnut, 0.3f) > 1.0f &&
                rate(ImpactSurface::Walnut, 0.18f) > rate(ImpactSurface::Walnut, 0.3f) &&
                rate(ImpactSurface::Floor, 0.3f) == 1.0f,
            std::format("thick walnut knocks lower ({:.3f} at 0.8 m), thin walnut higher ({:.3f} at 0.3 m); floor as "
                        "recorded",
                        rate(ImpactSurface::Walnut, 0.8f), rate(ImpactSurface::Walnut, 0.3f)));
    c.check(impact_surface({5.5f + kMarbleRadius, resting, -3.0f}, kMarbleRadius, east, pegs, walnut).size == 1.0f &&
                impact_surface({2.0f + touching, resting, -3.0f}, kMarbleRadius, east, pegs, walnut).size == 0.15f,
            "the hit reports the block's thickness and the peg's radius");
    // A surface's takes: never the same one twice in a row, and every one of them in use.
    std::array<int, 3> plays{};
    bool repeats = false;
    std::uint32_t take = 0;
    for (std::uint32_t knock = 0; knock < 300; ++knock) {
        const std::uint32_t next = next_take(knock, take, 3);
        repeats = repeats || next == take || next >= 3;
        take = next;
        ++plays.at(take);
    }
    c.check(!repeats && std::ranges::all_of(plays, [](int n) { return n > 50; }) && next_take(7, 0, 1) == 0,
            std::format("knocks change take every time and use all three ({}, {}, {} of 300)", plays[0],
                        plays[1], plays[2]));
    c.check(impact_gain(kImpactWoodMinDelta) < 0.3f &&
                impact_gain(kImpactSteelMinDelta) < impact_gain(kImpactWoodMinDelta) &&
                impact_gain(2.6f) > impact_gain(1.0f) && impact_gain(100.0f) == kImpactMaxGain,
            std::format("quiet at the thresholds ({:.3f} wood), louder when harder, capped",
                        impact_gain(kImpactWoodMinDelta)));
}

// The benchmark runner on synthetic frames (PLAN 10.2i): view order, the settle period left out, GPU samples
// attributed by their frame's tag, exact averages, restarts.
void test_benchmark(Checker& c)
{
    kiln::log::info("Taw self test: benchmark runner");
    constexpr double kFrame = 1.0 / 128.0; // 128 fps: exact in binary, so the frame counts below are exact
    const std::array<double, 5> passes{0.001, 0.002, 0.003, 0.004, 0.005};
    const auto sample = [&](std::uint64_t tag) { return BenchmarkGpuSample{.total = 0.015, .passes = passes, .tag = tag}; };

    // Each frame's GPU times arrive with the next call, tagged as the frame was begun (like the renderer, one later).
    Benchmark benchmark{2, BenchmarkTimes{.settle = 1.0, .hold = 4.0}};
    c.check(benchmark.frame(kFrame, nullptr) == Benchmark::Step::NextView && benchmark.view() == 0,
            "the first frame starts view 0");
    std::uint64_t previous_tag = benchmark.frame_tag();
    int frames = 0;
    Benchmark::Step step = Benchmark::Step::Hold;
    while (step == Benchmark::Step::Hold && frames < 1000) {
        ++frames;
        const BenchmarkGpuSample gpu = sample(previous_tag);
        step = benchmark.frame(kFrame, &gpu);
        previous_tag = benchmark.frame_tag();
    }
    c.check(step == Benchmark::Step::NextView && benchmark.view() == 1 && frames == 512,
            std::format("a view is held for its time, then the next starts ({} frames at 128 fps)", frames));
    const BenchmarkResult& r0 = benchmark.results()[0];
    // Frames 129-512 end after the settle second; the GPU times of frames 129-511 arrived in view 0 (512's is view 1's
    // first frame, untagged as measured).
    c.check(r0.frames == 384 && r0.gpu_samples == 383,
            std::format("the settle second is left out ({} frames, {} GPU samples measured)", r0.frames,
                        r0.gpu_samples));
    c.check(std::abs(r0.fps() - 128.0) < 1e-9 && std::abs(r0.frame_ms() - 7.8125) < 1e-9 &&
                std::abs(r0.gpu_ms() - 15.0) < 1e-9 && std::abs(r0.pass_ms(1) - 2.0) < 1e-9 &&
                std::abs(r0.pass_ms(4) - 5.0) < 1e-9,
            "averages are per measured frame and per GPU sample");

    // A late sample counts towards the view it was rendered in; a settle-period one towards none.
    Benchmark tagged{2, BenchmarkTimes{.settle = 0.5, .hold = 1.0}};
    (void)tagged.frame(kFrame, nullptr);
    std::uint64_t measured_view0 = 0;
    while (tagged.view() == 0) {
        (void)tagged.frame(kFrame, nullptr);
        if ((tagged.frame_tag() & 1U) != 0 && tagged.view() == 0) {
            measured_view0 = tagged.frame_tag();
        }
    }
    const std::uint64_t settling_view1 = tagged.frame_tag();
    const std::uint32_t before = tagged.results()[0].gpu_samples;
    const BenchmarkGpuSample from_view0 = sample(measured_view0);
    const BenchmarkGpuSample from_settle = sample(settling_view1);
    (void)tagged.frame(kFrame, &from_view0);
    (void)tagged.frame(kFrame, &from_settle);
    c.check(measured_view0 != 0 && tagged.results()[0].gpu_samples == before + 1 && tagged.results()[1].gpu_samples == 0,
            "a GPU sample counts towards the view its frame was rendered in, a settle-period one towards none");

    // An interrupted render (a minimized window, a stall) arrives as one long frame: the whole run starts over from
    // view 0, and samples from frames before the restart are dropped.
    const BenchmarkGpuSample stale = sample(measured_view0);
    const Benchmark::Step after_gap = tagged.frame(5.0, nullptr);
    (void)tagged.frame(kFrame, &stale);
    c.check(after_gap == Benchmark::Step::Restart && tagged.view() == 0 && tagged.results()[0].frames == 0 &&
                tagged.results()[0].gpu_samples == 0 && tagged.results()[1].frames == 0 && !tagged.finished(),
            "a long gap restarts the whole run from view 0, and samples from before it are dropped");
    tagged.restart();
    c.check(tagged.view() == 0 && tagged.results()[0].frames == 0, "restart() drops every result so far");

    while (step != Benchmark::Step::Finished && frames < 2000) {
        ++frames;
        step = benchmark.frame(kFrame, nullptr);
    }
    c.check(step == Benchmark::Step::Finished && benchmark.finished() &&
                benchmark.frame(kFrame, nullptr) == Benchmark::Step::Finished && (benchmark.frame_tag() & 1U) == 0,
            "after the last view the run is finished, and stays so");
    // After the last view a few unmeasured frames collect its last GPU times before the results are final.
    Benchmark draining{1, BenchmarkTimes{.settle = 0.0, .hold = 0.25, .drain_frames = 4}};
    (void)draining.frame(kFrame, nullptr);
    std::uint64_t last_measured = 0;
    Benchmark::Step drain_step = Benchmark::Step::Hold;
    int drain_calls = 0;
    std::uint32_t frames_at_end = 0;
    while (drain_step != Benchmark::Step::Finished && drain_calls < 100) {
        ++drain_calls;
        const bool was_measuring = (draining.frame_tag() & 1U) != 0;
        if (was_measuring) {
            last_measured = draining.frame_tag();
        }
        const BenchmarkGpuSample late = sample(last_measured);
        drain_step = draining.frame(kFrame, was_measuring ? nullptr : &late);
        if (was_measuring) {
            frames_at_end = draining.results()[0].frames;
        }
    }
    c.check(drain_step == Benchmark::Step::Finished && draining.results()[0].frames == frames_at_end &&
                draining.results()[0].gpu_samples >= 1,
            "the last view's late GPU times are collected after it, without counting more frames");
    // A stall while draining is still a stall: the run starts over rather than finishing.
    // Hold 0.25 s = 32 frames of 1/128 s after the first call; the 32nd ends the view and starts the drain.
    Benchmark stalled{1, BenchmarkTimes{.settle = 0.0, .hold = 0.25, .drain_frames = 4}};
    (void)stalled.frame(kFrame, nullptr);
    for (int i = 0; i < 32; ++i) {
        (void)stalled.frame(kFrame, nullptr);
    }
    const bool draining_now =
        stalled.results()[0].frames > 0 && (stalled.frame_tag() & 1U) == 0 && !stalled.finished();
    c.check(draining_now, "the benchmark drains after its last view (measured frames, no longer measuring)");
    c.check(draining_now && stalled.frame(1.0, nullptr) == Benchmark::Step::Restart &&
                stalled.results()[0].frames == 0 && !stalled.finished(),
            "a stall while collecting the last GPU times restarts the run");

    const std::array<std::string, 2> names{"first", "second"};
    const std::array<std::string_view, 2> pass_names{"shadow", "probe"};
    const std::string table = format_benchmark_table(names, benchmark.results(), pass_names);
    c.check(table.starts_with("| View | fps | frame ms | gpu ms | shadow | probe |\n|---|---|---|---|---|---|\n") &&
                table.find("| first | 128.0 | ") != std::string::npos &&
                table.find(" | 15.000 | 1.000 | 2.000 |\n") != std::string::npos &&
                table.find("| second |") != std::string::npos,
            "the table has a header, a rule and one row per view");
}

// A view run with captures: each view ends with Step::Capture and waits, unmeasured, until capture_done().
void test_benchmark_capture(Checker& c)
{
    constexpr double kFrame = 1.0 / 128.0;
    Benchmark run{2, BenchmarkTimes{.settle = 0.0, .hold = 0.25, .drain_frames = 0, .capture = true}};
    (void)run.frame(kFrame, nullptr); // starts view 0
    Benchmark::Step step = Benchmark::Step::Hold;
    int frames = 0;
    while (step == Benchmark::Step::Hold && frames < 1000) {
        step = run.frame(kFrame, nullptr);
        ++frames;
    }
    c.check(step == Benchmark::Step::Capture && run.capturing() && run.view() == 0 && frames == 32,
            "a view's hold ends with Step::Capture (32 frames of 1/128 s for 0.25 s)");
    const std::uint32_t measured = run.results()[0].frames;
    bool held = true;
    for (int i = 0; i < 10; ++i) {
        held = held && run.frame(1.0, nullptr) == Benchmark::Step::Hold && (run.frame_tag() & 1U) == 0;
    }
    c.check(held && run.results()[0].frames == measured && run.view() == 0,
            "while the capture is awaited the view is held, unmeasured, even through long frames");
    run.capture_done();
    c.check(run.frame(kFrame, nullptr) == Benchmark::Step::NextView && run.view() == 1 && !run.capturing(),
            "capture_done() moves on to the next view");
    step = Benchmark::Step::Hold;
    while (step == Benchmark::Step::Hold && frames < 2000) {
        step = run.frame(kFrame, nullptr);
        ++frames;
    }
    run.restart();
    c.check(step == Benchmark::Step::Capture && !run.capturing() && run.view() == 0,
            "a restart drops an awaited capture and starts over at view 0");
    run.capture_done(); // not capturing: no effect
    c.check(run.frame(kFrame, nullptr) == Benchmark::Step::Hold, "capture_done() without a capture does nothing");
    while (step != Benchmark::Step::Finished && frames < 5000) {
        step = run.frame(kFrame, nullptr);
        if (step == Benchmark::Step::Capture) {
            run.capture_done();
        }
        ++frames;
    }
    c.check(step == Benchmark::Step::Finished, "the run finishes once the last view's capture is done");
}

// The screenshot directories stay bounded: latest/ and previous/ per view run, the newest N manual shots, and only
// .png files are ever deleted.
void test_shots(Checker& c)
{
    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() /
                          std::format("taw-shots-test-{}", std::chrono::steady_clock::now().time_since_epoch().count());
    const auto touch = [](const fs::path& path) { std::ofstream{path} << "x"; };
    std::error_code ignored;
    // Claim the fixture directory exclusively: a name collision fails the test instead of recursively cleaning
    // up a preexisting same-named directory at the end.
    if (!fs::create_directory(root, ignored) || ignored) {
        c.check(false, "shots test fixture directory claimed");
        return;
    }
    auto first = start_view_run_directory(root);
    c.check(first && *first == root / "latest" && fs::is_directory(*first) && fs::is_empty(*first),
            "a first view run gets an empty latest/");
    if (first) {
        touch(*first / "01-a.png");
    }
    auto second = start_view_run_directory(root);
    c.check(second && fs::is_empty(root / "latest") && fs::exists(root / "previous" / "01-a.png"),
            "the next run moves latest/ to previous/");
    if (second) {
        touch(*second / "01-b.png");
    }
    auto third = start_view_run_directory(root);
    c.check(third && fs::exists(root / "previous" / "01-b.png") && !fs::exists(root / "previous" / "01-a.png"),
            "previous/ holds only the run before (older images deleted)");
    // No latest/ to replace it (a rotation that failed after the rename): previous/ is kept, not deleted early.
    fs::remove_all(root / "latest", ignored);
    auto recovered = start_view_run_directory(root);
    c.check(recovered && fs::exists(root / "previous" / "01-b.png") && fs::is_empty(root / "latest"),
            "a previous/ with no latest/ to replace it is kept");
    // An atomic writer's leftover temp in latest/ (a save interrupted before its rename): it rotates into
    // previous/ like a shot and is cleaned up with it, instead of refusing every run after. A look-alike refuses.
    touch(root / "latest" / "01-b.png.0123456789abcdef.tmp");
    auto with_temp = start_view_run_directory(root);
    c.check(with_temp && fs::exists(root / "previous" / "01-b.png.0123456789abcdef.tmp"),
            "a leftover atomic temp rotates into previous/ like a shot");
    auto cleaned_temp = start_view_run_directory(root);
    c.check(cleaned_temp && !fs::exists(root / "previous" / "01-b.png.0123456789abcdef.tmp"),
            "a leftover atomic temp is cleaned up with previous/");
    touch(root / "previous" / "01-b.png.bad.tmp");
    auto bogus_temp = start_view_run_directory(root);
    c.check(!bogus_temp && fs::exists(root / "previous" / "01-b.png.bad.tmp"),
            "a look-alike temporary name still refuses the run");
    fs::remove(root / "previous" / "01-b.png.bad.tmp", ignored);
    touch(root / "previous" / "01-b.png"); // the state the foreign-entry checks below expect
    for (const std::string_view foreign : {"notes.txt", "photo.png"}) {
        touch(root / "previous" / foreign);
        auto refused = start_view_run_directory(root);
        c.check(!refused && fs::exists(root / "previous" / foreign) && fs::exists(root / "previous" / "01-b.png"),
                std::format("a previous/ also holding '{}' is left alone, its screenshots too, and the run refused",
                            foreign));
        fs::remove(root / "previous" / foreign, ignored);
    }
    fs::remove_all(root / "previous", ignored);
    touch(root / "previous");
    auto not_directory = start_view_run_directory(root);
    c.check(!not_directory && fs::is_regular_file(root / "previous"),
            "a file named previous is left alone and the run refused");
    fs::remove(root / "previous", ignored);
    // A link's target might hold anything. Creating links needs a privilege on Windows: checked where it works.
    const fs::path elsewhere = root / "elsewhere";
    fs::create_directories(elsewhere, ignored);
    touch(elsewhere / "01-x.png");
    std::error_code linked;
    fs::create_directory_symlink(elsewhere, root / "previous", linked);
    if (!linked) {
        auto through_link = start_view_run_directory(root);
        c.check(!through_link && fs::exists(elsewhere / "01-x.png"),
                "a previous/ that is a link is refused, its target untouched");
        fs::remove(root / "previous", ignored);
        std::error_code level_linked;
        fs::create_directory_symlink(elsewhere, root / "linked-level", level_linked);
        if (!level_linked) {
            auto through_level_link = start_view_run_directory(root / "linked-level");
            c.check(!through_level_link && fs::exists(elsewhere / "01-x.png") && !fs::exists(elsewhere / "latest"),
                    "a level directory that is a link is refused, its target untouched");
        }
    }

    const fs::path manual = root / "manual";
    fs::create_directories(manual);
    for (int i = 0; i < 5; ++i) {
        touch(manual / std::format("2026121{}-000000-000.png", i));
    }
    touch(manual / "keep.txt");
    touch(manual / "00000000-photo.png");
    touch(manual / "20261212-000000-000.png.0123456789abcdef.tmp");
    prune_shots(manual, 3);
    c.check(!fs::exists(manual / "20261210-000000-000.png") && !fs::exists(manual / "20261211-000000-000.png") &&
                fs::exists(manual / "20261212-000000-000.png") && fs::exists(manual / "20261214-000000-000.png") &&
                fs::exists(manual / "keep.txt") && fs::exists(manual / "00000000-photo.png") &&
                fs::exists(manual / "20261212-000000-000.png.0123456789abcdef.tmp"),
            "prune_shots keeps the newest F12 shots and touches nothing else (a manual temp may be another session's)");
    // A manual/ that is a link: pruning it would delete in its target. Checked where links can be created.
    const fs::path manual_elsewhere = root / "manual-elsewhere";
    fs::create_directories(manual_elsewhere, ignored);
    touch(manual_elsewhere / "20261210-000000-000.png");
    std::error_code manual_linked;
    fs::create_directory_symlink(manual_elsewhere, root / "manual-link", manual_linked);
    if (!manual_linked) {
        prune_shots(root / "manual-link", 0);
        c.check(fs::exists(manual_elsewhere / "20261210-000000-000.png") && is_link(root / "manual-link") &&
                    !is_link(manual_elsewhere) && !is_link(root / "does-not-exist"),
                "prune_shots through a linked manual/ deletes nothing; is_link sees the link itself");
    }
    // Leftover one-shot temporaries: recognized shot.png temps go, look-alikes and shot.png itself stay.
    touch(root / "shot.png.0123456789abcdef.tmp");
    touch(root / "shot.png.bad.tmp");
    touch(root / "shot.png");
    remove_one_shot_temporaries(root);
    c.check(!fs::exists(root / "shot.png.0123456789abcdef.tmp") && fs::exists(root / "shot.png.bad.tmp") &&
                fs::exists(root / "shot.png"),
            "one-shot temporaries are cleaned up, look-alikes and shot.png left alone");
    c.check(view_shot_name(4, "spinner ramp") == "05-spinner_ramp.png" &&
                view_shot_name(0, "../a/b:c.d") == "01-___a_b_c_d.png" &&
                view_shot_name(0, std::string(300, 'v')) == "01-" + std::string(kMaxShotNameChars, 'v') + ".png",
            "view shots are numbered, their names kept to short plain file names");
    c.check(is_view_shot_name(view_shot_name(63, std::string(300, 'v'))) && is_view_shot_name("01-a.png") &&
                !is_view_shot_name("photo.png") && !is_view_shot_name("01-.png") && !is_view_shot_name("01-a b.png"),
            "view shot names are recognised, others not");
    c.check(shot_directory_name("benchmark") == "benchmark" && shot_directory_name("..") == "__" &&
                shot_directory_name("") == "level",
            "level directory names are plain (never . or ..)");
    const auto time = std::chrono::sys_days{std::chrono::year{2026} / 12 / 15} + std::chrono::hours{10} +
                      std::chrono::minutes{15} + std::chrono::seconds{30} + std::chrono::milliseconds{7};
    c.check(manual_shot_name(time) == "20261215-101530-007.png" && is_manual_shot_name(manual_shot_name(time)) &&
                !is_manual_shot_name("20261215-101530-007.jpg") && !is_manual_shot_name("2026121x-101530-007.png"),
            "manual shot names are UTC times to the ms, and recognised");
    fs::remove_all(root, ignored);
}

void test_hud_format(Checker& c)
{
    kiln::log::info("Taw self test: HUD text formatting");
    constexpr double kDt = 1.0 / 240.0;
    Run run;
    std::array<char, 96> buffer{};
    c.check(format_hud_time(buffer, run) == "0.0", "ready: zero clock");
    run.pushed();
    for (int i = 0; i < 2999; ++i) { // 12.496 s: tenths rounded down
        run.tick(kDt);
    }
    c.check(format_hud_time(buffer, run) == "12.4", "running: tenths rounded down");
    run.finish();
    c.check(format_hud_time(buffer, run) == "12.50", "finished: hundredths");
    run.restart();
    c.check(format_hud_time(buffer, run) == "0.0", "restart clears the clock");
    std::array<char, 2> tiny{};
    c.check(format_hud_time(tiny, run) == "0." && format_hud_time(std::span<char>{}, run).empty(),
            "a short buffer truncates, an empty one writes nothing");
    // The record line: one tick faster shows apart from the best even where the hundredths look the same.
    const double best = 41.0 + (55.0 * kDt); // 41.229 s
    c.check(format_record_gain(buffer, best - kDt, best) == "New record! -0.004 s" &&
                format_record_gain(buffer, best - 1.25, best) == "New record! -1.250 s" &&
                format_record_gain(buffer, best, best) == "New record!" &&
                format_record_gain(buffer, best, std::nullopt) == "New record!",
            "the record line shows the time gained to the millisecond, and nothing gained at the same time");

    // Splits (PLAN 10.8b): both times rounded to the hundredth first, so a split matches the card's time and best.
    c.check(split_hundredths(best - 1.23, best) == -123 && split_hundredths(best + 0.45, best) == 45 &&
                split_hundredths(best, best) == 0,
            "a split is the difference in hundredths, negative when ahead");
    // 41 s + 6 ticks shows "41.02", though its product with 100 rounds to 4103: the split must follow the shown time.
    const double tie = 41.0 + (6.0 * kDt);
    c.check(split_hundredths(41.234, 41.226) == 0 && split_hundredths(41.236, 41.234) == 1 &&
                split_hundredths(tie, 41.02) == 0 && split_hundredths(best - kDt, best) == -1,
            "a split compares the times as shown: 41.23 vs 41.23 is even, a tie at 41.025 rounds as its '41.02'");
    c.check(!split_hundredths(41.0, 1.2345678901234567e19).has_value() &&
                !split_hundredths(std::numeric_limits<double>::infinity(), 41.0).has_value() &&
                split_hundredths(9.0e15, 0.0) == 900000000000000000,
            "a time too long to show in hundredths has no split (a saved best near 1e19 s parses), a long one does");
    c.check(format_split(buffer, -123) == "-1.23 s" && format_split(buffer, 45) == "+0.45 s" &&
                format_split(buffer, 0) == "0.00 s" && format_split(buffer, -5) == "-0.05 s" &&
                format_split(buffer, 6123) == "+61.23 s",
            "a split reads -1.23 s ahead, +0.45 s behind, 0.00 s even");
    c.check(format_split(tiny, 45) == "+0" && format_split(std::span<char>{}, 45).empty() &&
                format_split(std::span<char>{tiny.data(), 1}, 0) == "0",
            "a short buffer truncates a split, an empty one writes nothing");
    c.check(format_split(buffer, std::numeric_limits<std::int64_t>::min()) == "-92233720368547758.08 s",
            "the most negative split formats without overflow");
    const glm::vec4 ahead = split_color(-1);
    const glm::vec4 behind = split_color(1);
    const glm::vec4 even = split_color(0);
    c.check(ahead.g > ahead.r && behind.r > behind.g && even != ahead && even != behind &&
                std::abs(even.r - even.g) < 0.05f,
            "a split is green ahead, red behind and neutral grey even");

    // The finish card's entrance (PLAN 11.2): nothing at first, the card in place before the medal lands, then still.
    const FinishMotion start = finish_motion(0.0);
    const FinishMotion landed = finish_motion(0.5);
    const FinishMotion settled = finish_motion(kFinishMotionSeconds);
    const FinishMotion later = finish_motion(60.0);
    c.check(start.card_opacity == 0.0f && start.card_drop > 0.0f && start.medal_opacity == 0.0f &&
                landed.card_opacity == 1.0f && landed.card_drop == 0.0f && landed.medal_opacity == 1.0f &&
                landed.medal_lift == 0.0f && landed.medal_scale == 1.0f && finish_motion(0.6).medal_lift > 0.0f,
            "the finish card rises in, then its medal lands and bounces once");
    c.check(settled.card_opacity == 1.0f && settled.card_drop == 0.0f && settled.medal_opacity == 1.0f &&
                settled.medal_lift == 0.0f && settled.medal_scale == 1.0f && later.card_opacity == 1.0f &&
                later.card_drop == 0.0f && later.medal_lift == 0.0f && later.medal_scale == 1.0f &&
                kFinishMotionSeconds < 1.0,
            "the finish card has settled within a second");

    // Medals (PLAN 10.5): at or under a time as shown earns it; the creator's must be beaten, and isn't announced.
    const MedalTimes times{.gold = 9.0, .silver = 10.0, .bronze = 16.5, .creator = 8.458};
    c.check(medal_for(9.0, times) == Medal::Gold && medal_for(9.0 + kDt, times) == Medal::Gold &&
                medal_for(9.0 + (2.0 * kDt), times) == Medal::Silver && medal_for(10.0, times) == Medal::Silver &&
                medal_for(10.01, times) == Medal::Bronze && medal_for(16.5, times) == Medal::Bronze &&
                medal_for(16.51, times) == Medal::None,
            "a time that reads at or under a medal's earns it");
    c.check(medal_for(2030.0 * kDt, times) == Medal::Gold && medal_for(2029.0 * kDt, times) == Medal::Creator &&
                medal_for(8.458, times) == Medal::Gold,
            "the creator's own run earns gold; one tick faster earns the creator's medal");
    const auto after_none = next_medal(Medal::None, times);
    const auto after_silver = next_medal(Medal::Silver, times);
    c.check(after_none && after_none->medal == Medal::Bronze && after_none->seconds == 16.5 && after_silver &&
                after_silver->medal == Medal::Gold && !next_medal(Medal::Gold, times) &&
                !next_medal(Medal::Creator, times),
            "the next medal is named up to gold, never the hidden one");
}

void test_progress(Checker& c)
{
    kiln::log::info("Taw self test: saved progress (bests, unlocks, file round trip)");
    // Every course on one revision here; the game reads the real ones from the level files (PLAN 10.9).
    constexpr std::uint32_t kRevision = 3;
    CourseRevisions revs{};
    revs.fill(kRevision);
    const auto parse = [&revs](std::string_view text) { return parse_progress(text, revs); };
    const auto load = [&revs](const std::filesystem::path& path) { return load_progress_file(path, revs); };
    Progress progress{revs};
    c.check(progress.unlocked(0) && !progress.unlocked(1) && !progress.unlocked(2),
            "only the first course starts unlocked");
    c.check(progress.record_finish(0, 41.234, 2) && progress.course(0).finished &&
                progress.course(0).best_seconds.value_or(0.0) == 41.234 && progress.course(0).best_falls == 2,
            "a first finish records the best");
    c.check(progress.unlocked(1) && !progress.unlocked(2), "finishing a course unlocks the next");
    c.check(!progress.record_finish(0, 42.0, 0) && progress.course(0).best_falls == 2,
            "a slower finish doesn't replace the best");
    c.check(!progress.record_finish(0, 41.234, 3) && progress.course(0).best_falls == 2,
            "an equal time with more falls doesn't replace the best");
    c.check(progress.record_finish(0, 41.234, 1) && progress.course(0).best_falls == 1,
            "an equal time with fewer falls does");
    c.check(progress.record_finish(0, 40.0, 9) && progress.course(0).best_falls == 9,
            "a faster time at any falls does");

    namespace fs = std::filesystem;
    const fs::path root = fs::temp_directory_path() /
                          std::format("taw-progress-test-{}", std::chrono::steady_clock::now().time_since_epoch().count());
    std::error_code ignored;
    if (!fs::create_directory(root, ignored) || ignored) {
        c.check(false, "progress test fixture directory claimed");
        return;
    }
    const fs::path file = root / "progress.toml";
    (void)progress.record_finish(1, 55.5, 0);
    progress.set_last_course(1);
    const bool saved = save_progress_file(file, progress).has_value();
    auto loaded = load(file);
    const bool round_trip = saved && loaded && loaded->course(0).best_falls == 9 && loaded->course(0).finished &&
                            loaded->course(1).best_seconds.value_or(0.0) == 55.5 &&
                            loaded->last_course().value_or(99) == 1 && loaded->unlocked(2);
    c.check(round_trip, "progress round-trips through progress.toml (bests, unlocks, last course)");

    Progress precise{revs};
    (void)precise.record_finish(0, 241.0 / 240.0, 5);
    const fs::path precise_file = root / "precise.toml";
    auto precise_loaded = save_progress_file(precise_file, precise) ? load(precise_file) : std::unexpected(std::string{"save failed"});
    c.check(precise_loaded && precise_loaded->record_finish(0, 241.0 / 240.0, 4),
            "a non-millisecond-aligned best round-trips exactly (equal time, fewer falls still wins after reload)");

    const fs::path missing = root / "absent" / "progress.toml";
    auto fresh = load(missing);
    c.check(fresh && !fresh->course(0).finished && !fresh->last_course().has_value(),
            "a missing progress file starts fresh");

    const fs::path corrupt = root / "corrupt.toml";
    { std::ofstream{corrupt} << "this is not [valid toml"; }
    auto recovered = load(corrupt);
    c.check(recovered && !fs::exists(corrupt) && fs::exists(fs::path{corrupt.string() + ".bad"}),
            "an unparsable progress file is renamed .bad and starts fresh");

    const fs::path no_dir = root / "nope" / "progress.toml";
    c.check(!save_progress_file(no_dir, progress).has_value(), "saving into a missing directory fails cleanly");

    // Whole-number seconds stay a TOML float ("40.0", not "40"), even past int64's range.
    Progress whole{revs};
    (void)whole.record_finish(0, 40.0, 0);
    (void)whole.record_finish(1, 1.2345678901234567e19, 0);
    auto whole_parsed = parse(serialize_progress(whole));
    c.check(whole_parsed && whole_parsed->course(0).best_seconds.value_or(0.0) == 40.0 &&
                whole_parsed->course(1).best_seconds.value_or(0.0) == 1.2345678901234567e19,
            "whole-number best times serialize as floats and round-trip");

    // Two instances: B's stale snapshot (saved on course entry) must not clobber A's newer finish.
    const fs::path shared = root / "shared.toml";
    Progress instance_a{revs};
    (void)instance_a.record_finish(0, 40.0, 1);
    instance_a.set_last_course(0);
    Progress instance_b{revs}; // started before A finished: nothing recorded
    instance_b.set_last_course(0);
    const bool both_saved = save_progress_file(shared, instance_a).has_value() &&
                            save_progress_file(shared, instance_b).has_value();
    auto merged_loaded = load(shared);
    c.check(both_saved && merged_loaded && merged_loaded->course(0).finished &&
                merged_loaded->course(0).best_seconds.value_or(0.0) == 40.0 &&
                merged_loaded->last_course().value_or(99) == 0,
            "a stale instance's save merges instead of clobbering a newer finish");

    // Course revisions: a best counts only on the layout it was set on (the level file's `revision`).
    const std::uint32_t revision = kRevision;
    const auto course0 = [&](std::string_view extra) {
        return parse(std::format("[{}]\nfinished = true\nbest_seconds = 30.0\nbest_falls = 1\n{}",
                                          kCourses[0].id, extra));
    };
    c.check(serialize_progress(whole).find(std::format("best_revision = {}", revision)) != std::string::npos,
            "a best is saved with its course's revision");
    auto same = course0(std::format("best_revision = {}\n", revision));
    c.check(same && same->course(0).best_seconds.value_or(0.0) == 30.0 && same->course(0).best_falls == 1,
            "a best from the course's revision is kept");
    auto stale = course0(std::format("best_revision = {}\n", revision + 1));
    c.check(stale && stale->course(0).finished && !stale->course(0).best_seconds.has_value() &&
                stale->course(0).best_falls == 0 && stale->unlocked(1),
            "a best from another revision is dropped; the course stays finished and the next unlocked");
    // A newer build's best (a later revision) isn't this build's, but rides back out untouched (G-108's wipe must
    // not let an older build destroy records set after it).
    Progress older = stale.value_or(Progress{revs});
    (void)older.record_finish(0, 20.0, 0); // this build's own, faster best on its older layout
    const std::string written_back = serialize_progress(older);
    c.check(stale->course(0).newer.has_value() && stale->course(0).newer.value_or(NewerBest{}).revision == revision + 1 &&
                written_back.find(std::format("best_seconds = 30.0\nbest_falls = 1\nbest_revision = {}", revision + 1)) !=
                    std::string::npos &&
                written_back.find("best_seconds = 20.0") == std::string::npos,
            "a best from a later revision is kept and written back in place of this build's own");
    auto older_revision = course0(std::format("best_revision = {}\n", revision - 1));
    c.check(revision < 2 || (older_revision && !older_revision->course(0).newer.has_value() &&
                             !older_revision->course(0).best_seconds.has_value()),
            "a best from an earlier revision is dropped, not kept");
    auto legacy = course0("");
    c.check(legacy && legacy->course(0).best_seconds.has_value() == (revision == 1),
            "a best without a revision counts as revision 1");
    c.check(!course0("best_revision = 0\n") && !course0("best_revision = \"2\"\n"),
            "a best_revision that isn't a positive integer fails to parse");
    // toml++'s value<T>() converts across types; progress keys take only their own (best_seconds: any number).
    c.check(!course0("best_revision = true\n") && !course0("best_revision = 1.0\n"),
            "best_revision rejects a boolean and a float");
    const auto keys = [&](std::string_view body) {
        return parse(std::format("[{}]\n{}", kCourses[0].id, body));
    };
    c.check(!keys("best_seconds = 30.0\nbest_falls = true\n") && !keys("best_seconds = 30.0\nbest_falls = 1.0\n"),
            "best_falls rejects a boolean and a float");
    c.check(!keys("finished = 1\n") && !keys("best_seconds = true\n"),
            "finished rejects an integer, best_seconds a boolean");
    auto integer_seconds = keys(std::format("best_seconds = 40\nbest_falls = 2\nbest_revision = {}\n", revision));
    c.check(integer_seconds && integer_seconds->course(0).best_seconds.value_or(0.0) == 40.0 &&
                integer_seconds->course(0).best_falls == 2,
            "an integer best_seconds still reads as a time");

    // A course whose level file didn't load has no revision: its best is kept untouched and written back.
    CourseRevisions unknown_revs = revs;
    unknown_revs[0].reset();
    auto unjudged = parse_progress(std::format("[{}]\nfinished = true\nbest_seconds = 30.0\nbest_falls = 1\n"
                                               "best_revision = 2\n",
                                               kCourses[0].id),
                                   unknown_revs);
    c.check(unjudged && unjudged->course(0).finished && !unjudged->course(0).best_seconds.has_value() &&
                unjudged->course(0).newer.has_value() &&
                serialize_progress(*unjudged).find("best_seconds = 30.0\nbest_falls = 1\nbest_revision = 2") !=
                    std::string::npos,
            "a best on a course with no known revision is kept and written back untouched");

    Progress unknown_progress{unknown_revs};
    c.check(!unknown_progress.record_finish(0, 25.0, 0) && unknown_progress.course(0).finished &&
                !unknown_progress.course(0).best_seconds.has_value() && unknown_progress.unlocked(1) &&
                serialize_progress(unknown_progress).find("best_seconds") == std::string::npos,
            "a finish on a course with no known revision counts as finished but sets and saves no best");

    // A file whose best was dropped still unlocks: a stale instance's save keeps the course finished.
    const fs::path cleared = root / "cleared.toml";
    { std::ofstream{cleared} << std::format("[{}]\nfinished = true\nbest_seconds = 30.0\nbest_falls = 0\n"
                                            "best_revision = {}\n", kCourses[0].id, revision + 1); }
    auto cleared_saved = save_progress_file(cleared, Progress{revs}) ? load(cleared)
                                                                 : std::unexpected(std::string{"save failed"});
    c.check(cleared_saved && cleared_saved->course(0).finished && !cleared_saved->course(0).best_seconds.has_value(),
            "merging a file whose best was dropped keeps the course finished");

    // Unknown courses (tables a newer build wrote for courses this build doesn't ship) are kept and written
    // back, so an older build saving this file never drops a newer course's finish (A-099).
    const auto unknown_named = [](const Progress& parsed_progress,
                                  std::string_view id) -> const UnknownCourse* {
        for (const UnknownCourse& unknown : parsed_progress.unknown_courses()) {
            if (unknown.id == id) {
                return &unknown;
            }
        }
        return nullptr;
    };
    auto future = parse("[level9]\nfinished = true\nbest_seconds = 42.25\nbest_falls = 2\n"
                                 "best_revision = 3\n");
    const UnknownCourse* kept = future ? unknown_named(*future, "level9") : nullptr;
    c.check(kept && kept->finished && kept->best_seconds.value_or(0.0) == 42.25 && kept->best_falls == 2 &&
                kept->best_revision.value_or(0) == 3,
            "an unknown course table is kept with its finish and best");
    auto future_round = future ? parse(serialize_progress(*future))
                               : std::unexpected(std::string{"parse failed"});
    const UnknownCourse* round = future_round ? unknown_named(*future_round, "level9") : nullptr;
    c.check(round && round->best_seconds.value_or(0.0) == 42.25 && round->best_revision.value_or(0) == 3,
            "an unknown course survives a serialize round-trip");
    auto future_ill = parse("[level9]\nfinished = 1\nbest_seconds = \"soon\"\n");
    const UnknownCourse* ill = future_ill ? unknown_named(*future_ill, "level9") : nullptr;
    c.check(ill && !ill->finished && !ill->best_seconds.has_value(),
            "an unknown course's ill-typed fields are skipped, never a parse failure");

    // The downgrade save: this instance's memory holds no level9 (as an older build's wouldn't); the file does.
    const fs::path downgrade = root / "downgrade.toml";
    { std::ofstream{downgrade} << "[level9]\nfinished = true\nbest_seconds = 42.25\nbest_falls = 2\nbest_revision = 3\n"; }
    Progress stale_instance{revs};
    stale_instance.set_last_course(0);
    auto downgrade_loaded = save_progress_file(downgrade, stale_instance) ? load(downgrade)
                                                                          : std::unexpected(std::string{"save failed"});
    const UnknownCourse* survived = downgrade_loaded ? unknown_named(*downgrade_loaded, "level9") : nullptr;
    c.check(survived && survived->best_seconds.value_or(0.0) == 42.25 &&
                downgrade_loaded->last_course().value_or(99) == 0,
            "saving from an instance without the unknown course preserves its record");

    // Unknown records merge by the better-best rule, both ways.
    auto mine = parse("[level9]\nfinished = true\nbest_seconds = 50.0\nbest_falls = 0\nbest_revision = 3\n");
    auto merged_down = (mine && save_progress_file(downgrade, *mine).has_value()) ? load(downgrade)
                                                                                  : std::unexpected(std::string{"save failed"});
    const UnknownCourse* down = merged_down ? unknown_named(*merged_down, "level9") : nullptr;
    c.check(down && down->best_seconds.value_or(0.0) == 42.25,
            "the file's better unknown best wins the merge");
    auto mine_better = parse("[level9]\nfinished = true\nbest_seconds = 30.0\nbest_falls = 4\nbest_revision = 3\n");
    auto merged_up = (mine_better && save_progress_file(downgrade, *mine_better).has_value())
                         ? load(downgrade)
                         : std::unexpected(std::string{"save failed"});
    const UnknownCourse* up = merged_up ? unknown_named(*merged_up, "level9") : nullptr;
    c.check(up && up->best_seconds.value_or(0.0) == 30.0 && up->best_falls == 4,
            "this instance's better unknown best wins the merge");

    // Across revisions bests are incomparable (the owning build drops a mismatched one on load), so the disk
    // record stands however fast a stale snapshot's obsolete-layout time looks.
    const fs::path revisions = root / "revisions.toml";
    { std::ofstream{revisions} << "[level9]\nfinished = true\nbest_seconds = 30.0\nbest_falls = 0\nbest_revision = 2\n"; }
    auto stale_rev = parse("[level9]\nfinished = true\nbest_seconds = 10.0\nbest_falls = 0\nbest_revision = 1\n");
    auto merged_rev = (stale_rev && save_progress_file(revisions, *stale_rev).has_value()) ? load(revisions)
                                                                                          : std::unexpected(std::string{"save failed"});
    const UnknownCourse* across = merged_rev ? unknown_named(*merged_rev, "level9") : nullptr;
    c.check(across && across->best_seconds.value_or(0.0) == 30.0 && across->best_revision.value_or(0) == 2,
            "across revisions the disk record stands; a stale faster obsolete best does not replace it");

    // A well-typed best_falls with no time is still part of the unknown record.
    auto falls_only = parse("[level9]\nfinished = true\nbest_falls = 7\n");
    auto falls_round = falls_only ? parse(serialize_progress(*falls_only))
                                  : std::unexpected(std::string{"parse failed"});
    const UnknownCourse* falls_only_kept = falls_round ? unknown_named(*falls_round, "level9") : nullptr;
    c.check(falls_only_kept && falls_only_kept->best_falls == 7 && !falls_only_kept->best_seconds.has_value(),
            "an unknown course's best_falls survives a round-trip without a best time");

    // A save whose serialized form would pass the read limit fails instead of writing an unreadable file.
    std::string many;
    for (int i = 0; i < 30000; ++i) {
        many += std::format("[u{}]\nfinished = true\n", i);
    }
    auto crowded = parse(many);
    const fs::path crowded_file = root / "crowded.toml";
    const std::string sentinel = std::format("[{}]\nfinished = true\n", kCourses[0].id);
    { std::ofstream{crowded_file} << sentinel; }
    const bool crowded_saved = crowded && save_progress_file(crowded_file, *crowded).has_value();
    std::string after;
    if (std::ifstream in{crowded_file}; in) {
        after.assign(std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{});
    }
    c.check(crowded && !crowded_saved && after == sentinel,
            "a save serializing past the read limit fails and leaves the previous file alone");

    // A save never destroys a file it couldn't merge: an unparsable one is backed up first, an unreadable one kept.
    const fs::path strict = root / "strict.toml";
    const fs::path strict_bad = fs::path{strict.string() + ".bad"};
    const std::string rejected = std::format("[{}]\nfinished = true\nbest_seconds = 30.0\nbest_falls = 1.0\n",
                                             kCourses[0].id);
    { std::ofstream{strict} << rejected; }
    Progress fresh_session{revs};
    (void)fresh_session.record_finish(1, 50.0, 0);
    const bool strict_saved = save_progress_file(strict, fresh_session).has_value();
    auto strict_loaded = load(strict);
    std::string backup;
    if (std::ifstream in{strict_bad}; in) {
        backup.assign(std::istreambuf_iterator<char>{in}, std::istreambuf_iterator<char>{});
    }
    c.check(strict_saved && backup == rejected && strict_loaded &&
                strict_loaded->course(1).best_seconds.value_or(0.0) == 50.0,
            "saving over an unparsable file backs it up as .bad first, then writes the new progress");
    const fs::path unreadable = root / "unreadable.toml";
    c.check(fs::create_directory(unreadable, ignored) && !save_progress_file(unreadable, fresh_session).has_value() &&
                fs::is_directory(unreadable),
            "saving over a file that can't be read fails and leaves it alone");
    fs::remove_all(root, ignored);
}

// The race ghost (PLAN 10.7): recording on the run clock, playback, the file format and its rejections, the
// better-run rule on save, the progress setting and the menu entry.
void test_ghost(Checker& c)
{
    kiln::log::info("Self test: race ghost (recording, playback, ghost files)");
    constexpr double kDt = 1.0 / 240.0;
    GhostRecorder recorder;
    recorder.reserve(2);
    double seconds = 0.0;
    const glm::quat upright{1.0f, 0.0f, 0.0f, 0.0f};
    for (int tick = 0; tick < 240; ++tick) {
        seconds += kDt; // as Run::tick() sums the clock
        recorder.record(seconds, glm::vec3{static_cast<float>(seconds), 0.0f, 0.0f}, upright);
    }
    const std::vector<GhostSample>& samples = recorder.run().samples;
    bool on_time = samples.size() == 31;
    for (std::size_t i = 1; on_time && i < samples.size(); ++i) {
        on_time = std::abs(samples[i].position.x - (static_cast<float>(i) / 30.0f)) < 1e-5f && !samples[i].cut;
    }
    c.check(on_time, "the recorder takes one sample every 8th tick from the first push (31 in a second)");

    recorder.cut();
    for (int tick = 0; tick < 8; ++tick) {
        seconds += kDt;
        recorder.record(seconds, glm::vec3{100.0f, 0.0f, 0.0f}, upright);
    }
    c.check(recorder.run().samples.size() == 32 && recorder.run().samples.back().cut &&
                !recorder.run().samples[30].cut,
            "a respawn makes the next sample a cut");
    recorder.reach_checkpoint(1, 0.5);
    recorder.reach_checkpoint(1, 0.9);
    recorder.reach_checkpoint(5, 0.9); // past the course's checkpoints: ignored
    c.check(recorder.run().checkpoint_seconds.size() == 2 && recorder.run().checkpoint_seconds[0] < 0.0 &&
                recorder.run().checkpoint_seconds[1] == 0.5,
            "a checkpoint keeps the time it was first reached");

    const std::array<GhostSample, 3> line{GhostSample{.position = {0.0f, 0.0f, 0.0f}},
                                          GhostSample{.position = {1.0f, 0.0f, 0.0f},
                                                      .rotation = glm::angleAxis(1.0f, glm::vec3{0.0f, 1.0f, 0.0f})},
                                          GhostSample{.position = {9.0f, 0.0f, 0.0f}, .cut = true}};
    const auto half = ghost_pose(line, kGhostSampleSeconds * 0.5);
    const auto before = ghost_pose(line, -1.0);
    const auto falling = ghost_pose(line, kGhostSampleSeconds * 1.5);
    const auto after = ghost_pose(line, 99.0);
    c.check(half && std::abs(half->position.x - 0.5f) < 1e-5f &&
                std::abs(glm::angle(half->rotation) - 0.5f) < 1e-4f && before && before->position.x == 0.0f &&
                falling && falling->position.x == 1.0f && after && after->position.x == 9.0f &&
                !ghost_pose(std::span<const GhostSample>{}, 0.0).has_value(),
            "playback interpolates, holds before a cut, and clamps to the first and last sample");

    GhostRecorder long_run;
    long_run.reserve(0);
    long_run.record(kGhostMaxSeconds, glm::vec3{0.0f}, upright);
    const bool full_at_cap = !long_run.overflowed() && long_run.run().samples.size() == kGhostMaxSamples;
    long_run.record(kGhostMaxSeconds + (1.0 / 240.0), glm::vec3{0.0f}, upright); // no sample due, still past the cap
    c.check(full_at_cap && long_run.overflowed() && long_run.run().samples.size() == kGhostMaxSamples,
            "a run of exactly 10 minutes records whole; one tick past the cap marks it overflowed");
    {
        GhostRecorder ten_minutes;
        ten_minutes.reserve(0);
        double clock = 0.0;
        for (int tick = 0; tick < 240 * 600; ++tick) {
            clock += kDt; // summed as Run::tick() does: a hair past 600 s
            ten_minutes.record(clock, glm::vec3{0.0f}, upright);
        }
        ten_minutes.finish(clock, 0);
        c.check(!ten_minutes.overflowed() &&
                    parse_ghost(serialize_ghost(ten_minutes.run(), "level1", 3), "level1", 3).has_value(),
                "a 10-minute run on the summed clock records whole and its file loads");
    }
    long_run.restart(0);
    c.check(!long_run.overflowed() && long_run.run().samples.empty() &&
                long_run.run().samples.capacity() >= kGhostMaxSamples,
            "restart empties the recording and keeps its capacity");

    recorder.finish(31.0 / 30.0, 1);
    const GhostRun& run = recorder.run();
    const std::vector<std::byte> bytes = serialize_ghost(run, "level1", 3);
    const auto parsed = parse_ghost(bytes, "level1", 3);
    bool same = parsed.has_value() && parsed->seconds == run.seconds && parsed->falls == run.falls &&
                parsed->checkpoint_seconds == run.checkpoint_seconds && parsed->samples.size() == run.samples.size();
    for (std::size_t i = 0; same && i < run.samples.size(); ++i) {
        same = parsed->samples[i].position == run.samples[i].position && parsed->samples[i].cut == run.samples[i].cut &&
               std::abs(glm::dot(parsed->samples[i].rotation, run.samples[i].rotation) - 1.0f) < 1e-6f;
    }
    c.check(same, "a ghost round-trips through its file format");

    const auto with_byte = [&](std::size_t index, std::byte value) {
        std::vector<std::byte> copy = bytes;
        if (index < copy.size()) {
            copy[index] = value;
        }
        return copy;
    };
    const std::vector<std::byte> bad_magic = with_byte(0, std::byte{'X'});
    const std::vector<std::byte> bad_version = with_byte(4, std::byte{9});
    const std::span<const std::byte> short_file = std::span{bytes}.first(bytes.size() - 1);
    std::vector<std::byte> long_file = bytes;
    long_file.push_back(std::byte{0});
    GhostRun broken = run;
    broken.samples[3].position.y = std::numeric_limits<float>::quiet_NaN();
    c.check(!parse_ghost(bad_magic, "level1", 3) && !parse_ghost(bad_version, "level1", 3) &&
                !parse_ghost(bytes, "level2", 3) && !parse_ghost(bytes, "level1", 4) &&
                !parse_ghost(short_file, "level1", 3) && !parse_ghost(long_file, "level1", 3) &&
                !parse_ghost(serialize_ghost(broken, "level1", 3), "level1", 3) &&
                !parse_ghost(std::span<const std::byte>{}, "level1", 3),
            "a ghost file with the wrong magic, version, course or revision, cut short, too long or not a pose is "
            "rejected");

    namespace fs = std::filesystem;
    std::error_code ignored;
    const fs::path root = fs::temp_directory_path() /
                          std::format("taw-ghost-test-{}", std::chrono::steady_clock::now().time_since_epoch().count());
    const fs::path file = root / "ghosts" / "level1.ghost";
    const auto missing = load_ghost_file(file, "level1", 3);
    GhostRun slower = run; // the caller saves only the saved best's run, so the file takes whatever it is given
    slower.seconds = run.seconds + 1.0;
    GhostRun faster = run;
    faster.falls = 0;
    const auto first = save_ghost_file(file, run, "level1", 3);
    const auto again = save_ghost_file(file, slower, "level1", 3);
    const auto replaced = load_ghost_file(file, "level1", 3);
    const auto other_revision = save_ghost_file(file, slower, "level1", 4);
    c.check(missing && !missing->has_value() && first && *first && again && *again && replaced &&
                replaced->has_value() && (*replaced)->seconds == slower.seconds && other_revision && *other_revision,
            "saving a ghost writes the run given (of any earlier revision too); no file loads as none");
    const fs::path unreadable_ghost = root / "ghosts" / "level2.ghost";
    c.check(fs::create_directories(unreadable_ghost, ignored) &&
                !save_ghost_file(unreadable_ghost, run, "level2", 3).has_value() && fs::is_directory(unreadable_ghost),
            "a ghost file that can't be read isn't saved over (it might be a newer build's)");
    const auto older_build = save_ghost_file(file, faster, "level1", 3); // the file is revision 4's now
    const auto still_newer = load_ghost_file(file, "level1", 4);
    c.check(older_build && !*older_build && still_newer && still_newer->has_value(),
            "an older revision's ghost never replaces one recorded on a later revision");
    // The save merge keeps a newer build's best that this session never loaded.
    const fs::path progress_file = root / "progress.toml";
    {
        std::ofstream{progress_file} << std::format("[{}]\nfinished = true\nbest_seconds = 30.0\nbest_falls = 1\n"
                                                    "best_revision = {}\n",
                                                    kCourses[0].id, 4);
    }
    CourseRevisions revs{};
    revs.fill(3u);
    const bool merged_saved = save_progress_file(progress_file, Progress{revs}).has_value();
    const auto merged = load_progress_file(progress_file, revs);
    c.check(merged_saved && merged && merged->course(0).newer.has_value() &&
                merged->course(0).newer.value_or(NewerBest{}).seconds == 30.0 && merged->course(0).finished,
            "saving progress keeps a newer build's best from the file");
    fs::remove_all(root, ignored);

    Settings settings;
    c.check(settings.ghost && settings.rumble, "the ghost and rumble are on by default");
    settings.ghost = false;
    const auto reread = parse_settings(serialize_settings(settings));
    c.check(reread && !reread->ghost && !parse_settings("ghost = 1\n") && parse_settings("")->ghost &&
                parse_progress("ghost = false\n", revs).has_value(),
            "the ghost setting round-trips through settings.toml and must be a boolean (progress ignores it)");
    const auto rumble_off = parse_settings(serialize_settings({.rumble = false}));
    c.check(rumble_off && !rumble_off->rumble && rumble_off->ghost && !parse_settings("rumble = \"no\"\n") &&
                parse_settings("ghost = false\n")->rumble,
            "so does the rumble setting; a file from before it leaves rumble on");
    const auto still = parse_settings(serialize_settings({.animations = false}));
    c.check(still && !still->animations && still->rumble && parse_settings("rumble = true\n")->animations,
            "so does the animations setting, on by default");
    bool marbles_kept = true;
    for (std::size_t i = 0; i < kNamedMarbles.size(); ++i) {
        const auto picked = parse_settings(serialize_settings({.marble = i}));
        marbles_kept = marbles_kept && picked && picked->marble == i;
    }
    const auto unknown_marble = parse_settings("marble = \"Not one\"\nghost = false\n");
    c.check(marbles_kept && unknown_marble && unknown_marble->marble == 0 && !unknown_marble->ghost &&
                !parse_settings("marble = 3\n") && parse_settings("")->marble == 0,
            "the marble picked is kept by its name; an unknown name is the first marble");

    const std::size_t courses = kCourses.size();
    CourseRevisions menu_revisions{};
    menu_revisions.fill(1u);
    Progress all{menu_revisions};
    for (std::size_t i = 0; i < courses; ++i) {
        (void)all.record_finish(i, 10.0, 0);
    }
    // Every entry of the screen shown, once round from its first.
    const auto kinds = [&](Menu& menu) {
        std::vector<Menu::Kind> found;
        do {
            found.push_back(menu.activate(courses, all).kind);
            menu.move(1, courses);
        } while (menu.selected() != 0 && found.size() < 100);
        return found;
    };
    using Kind = Menu::Kind;
    using Screen = Menu::Screen;
    Menu menu;
    menu.open_menu();
    const bool main_list = kinds(menu) == std::vector{Kind::Resume, Kind::Restart, Kind::Courses, Kind::Marbles,
                                                      Kind::Settings, Kind::Quit};
    menu.enter(Screen::Settings);
    const bool settings_list = kinds(menu) == std::vector{Kind::Ghost, Kind::Rumble, Kind::Animations};
    menu.enter_courses(0);
    const bool courses_list = kinds(menu) == std::vector<Kind>(courses, Kind::Course);
    menu.enter(Screen::Random);
    menu.select(0);
    std::vector<Kind> random_kinds(kMaxCourseDifficulty, Kind::Random);
    const bool random_list = kinds(menu) == random_kinds; // nothing to save: skipped
    menu.generated().save = MenuGenerated::Save::Possible;
    random_kinds.push_back(Kind::Save);
    const bool with_save = kinds(menu) == random_kinds;
    c.check(main_list && settings_list && courses_list && random_list && with_save,
            "each of the menu's screens lists its entries, saving only while there is something to save");

    // The tabs, and which of them opens: the one that lists the course being played.
    menu.enter_courses(2);
    const bool shipped_tab = menu.screen() == Screen::Courses && menu.selected() == 2;
    menu.change_tab(1);
    const bool second = menu.screen() == Screen::Random;
    menu.change_tab(1);
    const bool third = menu.screen() == Screen::Saved;
    menu.change_tab(1);
    const bool round = menu.screen() == Screen::Courses && menu.selected() == 2;
    menu.change_tab(-1);
    const bool backwards = menu.screen() == Screen::Saved;
    menu.enter(Screen::Settings);
    menu.change_tab(1);
    const bool no_tabs = menu.screen() == Screen::Settings;
    menu.generated().difficulty = 4;
    menu.enter_courses(std::nullopt);
    const bool random_tab = menu.screen() == Screen::Random && menu.activate(courses, all).index == 3;
    menu.generated().saved = {{.name = "a"}, {.name = "b"}};
    menu.generated().playing = 1;
    menu.enter_courses(std::nullopt);
    const bool saved_tab = menu.screen() == Screen::Saved && menu.selected() == 1;
    c.check(shipped_tab && second && third && round && backwards && no_tabs && random_tab && saved_tab,
            "the courses' three tabs go round, and open on the course being played");

    // A locked course can be looked at, not played.
    const Progress fresh{menu_revisions};
    menu.enter_courses(0);
    menu.move(1, courses);
    c.check(menu.selected() == 1 && menu.activate(courses, fresh).kind == Kind::None &&
                menu.activate(courses, all).kind == Kind::Course,
            "a locked course can be selected but does nothing");

    // The marbles' grid, four across: down and up change row, left and right go through all, a locked one can't be picked.
    menu.enter(Screen::Marbles);
    menu.select(1);
    menu.move(1, courses);
    const bool below = menu.selected() == 5;
    menu.move(1, courses);
    const bool wrapped = menu.selected() == 1;
    menu.move(-1, courses);
    const bool above = menu.selected() == 5;
    menu.select(7);
    menu.move_sideways(1);
    const bool first_again = menu.selected() == 0;
    menu.move_sideways(-1);
    const bool all_free = std::ranges::all_of(menu.marbles(), &MenuMarble::unlocked);
    const bool picks = menu.activate(courses, all).kind == Kind::Marble && menu.activate(courses, all).index == 7;
    menu.marbles()[7].unlocked = false;
    c.check(below && wrapped && above && first_again && all_free && picks && menu.activate(courses, all).kind == Kind::None,
            "the marbles' grid moves by row and by marble, all of them free, and a locked one couldn't be picked");
    menu.marbles()[7].unlocked = true;

    // Deleting asks; moving on, going back and changing tabs all mean no.
    menu.ask_delete();
    const bool not_shipped = !menu.asking();
    menu.enter(Screen::Saved);
    menu.select(0);
    const bool plays = menu.activate(courses, all).kind == Kind::Saved;
    menu.ask_delete();
    const bool asked = menu.asking() && menu.activate(courses, all).kind == Kind::Delete;
    menu.back();
    const bool kept = !menu.asking() && menu.open() && menu.screen() == Screen::Saved;
    menu.ask_delete();
    menu.move(1, courses);
    const bool moved_on = !menu.asking() && menu.activate(courses, all).kind == Kind::Saved;
    menu.ask_delete();
    menu.change_tab(1);
    const bool changed = !menu.asking();
    menu.generated().saved.clear();
    menu.enter(Screen::Saved);
    menu.ask_delete();
    menu.move(1, courses);
    c.check(not_shipped && plays && asked && kept && moved_on && changed && !menu.asking() &&
                menu.activate(courses, all).kind == Kind::None,
            "deleting a saved course asks first, and anything but yes keeps it");

    // Back: from a screen to the main one, on the entry that led there; from the main one, out.
    menu.open_menu();
    menu.move(1, courses);
    menu.move(1, courses);
    menu.enter_courses(3);
    const bool on_current = menu.activate(courses, all).index == 3;
    menu.set_error("an error");
    menu.back();
    const bool back_to_main = menu.open() && menu.screen() == Menu::Screen::Main && menu.error().empty() &&
                              menu.activate(courses, all).kind == Kind::Courses;
    menu.back();
    const bool closed = !menu.open();
    menu.set_error("an error");
    menu.open_keep_error(Screen::Courses);
    const bool shows_error = menu.open() && menu.screen() == Menu::Screen::Courses && !menu.error().empty();
    menu.open_menu();
    c.check(on_current && back_to_main && closed && shows_error && menu.selected() == 0 && menu.error().empty(),
            "the menu goes back a screen at a time, then closes; a failed load opens it on the courses");
}

} // namespace

bool run_game_self_test(const kiln::GpuContext& gpu)
{
    Checker checker;
    test_run(checker);
    test_hud_format(checker);
    test_progress(checker);
    test_ghost(checker);
    test_checkpoints(checker);
    test_probe_anchor(checker);
    test_camera_turn(checker);
    test_rolling_sound(checker);
    test_impact_sound(checker);
    test_level_parsing(checker);
    test_benchmark(checker);
    test_benchmark_capture(checker);
    test_shots(checker);
    test_level_writing(checker);
    test_course_generator(checker);
    test_level_building(checker);
    test_rails_and_banks(checker);
    test_level_physics(checker);
    test_movers(checker);
    test_spinners(checker);
    test_pegs(checker);
    test_marble_looks(checker);
    test_glass(gpu, checker);
    if (checker.failures() == 0) {
        kiln::log::info("Taw self test: all checks passed");
        return true;
    }
    kiln::log::error("Taw self test: {} check(s) failed", checker.failures());
    return false;
}

// The game played on a (virtual) controller (PLAN 14.3): each step pumps the events and runs one tick, as the loop does.
void check_controller(kiln::testing::Checker& c, TawGame& game, kiln::Window& window, kiln::LoopControl& control)
{
    using kiln::PadButton;
    auto gamepad = kiln::Gamepad::create();
    if (c.expect(gamepad, "controller support starts") == nullptr || !game.change_course(0, control)) {
        c.check(false, "the controller test starts on course 1");
        return;
    }
    kiln::Gamepad& pad = **gamepad;
    kiln::Keyboard keyboard;
    std::uint64_t tick = 5000;
    // On a desktop the test's window may have lost the focus, and the controller is let go without it.
    kiln::pump_events(window, keyboard, &pad);
    kiln::testing::push_focus(window, true);
    const auto step = [&] {
        kiln::pump_events(window, keyboard, &pad);
        game.tick(kiln::TickContext{
            .keyboard = keyboard, .dt = 1.0 / 240.0, .tick = tick++, .control = control, .gamepad = &pad});
    };
    std::optional<kiln::testing::VirtualGamepad> ps5{std::in_place, kiln::testing::VirtualGamepad::Kind::PlayStation5};
    if (!ps5->connected()) {
        c.check(false, "a virtual controller connects");
        return;
    }
    step();
    const auto press = [&](PadButton button) {
        bool sent = ps5->set_button(button, true);
        step();
        sent = ps5->set_button(button, false) && sent;
        step();
        return sent;
    };
    const auto tilt = [&](const glm::vec2& stick, int ticks) {
        const bool sent = ps5->set_stick(stick);
        for (int i = 0; i < ticks; ++i) {
            step();
        }
        return sent;
    };

    // How far the marble is pushed from the start in half a second, by whatever `hold` keeps down.
    const auto speed_after = [&](const auto& hold, const auto& let_go) {
        game.restart_run();
        hold();
        for (int i = 0; i < 120; ++i) {
            step();
        }
        const glm::vec3 velocity = game.physics().linear_velocity(game.marble_body_);
        let_go();
        step();
        return velocity;
    };
    const auto set_key = [&](kiln::Key key, bool down) { keyboard.set_key(static_cast<std::uint16_t>(key), down); };
    const auto w_key = [&](bool down) { set_key(kiln::Key::W, down); };
    const glm::vec3 by_key = speed_after([&] { w_key(true); }, [&] { w_key(false); });
    bool sent = true;
    const auto stick_up = [&](float y) { sent = ps5->set_stick({0.0f, y}) && sent; };
    const glm::vec3 by_stick = speed_after([&] { stick_up(1.0f); }, [&] { stick_up(0.0f); });
    const glm::vec3 by_half = speed_after([&] { stick_up(0.55f); }, [&] { stick_up(0.0f); });
    const glm::vec3 by_both = speed_after([&] { w_key(true); stick_up(1.0f); }, [&] { w_key(false); stick_up(0.0f); });
    const float full = glm::length(by_key);
    c.check(sent && full > 0.1f && glm::distance(by_key, by_stick) < 0.01f * full &&
                glm::distance(by_key, by_both) < 0.01f * full && glm::length(by_half) > 0.3f * full &&
                glm::length(by_half) < 0.7f * full,
            "a full stick pushes as a key does, half a stick about half, and both together no harder");

    // D pushes as hard as W, to the right. The arrows don't push. In the fly camera WASD moves and only the arrows turn.
    const glm::vec3 by_d = speed_after([&] { set_key(kiln::Key::D, true); }, [&] { set_key(kiln::Key::D, false); });
    const float yaw = game.follow_camera_.settings().yaw;
    const glm::vec2 right = camera_relative({1.0f, 0.0f}, yaw) * glm::length(glm::vec2{by_key.x, by_key.z});
    const glm::vec3 by_up = speed_after([&] { set_key(kiln::Key::Up, true); }, [&] { set_key(kiln::Key::Up, false); });
    c.check(glm::distance(glm::vec2{by_d.x, by_d.z}, right) < 0.02f * full && glm::length(by_up) < 0.01f * full &&
                game.run_.state() == RunState::Ready,
            "D pushes to the right as hard as W ahead, and the up arrow not at all");
    game.restart_run();
    game.flying_ = true;
    const auto fly_with = [&](kiln::Key key) {
        set_key(key, true);
        for (int i = 0; i < 60; ++i) {
            step();
        }
        set_key(key, false);
        step();
        return game.fly_camera_;
    };
    const kiln::FlyCamera parked = game.fly_camera_;
    const kiln::FlyCamera moved = fly_with(kiln::Key::W);
    const kiln::FlyCamera looked = fly_with(kiln::Key::Up);
    game.flying_ = false;
    c.check(glm::distance(moved.position(), parked.position()) > 0.1f && moved.yaw() == parked.yaw() &&
                moved.pitch() == parked.pitch() && looked.pitch() > moved.pitch() + 0.05f &&
                game.run_.state() == RunState::Ready,
            "in the fly camera W moves without turning, the up arrow looks up, and neither rolls the marble");

    // The right stick and the side arrows turn the camera while held, and Q and E don't. The push then goes where the
    // camera looks. A fall keeps the heading, a click swings back to the course's, and a restart is there at once.
    game.restart_run();
    const float heading = game.follow_camera_.settings().yaw;
    const auto turned = [&] { return game.follow_camera_.settings().yaw - heading; };
    const auto steps = [&](int ticks) {
        for (int i = 0; i < ticks; ++i) {
            step();
        }
    };
    sent = ps5->set_right_stick({1.0f, 0.0f});
    steps(120);
    sent = ps5->set_right_stick({0.0f, 0.0f}) && sent;
    steps(120);
    const float by_right_stick = turned();
    const bool clock_waits = game.run_.state() == RunState::Ready;
    sent = tilt({0.0f, 1.0f}, 60) && sent;
    const glm::vec3 rolled = game.physics().linear_velocity(game.marble_body_);
    sent = tilt({0.0f, 0.0f}, 1) && sent;
    const glm::vec2 ahead = camera_relative({0.0f, 1.0f}, game.follow_camera_.settings().yaw);
    const float along = glm::dot(glm::normalize(glm::vec2{rolled.x, rolled.z}), ahead);
    game.respawn(game.respawn_position());
    step();
    const bool kept = std::abs(turned() - by_right_stick) < 0.01f; // it may still be easing out
    sent = press(PadButton::RightStick) && sent;
    steps(360);
    const bool back = std::abs(turned()) < 0.01f;
    const auto turned_by = [&](kiln::Key key) {
        game.restart_run();
        set_key(key, true);
        steps(120);
        set_key(key, false);
        steps(120);
        return turned();
    };
    const float by_right_arrow = turned_by(kiln::Key::Right);
    const float by_left_arrow = turned_by(kiln::Key::Left);
    const bool by_q_or_e = turned_by(kiln::Key::Q) != 0.0f || turned_by(kiln::Key::E) != 0.0f;
    game.restart_run();
    c.check(sent && std::abs(by_right_stick + (0.5f * kCameraTurnSpeed)) < 0.05f &&
                std::abs(by_right_arrow - by_right_stick) < 0.02f && std::abs(by_left_arrow + by_right_stick) < 0.02f &&
                !by_q_or_e && clock_waits && along > 0.99f && kept && back && turned() == 0.0f,
            std::format("the right stick and the side arrows turn the camera ({:.2f}, {:.2f} and {:.2f} rad) and the push "
                        "with it; a fall keeps the heading, a click and a restart don't",
                        by_right_stick, by_right_arrow, by_left_arrow));

    // The right stick and the up and down arrows tilt it, and so does the mouse, which turns it too; not under the menu.
    const auto tilted_by = [&](const auto& hold, const auto& let_go) {
        game.restart_run();
        hold();
        steps(60);
        let_go();
        steps(60);
        return game.follow_camera_.settings().tilt;
    };
    sent = true;
    const float stick_tilt = tilted_by([&] { sent = ps5->set_right_stick({0.0f, 1.0f}) && sent; },
                                       [&] { sent = ps5->set_right_stick({0.0f, 0.0f}) && sent; });
    const float up_tilt = tilted_by([&] { set_key(kiln::Key::Up, true); }, [&] { set_key(kiln::Key::Up, false); });
    const float down_tilt = tilted_by([&] { set_key(kiln::Key::Down, true); }, [&] { set_key(kiln::Key::Down, false); });
    const auto by_mouse = [&] {
        game.restart_run();
        sent = kiln::testing::push_mouse_motion(window, 100.0f, -40.0f) && sent;
        step();
        return glm::vec2{turned(), game.follow_camera_.settings().tilt};
    };
    const glm::vec2 mouse_off = by_mouse();
    game.options_.mouse_camera = true;
    const glm::vec2 mouse_on = by_mouse();
    game.menu_.open_menu();
    const glm::vec2 under_menu = by_mouse();
    const bool pointer_free = !window.pointer_captured();
    game.menu_.close();
    game.options_.mouse_camera = false;
    step();
    game.restart_run();
    c.check(sent && stick_tilt > 0.1f && std::abs(up_tilt - stick_tilt) < 0.02f && std::abs(down_tilt + up_tilt) < 0.02f,
            std::format("the right stick and the up and down arrows tilt the camera ({:.2f}, {:.2f} and {:.2f} rad)",
                        stick_tilt, up_tilt, down_tilt));
    c.check(sent && mouse_off == glm::vec2{0.0f} &&
                glm::distance(mouse_on, glm::vec2{-100.0f, 40.0f} * kMouseTurn) < 1e-4f &&
                under_menu == glm::vec2{0.0f} && pointer_free && !window.pointer_captured(),
            "the mouse turns and tilts the camera in play, and is let go under the menu");

    // The jump (a trial): off by default; on, it lifts the marble by its height from the ground, and not again in the air.
    const auto highest = [&](float height, bool twice) {
        game.marble_tuning_.jump_height = height;
        game.restart_run();
        steps(60);
        const float from = game.physics().position(game.marble_body_).y;
        sent = press(PadButton::South) && sent;
        float most = 0.0f;
        for (int i = 0; i < 100; ++i) {
            if (twice && i == 40) {
                sent = press(PadButton::South) && sent;
            }
            step();
            most = std::max(most, game.physics().position(game.marble_body_).y - from);
        }
        return most;
    };
    sent = true;
    const bool off_by_default = game.marble_tuning_.jump_height == 0.0f;
    const float no_jump = highest(0.0f, false);
    const bool untouched = game.run_.state() == RunState::Ready && !game.run_tuned_;
    // Pressed while off, or in the air before flying: forgotten, not kept for later.
    sent = press(PadButton::South) && sent;
    game.marble_tuning_.jump_height = kTrialJumpHeight;
    step();
    const bool forgotten = game.run_.state() == RunState::Ready;
    game.restart_run();
    game.respawn(game.spawn_position_ + glm::vec3{0.0f, 0.3f, 0.0f});
    sent = press(PadButton::South) && sent;
    const bool waiting = game.jump_wanted_ > 0.0f;
    game.flying_ = true;
    step();
    const bool dropped = waiting && game.jump_wanted_ == 0.0f;
    game.flying_ = false;
    const float once = highest(kTrialJumpHeight, false);
    const bool marked = game.run_.state() == RunState::Running && game.run_tuned_;
    const float again = highest(kTrialJumpHeight, true);
    // Pressed just before it lands: it jumps again on touching down.
    game.restart_run();
    game.respawn(game.spawn_position_ + glm::vec3{0.0f, 0.3f, 0.0f}); // 0.25 s of falling
    steps(48);
    sent = press(PadButton::South) && sent;
    steps(24);
    const float buffered = game.physics().linear_velocity(game.marble_body_).y;
    game.marble_tuning_ = MarbleTuning{};
    game.restart_run();
    c.check(sent && off_by_default && no_jump < 0.01f && untouched && forgotten && dropped && std::abs(once - kTrialJumpHeight) < 0.03f && marked &&
                std::abs(again - once) < 0.01f && buffered > 1.5f,
            std::format("the jump lifts the marble {:.2f} m, no more when pressed in the air ({:.2f} m), and again if "
                        "pressed just before landing ({:.2f} m/s); off, nothing ({:.2f} m)",
                        once, again, buffered, no_jump));

    // The first push started the clock and the hints; restart, then the menu.
    sent = tilt({0.0f, 1.0f}, 5);
    const bool started = game.run_.state() == RunState::Running && game.input_hints_.next == "Cross" &&
                         game.input_hints_.menu == "Options";
    sent = tilt({0.0f, 0.0f}, 1) && press(PadButton::North) && sent;
    const bool restarted = game.run_.state() == RunState::Ready;
    c.check(sent && started && restarted, "the stick starts the run, and the top button restarts it");

    sent = press(PadButton::Start);
    const bool opened = game.menu_.open();
    while (game.menu_.selected() != 0) {
        game.menu_.move(-1, kCourses.size());
    }
    sent = tilt({0.0f, -1.0f}, 60) && sent;
    const bool moved_once = game.menu_.selected() == 1;
    sent = tilt({0.0f, 0.0f}, 1) && tilt({0.0f, 1.0f}, 60) && tilt({0.0f, 0.0f}, 1) && sent;
    const bool moved_back = game.menu_.selected() == 0;
    sent = press(PadButton::DpadDown) && sent;
    const bool dpad_down = game.menu_.selected() == 1;
    sent = press(PadButton::DpadUp) && sent;
    const bool dpad = dpad_down && game.menu_.selected() == 0;
    // Into the courses and back a screen at a time; Start closes from anywhere.
    for (int i = 0; i < 2; ++i) {
        sent = press(PadButton::DpadDown) && sent;
    }
    sent = press(PadButton::South) && sent;
    const bool in_courses = game.menu_.open() && game.menu_.screen() == Menu::Screen::Courses && game.course_index_ == game.menu_.selected();
    sent = press(PadButton::East) && sent;
    const bool in_main = game.menu_.open() && game.menu_.screen() == Menu::Screen::Main;
    sent = press(PadButton::South) && press(PadButton::Start) && sent;
    const bool start_closes = !game.menu_.open();
    // Esc: open, into the courses, back, out.
    const auto escape = [&] {
        keyboard.set_key(static_cast<std::uint16_t>(kiln::Key::Escape), true);
        game.tick(kiln::TickContext{
            .keyboard = keyboard, .dt = 1.0 / 240.0, .tick = tick++, .control = control, .gamepad = &pad});
        keyboard.release_all();
        step();
    };
    escape();
    const bool escape_opens = game.menu_.open();
    game.menu_.enter_courses(game.course_index_);
    escape();
    const bool escape_backs = game.menu_.open() && game.menu_.screen() == Menu::Screen::Main;
    escape();
    c.check(sent && in_courses && in_main && start_closes && escape_opens && escape_backs && !game.menu_.open(),
            "the right button and Esc go back one screen, then out of the menu; Start closes it from any screen");
    sent = press(PadButton::Start) && press(PadButton::East) && sent;
    const bool backed = !game.menu_.open();
    sent = press(PadButton::Start) && press(PadButton::South) && sent; // Resume
    c.check(sent && opened && moved_once && moved_back && dpad && backed && !game.menu_.open() &&
                game.run_.state() == RunState::Ready,
            "in the menu a tilt moves one entry; the right button goes back and the bottom one selects");

    // A landing is felt on the controller in use; the menu quiets it, and one lying unused stays quiet.
    const auto drop = [&](float height) {
        game.restart_run();
        game.respawn(game.spawn_position_ + glm::vec3{0.0f, height, 0.0f});
        float strongest = 0.0f;
        for (int i = 0; i < 240 && strongest == 0.0f; ++i) {
            step();
            strongest = std::max(strongest, ps5->rumble_low());
        }
        return strongest;
    };
    const float small = drop(0.12f); // too gentle to be heard
    (void)tilt({0.0f, 0.0f}, 60);
    float rolling = 0.0f; // rolling along the flat start is never felt
    game.restart_run();
    sent = ps5->set_stick({0.0f, 1.0f});
    for (int i = 0; i < 240; ++i) {
        step();
        rolling = std::max({rolling, ps5->rumble_low(), ps5->rumble_high()});
    }
    const float speed = glm::length(game.physics().linear_velocity(game.marble_body_));
    sent = tilt({0.0f, 0.0f}, 1) && sent;
    const float felt = drop(1.5f);
    sent = press(PadButton::Start) && sent;
    const bool quiet_menu = game.menu_.open() && ps5->rumble_low() == 0.0f && ps5->rumble_high() == 0.0f;
    sent = press(PadButton::East) && sent;
    game.pad_used_last_ = false; // as after a key press
    const float unused = drop(1.5f);
    c.check(sent && small >= 0.9f * kRumbleSoftestHit && small < felt && rolling == 0.0f && speed > 1.0f,
            std::format("a small landing is felt ({:.2f}), a big one more ({:.2f}), and rolling at {:.1f} m/s not at all ({:.2f})",
                        small, felt, speed, rolling));
    c.check(sent && felt >= kRumbleSoftestHit && quiet_menu && unused == 0.0f,
            "a landing rumbles the controller in use; the menu stops it, and playing on the keyboard keeps it still");

    // The menu's Rumble entry: off, a landing isn't felt; on again, a thump shows it at once.
    sent = press(PadButton::Start);
    game.menu_.enter(Menu::Screen::Settings);
    while (game.menu_.activate(kCourses.size(), game.progress_).kind != Menu::Kind::Rumble) {
        game.menu_.move(1, kCourses.size());
    }
    sent = press(PadButton::South) && sent;
    const auto saved_off = load_settings_file(game.settings_path_.value_or(std::filesystem::path{}));
    const bool off = !game.settings_.rumble && saved_off && !saved_off->rumble && ps5->rumble_low() == 0.0f;
    sent = press(PadButton::Start) && sent;
    const float off_felt = drop(1.5f);
    sent = press(PadButton::Start) && sent;
    const bool silent = ps5->rumble_low() == 0.0f;
    game.menu_.enter(Menu::Screen::Settings); // still on Rumble
    sent = press(PadButton::South) && sent;
    const bool sample = game.settings_.rumble && game.menu_.open() && ps5->rumble_low() > 0.5f;
    sent = press(PadButton::Start) && sent;
    c.check(sent && off && off_felt == 0.0f && silent && sample,
            "the menu turns rumble off and on, saved; turning it on gives a thump");
    // The Marbles screen, from Main: it opens on the marble in play, and the bottom button picks the one moved to.
    sent = press(PadButton::Start);
    while (game.menu_.activate(kCourses.size(), game.progress_).kind != Menu::Kind::Marbles) {
        game.menu_.move(1, kCourses.size());
    }
    sent = press(PadButton::South) && sent;
    const bool on_current = game.menu_.screen() == Menu::Screen::Marbles && game.menu_.selected() == game.settings_.marble;
    game.menu_.select(4);
    sent = press(PadButton::South) && sent;
    const bool stays = game.menu_.open() && game.menu_.screen() == Menu::Screen::Marbles;
    sent = press(PadButton::Start) && sent;
    const auto saved_marble = load_settings_file(game.settings_path_.value_or(std::filesystem::path{}));
    c.check(sent && on_current && stays && saved_marble && saved_marble->marble == 4 && game.marble_seed_ == kNamedMarbleFirst + 4U &&
                game.marble_tint_ == kNamedMarbles[4].tint,
            "a marble picked in the menu is in play at once, and saved");

    // Finished: the bottom button goes on to the next course (open since course 1's saved finish).
    game.restart_run();
    game.run_.pushed();
    (void)game.run_.finish();
    const bool next_open = game.next_course_open();
    sent = press(PadButton::South);
    c.check(sent && next_open && game.course_index_ == std::size_t{1} && game.run_.state() == RunState::Ready,
            "after the finish, the bottom button loads the next course");

    // Unplugged while the keyboard is in use: play goes on. While it is itself in use: the menu pauses the run.
    sent = tilt({0.0f, 1.0f}, 2) && tilt({0.0f, 0.0f}, 1);
    keyboard.set_key(static_cast<std::uint16_t>(kiln::Key::LeftShift), true); // a key with nothing to do here; begin_tick() clears the press: tick directly
    game.tick(kiln::TickContext{
        .keyboard = keyboard, .dt = 1.0 / 240.0, .tick = tick++, .control = control, .gamepad = &pad});
    keyboard.release_all();
    const bool keys_named = game.input_hints_.next == "Enter" && game.run_.state() == RunState::Running;
    ps5.reset();
    step();
    const bool plays_on = !game.menu_.open();
    ps5.emplace(kiln::testing::VirtualGamepad::Kind::PlayStation5);
    step();
    sent = ps5->connected() && tilt({0.0f, 1.0f}, 2) && sent;
    const bool pad_named = game.input_hints_.next == "Cross";
    sent = ps5->set_button(PadButton::Start, true) && sent; // in the same tick: it doesn't undo the pause
    ps5.reset();
    step();
    c.check(sent && keys_named && plays_on && pad_named && game.menu_.open() && game.input_hints_.next == "Enter",
            "unplugging the controller in use pauses the run under the menu; one lying unused doesn't");
    game.menu_.close();
}

bool run_ui_self_test(kiln::GpuContext& gpu, kiln::Window& window)
{
    Checker c;
    kiln::log::info("Self test: game UI (HUD overlay, font atlas)");
    auto base = kiln::base_path();
    auto* base_ptr = c.expect(base, "base path available");
    if (base_ptr == nullptr) {
        return false;
    }
    auto font = kiln::read_file(*base_ptr / "fonts" / kHudFontFile, std::size_t{1} << 24);
    auto* font_ptr = c.expect(font, "shipped HUD font loaded");
    auto heading_font = kiln::read_file(*base_ptr / "fonts" / kHudHeadingFontFile, std::size_t{1} << 24);
    auto* heading_font_ptr = c.expect(heading_font, "shipped heading font loaded");
    if (font_ptr == nullptr || heading_font_ptr == nullptr) {
        return false;
    }
    const kiln::UiFonts fonts{.text = *font_ptr, .heading = *heading_font_ptr};
    auto renderer_created = kiln::Renderer::create(
        gpu, window, {.present_mode = kiln::PresentMode::Fifo, .taa_samples = 1});
    std::unique_ptr<kiln::Renderer>* renderer_ptr = c.expect(renderer_created, "renderer created");
    if (renderer_ptr == nullptr) {
        return false;
    }
    kiln::Renderer& renderer = **renderer_ptr;

    // Batch overflow: a 2-quad batch drops the rest of the frame (one warning) instead of writing past its buffer.
    {
        auto small_created = kiln::Ui::create(renderer, fonts, kiln::UiDesc{.max_quads = 2});
        std::unique_ptr<kiln::Ui>* small_ptr = c.expect(small_created, "a small UI batch created");
        if (small_ptr != nullptr) {
            kiln::Ui& small = **small_ptr;
            small.begin_frame({.width = 1280, .height = 720});
            small.panel(0.0f, 0.0f, 10.0f, 10.0f, glm::vec4{1.0f});
            small.panel(0.0f, 10.0f, 10.0f, 10.0f, glm::vec4{1.0f});
            small.panel(0.0f, 20.0f, 10.0f, 10.0f, glm::vec4{1.0f});
            c.check(small.dropped_quads() == 1, "quad batch overflow drops quads past its capacity");
        }
        small_created = std::unexpected(std::string{"destroyed"});
    }

    auto icons = load_icons(*base_ptr / "icons");
    auto* icons_ptr = c.expect(icons, "shipped icons loaded");
    bool medal_icons_ok = !medal_icon(Medal::None) && !medal_disc_icon(Medal::None);
    for (const auto& [medal, metal] : {std::pair{Medal::Bronze, "bronze.png"}, std::pair{Medal::Silver, "silver.png"},
                                       std::pair{Medal::Gold, "gold.png"}, std::pair{Medal::Creator, "creator.png"}}) {
        const auto whole = medal_icon(medal);
        const auto disc = medal_disc_icon(medal);
        medal_icons_ok = medal_icons_ok && whole && disc && kIconFiles.at(*whole) == std::string{"medal_"} + metal &&
                         kIconFiles.at(*disc) == std::string{"disc_"} + metal;
    }
    c.check(medal_icons_ok, "every medal, the creator's too, has its own icon and disc");
    if (icons_ptr == nullptr) {
        return false;
    }
    {
        std::vector<kiln::LoadedImage> mixed(2);
        for (std::uint32_t i = 0; i < 2; ++i) {
            const std::uint32_t side = 4u << i;
            mixed[i] = {.width = side, .height = side, .rgba = std::vector<std::byte>(std::size_t{side} * side * 4)};
        }
        c.check(!kiln::Ui::create(renderer, fonts, {.icons = mixed}).has_value(), "icons of different sizes are refused");
    }
    auto ui_created = kiln::Ui::create(renderer, fonts, {.icons = *icons_ptr});
    std::unique_ptr<kiln::Ui>* ui_ptr = c.expect(ui_created, "UI created (atlas, pipeline, buffers)");
    if (ui_ptr == nullptr) {
        return false;
    }
    kiln::Ui& ui = **ui_ptr;

    // Atlas: built from the shipped font at the target's height, rebuilt on a height change, measured in units.
    const bool built = ui.begin_frame({.width = 1280, .height = 720});
    const float line_720 = ui.line_height();
    const float width_720 = ui.text_width("First steps");
    const bool rebuilt_4k = ui.begin_frame({.width = 3840, .height = 2160});
    const float line_4k = ui.line_height();
    const float width_4k = ui.text_width("First steps");
    const bool back_720 = ui.begin_frame({.width = 1280, .height = 720});
    const bool same_again = ui.begin_frame({.width = 1280, .height = 720});
    c.check(built && rebuilt_4k && back_720 && !same_again && width_720 > 0.0f &&
                std::abs(width_4k - width_720) < 0.02f * width_720 &&
                std::abs(line_4k - line_720) < 0.02f * line_720 && ui.text_width("WW") > ui.text_width("ii") &&
                ui.text_width("") == 0.0f,
            "font atlas built from the shipped font, rebuilt on height change, and text measures in units");

    // Fixed-width digits: a clock keeps its width whatever it reads, in both faces.
    bool digits_even = true;
    for (const auto size : {kiln::Ui::TextSize::Normal, kiln::Ui::TextSize::Medium, kiln::Ui::TextSize::Large}) {
        digits_even = digits_even && ui.text_width("0", size) > 0.0f &&
                      ui.text_width("11.1", size) == ui.text_width("48.0", size);
    }
    c.check(digits_even, "every digit is as wide as the others");

    // The finish card and the course menu with medals and ratings fit the quad batch.
    Run medal_run;
    medal_run.pushed();
    medal_run.tick(9.5);
    medal_run.finish();
    const MedalTimes medal_times{.gold = 9.0, .silver = 10.0, .bronze = 16.5, .creator = 8.458};
    CourseRevisions medal_revisions{};
    medal_revisions.fill(1U);
    Progress medal_progress{medal_revisions};
    std::vector<MenuCourse> medal_courses;
    for (std::size_t i = 0; i < kCourses.size(); ++i) {
        (void)medal_progress.record_finish(i, 8.0 + static_cast<double>(i), 0);
        medal_courses.push_back({.name = "A course name", .difficulty = std::uint8_t{3}, .medals = medal_times});
    }
    // The menu's motion: a screen slides in and the highlight glides, over in a moment; input doesn't wait for either.
    {
        Menu moving_menu;
        const auto draw_after = [&](std::optional<float> dt) {
            (void)ui.begin_frame({.width = 1280, .height = 720});
            moving_menu.draw(ui, {.courses = medal_courses, .progress = medal_progress, .dt = dt, .keys = {}});
            return moving_menu.moving();
        };
        const auto settles = [&] { // within a quarter of a second at 100 fps
            int frames = 0;
            while (draw_after(0.01f) && frames < 100) {
                ++frames;
            }
            return frames > 3 && frames <= 25;
        };
        moving_menu.open_menu();
        const bool opens = settles();
        moving_menu.move(1, kCourses.size());
        const bool glides = settles();
        moving_menu.point(0.0f, 0.0f);
        moving_menu.move(1, kCourses.size());
        c.check(!draw_after(0.01f), "with the mouse in use the highlight is there at once");
        moving_menu.forget_pointer();
        moving_menu.enter(Menu::Screen::Courses);
        const bool goes = settles();
        moving_menu.change_tab(1);
        const bool tab_moves = draw_after(0.01f);
        // The arrow back is where it ends up, though the screen has only begun to move.
        bool pressed = false;
        for (int y = 0; y < 720 && !pressed; y += 8) {
            for (int x = 0; x < 190 && !pressed; x += 8) {
                (void)moving_menu.click_at(static_cast<float>(x), static_cast<float>(y));
                pressed = moving_menu.screen() == Menu::Screen::Main;
            }
        }
        const bool still_menu = !draw_after(std::nullopt);
        moving_menu.move(1, kCourses.size());
        c.check(opens && glides && goes && tab_moves && pressed, "the menu's screens slide in and its highlight glides, "
                                                                 "and a click needn't wait for them");
        c.check(still_menu && !draw_after(std::nullopt), "without animations the menu is always where it ends up");
        (void)ui.begin_frame({.width = 1280, .height = 720});
    }
    draw_hud(ui, "First steps", medal_run, {.previous_best = 9.4, .medals = medal_times});
    const bool card_drawn = !ui.empty() && ui.dropped_quads() == 0;
    (void)ui.begin_frame({.width = 1280, .height = 720});
    Menu mouse_menu;
    const auto draw_menu = [&] {
        (void)ui.begin_frame({.width = 1280, .height = 720});
        mouse_menu.draw(ui, {.courses = medal_courses, .current = 0, .progress = medal_progress, .keys = {}});
        return !ui.empty() && ui.dropped_quads() == 0;
    };
    mouse_menu.enter_courses(0);
    const bool undrawn = mouse_menu.select_at(200.0f, 200.0f, kCourses.size());
    c.check(card_drawn && draw_menu(), "the finish card and the course menu draw medals and ratings within the quad batch");

    // The mouse in the menu (PLAN 11.3), down a column a pixel at a time: every entry once, in order; none beside it,
    // before the first draw, or on another screen until that is drawn.
    const auto entries_down = [&](float x) {
        std::vector<std::size_t> found;
        for (int y = 0; y < 720; ++y) {
            if (mouse_menu.select_at(x, static_cast<float>(y), kCourses.size()) &&
                (found.empty() || found.back() != mouse_menu.selected())) {
                found.push_back(mouse_menu.selected());
            }
        }
        return found;
    };
    const auto all_entries = [&] {
        std::vector<std::size_t> entries(mouse_menu.entry_count(kCourses.size()));
        std::ranges::iota(entries, std::size_t{0});
        return entries;
    };
    const bool courses_found = entries_down(200.0f) == all_entries();
    const bool beside = entries_down(5.0f).empty() && entries_down(900.0f).empty(); // the window's edge, the picture
    mouse_menu.open_menu();
    const bool too_early = !entries_down(640.0f).empty();
    c.check(!undrawn && courses_found && beside && !too_early && draw_menu() && entries_down(640.0f) == all_entries(),
            "the mouse finds each menu entry where it is drawn, and only on the screen as drawn");

    // Its tabs and buttons: found by clicking every few pixels, as their places follow the font.
    const auto click_until = [&](int top, const auto& done) {
        for (int y = top; y < 720; y += 4) {
            for (int x = 190; x < 1280; x += 4) { // right of the arrow back
                const Menu::Kind kind = mouse_menu.click_at(static_cast<float>(x), static_cast<float>(y));
                if (done(kind)) {
                    return true;
                }
            }
        }
        return false;
    };
    mouse_menu.enter_courses(0);
    (void)draw_menu();
    const bool tab_clicked = click_until(0, [&](Menu::Kind) { return mouse_menu.screen() == Menu::Screen::Random; });
    for (int i = 0; i < 40; ++i) {
        mouse_menu.generated().saved.push_back({.name = "Random 5 · 4294967295", .difficulty = std::uint8_t{5}});
    }
    mouse_menu.enter(Menu::Screen::Saved);
    (void)draw_menu();
    constexpr int kBelowTabs = 140;
    const bool asks = click_until(kBelowTabs, [&](Menu::Kind) { return mouse_menu.asking(); });
    const bool waits = !click_until(kBelowTabs, [&](Menu::Kind kind) { return kind == Menu::Kind::Delete; }); // until drawn again
    (void)draw_menu();
    const bool keeps_early = [&] { // Del, then a click where the button was before it was drawn again
        mouse_menu.back();
        (void)draw_menu();
        mouse_menu.ask_delete();
        return !click_until(kBelowTabs, [&](Menu::Kind kind) { return kind == Menu::Kind::Delete; });
    }();
    (void)draw_menu();
    const bool keeps = click_until(kBelowTabs, [&](Menu::Kind) { return !mouse_menu.asking(); });
    mouse_menu.ask_delete();
    (void)draw_menu();
    const bool still_asking = mouse_menu.asking();
    const bool row_keeps = mouse_menu.select_at(200.0f, 170.0f, kCourses.size()) && !mouse_menu.asking();
    c.check(tab_clicked && asks && waits && keeps_early && keeps && still_asking && row_keeps,
            "clicks change tabs and ask before deleting, and a click on the list keeps the course");

    // The arrow back to the main screen, on every screen under it: the leftmost thing to click.
    bool all_back = true;
    for (const Menu::Screen screen :
         {Menu::Screen::Courses, Menu::Screen::Random, Menu::Screen::Saved, Menu::Screen::Marbles, Menu::Screen::Settings}) {
        mouse_menu.enter(screen);
        (void)draw_menu();
        for (int x = 0; x < 1280 && mouse_menu.screen() == screen; x += 4) {
            for (int y = 0; y < 720 && mouse_menu.screen() == screen; y += 4) {
                (void)mouse_menu.click_at(static_cast<float>(x), static_cast<float>(y));
            }
        }
        all_back = all_back && mouse_menu.screen() == Menu::Screen::Main;
    }
    c.check(all_back, "every screen under the main one has an arrow back to click");

    // A screen that opens under a resting mouse selects the entry there, unless the keys were used since.
    const auto opens_on = [&](bool keys) {
        mouse_menu.enter(Menu::Screen::Courses);
        mouse_menu.select(3);
        (void)draw_menu();
        (void)mouse_menu.select_at(200.0f, 170.0f, kCourses.size());
        const std::size_t under = mouse_menu.selected();
        mouse_menu.select(3);
        mouse_menu.point(200.0f, 170.0f);
        if (keys) {
            mouse_menu.forget_pointer();
        }
        mouse_menu.enter(Menu::Screen::Courses);
        (void)draw_menu();
        return under != 3 && mouse_menu.selected() == (keys ? 3 : under);
    };
    c.check(opens_on(false) && opens_on(true), "a screen opening under the mouse selects what lies there, not after the keys");
    mouse_menu.enter(Menu::Screen::Saved);

    // A long list scrolls: going down it, the selected entry is always among those drawn.
    mouse_menu.select(0);
    bool in_sight = true;
    for (std::size_t entry = 0; entry < mouse_menu.generated().saved.size(); ++entry) {
        mouse_menu.select(entry);
        in_sight = draw_menu() && in_sight;
        in_sight = std::ranges::contains(entries_down(200.0f), entry) && in_sight;
    }
    c.check(in_sight, "a list longer than the screen scrolls with the selection");

    kiln::Keyboard keyboard;
    Run run;
    run.pushed();
    run.tick(12.34);
    run.fell();
    kiln::Ui* active = &ui;
    const auto draw_frame = [&](bool with_hud) -> bool {
        kiln::pump_events(window, keyboard);
        auto frame = renderer.begin_frame();
        if (!frame) {
            return false;
        }
        renderer.set_frame_data(*frame, kiln::FrameData{});
        renderer.begin_scene(*frame, glm::vec4{0.5f, 0.5f, 0.5f, 1.0f});
        renderer.end_scene(*frame);
        std::array<kiln::OverlayDraw, 1> overlays{};
        std::size_t count = 0;
        if (active != nullptr) {
            (void)active->begin_frame(frame->extent);
            if (with_hud) {
                draw_hud(*active, "First steps", run);
            }
            if (!active->empty()) {
                overlays[count++] = active->overlay();
            }
        }
        renderer.end_frame(*frame, std::span{overlays}.first(count));
        return !renderer.failed();
    };
    const auto capture_frame =
        [&](bool with_hud, kiln::CaptureStage stage = kiln::CaptureStage::Final) -> std::optional<kiln::CapturedImage> {
        if (!renderer.request_capture(stage)) {
            return std::nullopt;
        }
        for (int attempt = 0; attempt < 64; ++attempt) {
            if (!draw_frame(with_hud)) {
                if (renderer.failed()) {
                    return std::nullopt;
                }
                continue;
            }
            if (auto image = renderer.take_capture()) {
                return image;
            }
        }
        return std::nullopt;
    };
    const auto sum_at = [](const kiln::CapturedImage& image, std::uint32_t x, std::uint32_t y) {
        const std::size_t index = ((static_cast<std::size_t>(y) * image.width) + x) * 4;
        int sum = 0;
        for (std::size_t channel = 0; channel < 3; ++channel) {
            sum += std::to_integer<int>(image.pixels[index + channel]);
        }
        return sum;
    };
    const auto check_hud_pixels = [&](const kiln::CapturedImage& image, const kiln::CapturedImage& clear,
                                      std::string_view what) {
        // The window may have been resized between the two captures; sampling either image at the other's size
        // would read out of bounds. A size mismatch is a failed check here, never a crash.
        if (image.width != clear.width || image.height != clear.height || image.width <= 8 || image.height <= 8) {
            c.check(false, what);
            kiln::log::error("         capture sizes differ: HUD {}x{}, clear {}x{}", image.width, image.height,
                             clear.width, clear.height);
            return;
        }
        const int background = sum_at(clear, 8, 8);
        int darkest = 100000;
        int brightest = -1;
        const std::uint32_t max_x = std::min(image.width, 560u);
        const std::uint32_t max_y = std::min(image.height, 160u);
        for (std::uint32_t y = 0; y < max_y; ++y) {
            for (std::uint32_t x = 0; x < max_x; ++x) {
                const int sum = sum_at(image, x, y);
                darkest = std::min(darkest, sum);
                brightest = std::max(brightest, sum);
            }
        }
        const std::uint32_t centre_x = image.width / 2;
        const std::uint32_t centre_y = image.height / 2;
        c.check(background - darkest > 30 && brightest - background > 15 &&
                    std::abs(sum_at(image, centre_x, centre_y) - sum_at(clear, centre_x, centre_y)) <= 3,
                what);
    };

    const bool readable = renderer.swapchain().readable();
    if (!readable) {
        kiln::log::warn("Self test: the swapchain can't be read back here; HUD pixels aren't checked");
    }
    const std::optional<kiln::CapturedImage> clear_image = readable ? capture_frame(false) : std::nullopt;
    const std::optional<kiln::CapturedImage> hud_image = readable ? capture_frame(true) : std::nullopt;
    if (readable) {
        c.check(clear_image.has_value() && hud_image.has_value(), "clean and HUD frames captured");
        if (clear_image && hud_image) {
            check_hud_pixels(*hud_image, *clear_image, "HUD dark panel and text draw top-left, screen centre clear");
        }
        const auto without_hud = capture_frame(true, kiln::CaptureStage::BeforeOverlays);
        c.check(clear_image && without_hud && without_hud->width == clear_image->width &&
                    std::ranges::equal(without_hud->pixels, clear_image->pixels,
                                       [](std::byte a, std::byte b) {
                                           return std::abs(std::to_integer<int>(a) - std::to_integer<int>(b)) <= 1;
                                       }),
                "a capture before the overlays has none of the HUD drawn that frame");
    }

    renderer.request_swapchain_rebuild();
    const auto draw_frames = [&](bool with_hud, int frames) {
        int completed = 0;
        for (int attempt = 0; attempt < 64 && completed < frames; ++attempt) {
            if (draw_frame(with_hud)) {
                ++completed;
            } else if (renderer.failed()) {
                return false;
            }
        }
        return completed == frames && !renderer.failed();
    };
    c.check(draw_frames(true, 1) && draw_frames(false, 1), "HUD frames draw after a swapchain rebuild");
    if (readable) {
        const std::optional<kiln::CapturedImage> rebuilt_image = capture_frame(true);
        if (clear_image && rebuilt_image) {
            check_hud_pixels(*rebuilt_image, *clear_image, "HUD still draws after a swapchain rebuild");
        } else {
            c.check(false, "HUD frame captured after a swapchain rebuild");
        }
        // Finished: the card in the middle of the screen (its dark panel over the centre) instead of the top-left
        // panel, whose corner stays clear.
        run.finish();
        const std::optional<kiln::CapturedImage> finish_image = capture_frame(true);
        if (clear_image && finish_image && finish_image->width == clear_image->width &&
            finish_image->height == clear_image->height) {
            const std::uint32_t corner_x = std::min(finish_image->width - 1, 60u);
            const std::uint32_t corner_y = std::min(finish_image->height - 1, 40u);
            const std::uint32_t centre_x = finish_image->width / 2;
            const std::uint32_t centre_y = finish_image->height / 2;
            // The darkest pixel round the centre: the panel between glyphs (a glyph may cover the centre itself).
            int darkest = 100000;
            for (std::uint32_t y = centre_y - std::min(centre_y, 10u); y < std::min(finish_image->height, centre_y + 10);
                 ++y) {
                for (std::uint32_t x = centre_x - std::min(centre_x, 40u);
                     x < std::min(finish_image->width, centre_x + 40); ++x) {
                    darkest = std::min(darkest, sum_at(*finish_image, x, y));
                }
            }
            c.check(sum_at(*clear_image, centre_x, centre_y) - darkest > 30 &&
                        std::abs(sum_at(*finish_image, corner_x, corner_y) -
                                 sum_at(*clear_image, corner_x, corner_y)) <= 3,
                    "finish card draws in the screen centre, the top-left panel gone");
        } else {
            c.check(false, "finish card frame captured at the clean frame's size");
        }
    }

    active = nullptr;
    ui_created = std::unexpected(std::string{"destroyed"});
    c.check(draw_frames(false, 1), "the renderer goes on after the UI is destroyed");
    renderer_created = std::unexpected(std::string{"destroyed"});

    // Course switching (PLAN 10.3d): every shipped course loads in turn, twice, in one process; a course that
    // can't be prepared leaves the current one untouched; the open menu pauses the clock and the movers.
    {
        // The game's progress goes to a temp directory from the start: load() reads it and saves on course entry,
        // and the test must never read, rename or write the user's real progress.toml.
        const std::filesystem::path switch_root =
            std::filesystem::temp_directory_path() /
            std::format("taw-switch-test-{}", std::chrono::steady_clock::now().time_since_epoch().count());
        std::error_code ignored;
        std::filesystem::create_directories(switch_root, ignored);
        auto renderer2_created = kiln::Renderer::create(
            gpu, window, {.present_mode = kiln::PresentMode::Fifo, .taa_samples = 1});
        std::unique_ptr<kiln::Renderer>* renderer2_ptr = c.expect(renderer2_created, "switching renderer created");
        if (renderer2_ptr != nullptr) {
            kiln::Renderer& renderer2 = **renderer2_ptr;
            TawGame game{renderer2, window, GameOptions{.progress_dir = switch_root}};
            auto loaded = game.load();
            const bool load_ok = loaded.has_value();
            c.check(load_ok, "course 1 loads");
            if (!load_ok) {
                kiln::log::error("Course switching test: {}", loaded.error());
            }
            // Course 1's revision as the game read it from level1.toml, and its ghost file, named by it (PLAN 10.9).
            const std::uint32_t revision0 = game.progress_.revision(0).value_or(0);
            const std::filesystem::path ghost_file_r = switch_root / "ghosts" / std::format("level1-r{}.ghost", revision0);
            c.check(revision0 >= 1 && game.ghost_path() == ghost_file_r,
                    "the game reads course 1's revision and names its ghost file by it");
            if (load_ok) {
                kiln::LoopControl control;
                bool switched = game.course_index_.has_value(); // course 1: a fresh progress directory
                for (int round = 0; round < 2 && switched; ++round) {
                    for (std::size_t i = 0; i < kCourses.size(); ++i) {
                        switched = game.change_course(i, control) && game.course_index_.has_value() &&
                                   *game.course_index_ == i && game.scene_.size() > 0 && game.physics().active(game.marble_body_);
                        if (!switched) {
                            break;
                        }
                    }
                }
                c.check(switched && !control.quit_requested(),
                        "every course loads in turn in one process, twice (validation and leak checks cover it)");

                auto bad = TawGame::prepare_course(std::filesystem::path{"/nonexistent-taw-course.toml"});
                c.check(!bad && game.course_index_.has_value() && *game.course_index_ == kCourses.size() - 1 &&
                            game.physics().active(game.marble_body_),
                        "a course that can't be prepared keeps the current one untouched");

                kiln::Keyboard paused_keyboard;
                game.menu_.open_menu();
                const double flag_before = game.flag_seconds_;
                const std::uint64_t movers_before = game.mover_ticks_;
                for (std::uint64_t tick = 0; tick < 60; ++tick) {
                    game.tick(kiln::TickContext{.keyboard = paused_keyboard, .dt = 1.0 / 240.0, .tick = tick, .control = control});
                }
                const bool paused = game.flag_seconds_ == flag_before && game.mover_ticks_ == movers_before;
                game.menu_.close();
                for (std::uint64_t tick = 60; tick < 120; ++tick) {
                    game.tick(kiln::TickContext{.keyboard = paused_keyboard, .dt = 1.0 / 240.0, .tick = tick, .control = control});
                }
                c.check(paused && game.flag_seconds_ > flag_before && game.mover_ticks_ > movers_before &&
                            !control.quit_requested(),
                        "the open menu pauses the clock and movers; closing it resumes");

                // The HUD's split table (PLAN 10.8b, 11.1): the ghost's checkpoint time and the best time are there from
                // the start, and this run's own time joins once it crosses the checkpoint's line.
                bool splits_ok = game.change_course(2, control) && !game.checkpoints_.empty();
                if (splits_ok) {
                    std::array<HudSplit, kGhostMaxCheckpoints + 1> buffer{};
                    const std::size_t lines = game.checkpoints_.size();
                    const auto without_best = game.hud_splits(buffer);
                    splits_ok = without_best.size() == lines + 1 && !without_best[0].best && !without_best[0].run &&
                                !without_best[lines].best;
                    GhostRun best_run{.seconds = 20.0};
                    best_run.checkpoint_seconds.assign(lines, 5.0);
                    game.ghost_ = best_run;
                    (void)game.progress_.record_finish(2, 20.0, 0);
                    game.restart_run();
                    game.run_.pushed();
                    const auto before = game.hud_splits(buffer);
                    splits_ok = splits_ok && before[0].best == 5.0 && !before[0].run && before[lines].best == 20.0;
                    const CourseLine& line = game.checkpoints_[0];
                    const glm::vec3 on_line = line.position + glm::vec3{0.0f, kMarbleRadius, 0.0f};
                    game.respawn(on_line);
                    game.last_marble_centre_ = on_line + (0.1f * glm::vec3{-line.across.z, 0.0f, line.across.x});
                    std::uint64_t split_tick = 500;
                    // Well past the 4 s a split used to show for: it stays.
                    for (int i = 0; i < 1200; ++i) {
                        game.tick(kiln::TickContext{.keyboard = paused_keyboard,
                                                    .dt = 1.0 / 240.0,
                                                    .tick = split_tick++,
                                                    .control = control});
                    }
                    const auto after = game.hud_splits(buffer);
                    splits_ok = splits_ok && after[0].best == 5.0 && after[0].run && *after[0].run > 0.0 &&
                                *after[0].run < 1.0 && !after[lines].run;
                }
                c.check(splits_ok,
                        "the HUD lists the best run's times from the start and keeps a crossed checkpoint's split");

                // The race ghost (PLAN 10.7): a finished first run on course 1 is its best, so it is saved as the
                // course's ghost and replayed on the restart; turning the ghost off hides it.
                bool ghost_ok = game.change_course(0, control) && game.goal_.has_value() && !game.ghost_.has_value();
                std::uint64_t ghost_tick = 1000;
                if (ghost_ok) {
                    game.run_.pushed();
                    for (int i = 0; i < 40; ++i) {
                        game.tick(kiln::TickContext{.keyboard = paused_keyboard, .dt = 1.0 / 240.0, .tick = ghost_tick++, .control = control});
                    }
                    // On the finish line, as if it rolled there from just before it: the next tick crosses it.
                    game.respawn(game.goal_->position + glm::vec3{0.0f, kMarbleRadius, 0.0f});
                    game.last_marble_centre_ = game.goal_->position + glm::vec3{0.0f, kMarbleRadius, 0.0f} +
                                               (0.1f * glm::vec3{-game.goal_->across.z, 0.0f, game.goal_->across.x});
                    for (int i = 0; i < 4 && game.run_.state() != RunState::Finished; ++i) {
                        game.tick(kiln::TickContext{.keyboard = paused_keyboard, .dt = 1.0 / 240.0, .tick = ghost_tick++, .control = control});
                    }
                    ghost_ok = game.run_.state() == RunState::Finished && game.ghost_.has_value() &&
                               game.ghost_->samples.size() >= 5 &&
                               std::filesystem::exists(ghost_file_r);
                }
                c.check(ghost_ok, "a course's first finish saves its run as the course's ghost");
                bool replayed = false;
                if (ghost_ok) {
                    game.restart_run();
                    game.tick(kiln::TickContext{.keyboard = paused_keyboard, .dt = 1.0 / 240.0, .tick = ghost_tick++, .control = control});
                    const bool shown = game.ghost_draw(1.0f).has_value();
                    const auto progress_before = kiln::read_file(switch_root / "progress.toml", 1 << 20);
                    const auto progress_time_before =
                        std::filesystem::last_write_time(switch_root / "progress.toml", ignored);
                    game.toggle_ghost();
                    const bool hidden = !game.ghost_draw(1.0f).has_value();
                    const auto saved_settings = load_settings_file(switch_root / "settings.toml");
                    const auto progress_after = kiln::read_file(switch_root / "progress.toml", 1 << 20);
                    // The setting has its own file: toggling it never rewrites the records (review of PR #115).
                    c.check(saved_settings && !saved_settings->ghost && progress_before && progress_after &&
                                *progress_before == *progress_after &&
                                std::filesystem::last_write_time(switch_root / "progress.toml", ignored) ==
                                    progress_time_before,
                            "the ghost toggle writes settings.toml and leaves progress.toml alone");
                    game.toggle_ghost();
                    // Loaded back from the file on course entry.
                    const bool reloaded = game.change_course(0, control) && game.ghost_.has_value();
                    replayed = shown && hidden && reloaded && game.ghost_draw(1.0f).has_value();
                }
                c.check(replayed, "the restart replays the ghost, G hides it, and it loads back on course entry");

                // Tuned runs (G-108): marble dynamics changed in the debug panel make the run save nothing, even
                // when it beats the best, and even when the value is put back before the finish.
                bool tuned_ok = replayed && game.progress_.course(0).best_seconds.has_value();
                if (tuned_ok) {
                    const double best = *game.progress_.course(0).best_seconds;
                    const auto ghost_samples = game.ghost_->samples.size();
                    game.restart_run();
                    game.marble_tuning_.push_acceleration *= 2.0f;
                    game.run_.pushed();
                    game.tick(kiln::TickContext{.keyboard = paused_keyboard, .dt = 1.0 / 240.0, .tick = ghost_tick++, .control = control});
                    game.marble_tuning_ = MarbleTuning{};
                    // On the finish line, as if it rolled there from just before it: the next tick crosses it.
                    game.respawn(game.goal_->position + glm::vec3{0.0f, kMarbleRadius, 0.0f});
                    game.last_marble_centre_ = game.goal_->position + glm::vec3{0.0f, kMarbleRadius, 0.0f} +
                                               (0.1f * glm::vec3{-game.goal_->across.z, 0.0f, game.goal_->across.x});
                    for (int i = 0; i < 4 && game.run_.state() != RunState::Finished; ++i) {
                        game.tick(kiln::TickContext{.keyboard = paused_keyboard, .dt = 1.0 / 240.0, .tick = ghost_tick++, .control = control});
                    }
                    const bool faster = game.run_.state() == RunState::Finished && game.run_.seconds() < best;
                    tuned_ok = faster && game.run_tuned_ && !game.new_best_ &&
                               game.progress_.course(0).best_seconds == best && game.ghost_->samples.size() == ghost_samples;
                    game.restart_run();
                    tuned_ok = tuned_ok && !game.run_tuned_;
                }
                c.check(tuned_ok, "a run with tuned marble dynamics saves no best or ghost; the restart clears the mark");

                // An orphan ghost (not the saved best's run: a failed save) is removed on course entry.
                bool orphan_removed = false;
                if (tuned_ok) {
                    const std::filesystem::path& ghost_file = ghost_file_r;
                    GhostRun orphan = *game.ghost_;
                    orphan.seconds += 1.0;
                    const bool planted =
                        kiln::write_file_atomic(ghost_file, serialize_ghost(orphan, kCourses[0].id, revision0))
                            .has_value();
                    orphan_removed = planted && game.change_course(0, control) && !game.ghost_.has_value() &&
                                     !std::filesystem::exists(ghost_file);
                }
                c.check(orphan_removed, "a ghost that isn't the saved best's run is removed on course entry");

                // Another instance saved a better best and its ghost while this one ran: course entry merges that
                // best in and races its ghost, never mistaking it for an orphan.
                bool adopted = false;
                if (orphan_removed && game.progress_path_.has_value()) {
                    const std::filesystem::path& ghost_file = ghost_file_r;
                    Progress other = game.progress_;
                    GhostRun better;
                    better.seconds = 0.05;
                    better.samples = {GhostSample{}};
                    (void)other.record_finish(0, better.seconds, 0);
                    const bool planted =
                        save_progress_file(*game.progress_path_, other).has_value() &&
                        kiln::write_file_atomic(ghost_file, serialize_ghost(better, kCourses[0].id, revision0))
                            .has_value();
                    adopted = planted && game.change_course(0, control) && game.ghost_.has_value() &&
                              game.ghost_->seconds == better.seconds &&
                              game.progress_.course(0).best_seconds == better.seconds &&
                              std::filesystem::exists(ghost_file);
                }
                c.check(adopted, "course entry takes another instance's better best and races its ghost");

                // A best that only this session holds (its save failed) and is later saved by a slower finish: the
                // shown ghost is no longer the saved best's run, and the file's isn't either, so none shows.
                bool reconciled = false;
                if (adopted) {
                    const bool kept = (game.reconcile_ghost(), game.ghost_.has_value());
                    (void)game.progress_.record_finish(0, 0.04, 0);
                    game.reconcile_ghost();
                    reconciled = kept && !game.ghost_.has_value() &&
                                 std::filesystem::exists(ghost_file_r);
                }
                c.check(reconciled, "a save that leaves the ghost behind the saved best hides it, keeping the file");

                // A course file whose revision differs from the one read at startup (edited while running) saves
                // nothing until a restart; entering it again with matching revisions saves as usual.
                bool stale_ok = false;
                if (reconciled) {
                    const Progress saved_progress = game.progress_;
                    CourseRevisions other = game.progress_.revisions();
                    other[0] = revision0 + 1;
                    game.progress_ = Progress{other};
                    const bool stale = game.change_course(0, control) && game.layout_changed_ &&
                                       !game.ghost_path().has_value();
                    other[0].reset(); // unknown at startup: not a change, so a finish still counts
                    game.progress_ = Progress{other};
                    const bool unknown_counts = game.change_course(0, control) && !game.layout_changed_;
                    game.progress_ = saved_progress;
                    stale_ok = stale && unknown_counts && game.change_course(0, control) && !game.layout_changed_;
                }
                c.check(stale_ok, "a course file changed since startup saves nothing and shows no old ghost");

                // "Random course" (PLAN Step 15): a new one each time, from a file in the game's directory; it saves no records.
                const std::filesystem::path before_file = game.level_file_;
                bool generated = game.generate_new_course(control);
                const std::filesystem::path first_file = game.level_file_;
                generated = generated && game.generate_new_course(control) && first_file != before_file &&
                            game.level_file_ != first_file && std::filesystem::exists(first_file) &&
                            game.level_file_.parent_path() == switch_root / "generated" &&
                            !game.course_index_.has_value() && !game.ghost_path().has_value() &&
                            game.physics().active(game.marble_body_) && !control.quit_requested();
                game.refresh_menu(control);
                const bool can_save = game.menu_.generated().save == MenuGenerated::Save::Possible;
                // Its picture is a frame of the game soon after loading (sooner here), and may come after the course is saved.
                game.save_course(control);
                const std::filesystem::path picture_file =
                    std::filesystem::path{switch_root / "courses" / game.level_file_.filename()}.replace_extension(".png");
                const bool none_yet = !std::filesystem::exists(picture_file);
                const bool shot_later = game.course_shot_wait_ > 3;
                game.course_shot_wait_ = 3;
                kiln::FrameStats frame_stats;
                kiln::FrameArena frame_arena{std::size_t{1} << 20};
                for (std::uint64_t drawn = 0; renderer2.swapchain().readable() && drawn < 64 && !game.course_shot_; ++drawn) {
                    frame_arena.reset();
                    game.render(kiln::FrameContext{.alpha = 0.0f,
                                                   .frame_dt = 1.0 / 60.0,
                                                   .frame = drawn,
                                                   .window = window,
                                                   .stats = frame_stats,
                                                   .arena = frame_arena,
                                                   .control = control});
                }
                c.check(shot_later && (game.course_shot_.has_value() || !renderer2.swapchain().readable()),
                        "a generated course is captured for its picture soon after loading");
                if (!game.course_shot_) {
                    game.course_shot_ = kiln::CapturedImage{
                        .width = 64, .height = 64, .pixels = std::vector<std::byte>(std::size_t{64} * 64 * 4, std::byte{200})};
                    game.course_shot_new_ = true;
                }
                game.menu_.open_menu();
                game.menu_.enter(Menu::Screen::Saved);
                game.tick(kiln::TickContext{.keyboard = paused_keyboard, .dt = 1.0 / 240.0, .tick = 0, .control = control});
                const auto picture = kiln::load_png(picture_file);
                c.check(none_yet && picture && picture->width == 1024 && picture->height == 576 &&
                            (!game.ui_ || game.menu_.generated().picture == 0),
                        "a saved course gets a picture, even one saved too soon, and the open menu shows it");
                game.menu_.close();
                c.check(generated && can_save && game.menu_.generated().save == MenuGenerated::Save::Done &&
                            game.saved_courses_.size() == 1 && game.saved_courses_[0].parent_path() == switch_root / "courses" &&
                            game.load_course_file(game.saved_courses_[0], control) && game.on_generated_course(),
                        "a generated course is saved from the menu and loads from there");
                game.refresh_menu(control);
                const bool marked = game.menu_.generated().playing == 0;
                const std::filesystem::path saved_file = game.saved_courses_.empty() ? std::filesystem::path{} : game.saved_courses_[0];
                game.menu_.enter(Menu::Screen::Saved);
                game.menu_.ask_delete();
                game.delete_saved_course(0, control);
                const bool undoable = game.menu_.generated().save == MenuGenerated::Save::Possible;
                c.check(marked && !saved_file.empty() && !std::filesystem::exists(saved_file) && game.saved_courses_.empty() &&
                            game.menu_.generated().saved.empty() && game.menu_.screen() == Menu::Screen::Saved &&
                            game.menu_.error().empty() && std::filesystem::exists(first_file),
                        "a saved course is marked while it is played, and deleted with nothing else");
                c.check(!std::filesystem::exists(picture_file) && !game.course_shot_.has_value(),
                        "its picture goes with it, and another course's is never kept for the next");
                game.save_course(control);
                const bool saved_again = game.saved_courses_.size() == 1 && std::filesystem::exists(saved_file);
                const std::filesystem::path playing_file = game.level_file_;
                game.delete_saved_course(0, control); // now only a copy of the one being played
                c.check(undoable && saved_again && game.saved_courses_.empty() && !std::filesystem::exists(saved_file) &&
                            game.level_file_ == playing_file && std::filesystem::exists(playing_file),
                        "deleted while it is played, it can be saved again");
                c.check(generated && game.change_course(0, control),
                        "generated courses load one after another, and a shipped one after them, each with its handling");

                check_controller(c, game, window, control);
            }
        }
        std::filesystem::remove_all(switch_root, ignored);
        renderer2_created = std::unexpected(std::string{"destroyed"});
    }

    if (c.failures() == 0) {
        kiln::log::info("Self test: game UI passed");
        return true;
    }
    kiln::log::error("Self test: game UI: {} check(s) failed", c.failures());
    return false;
}

} // namespace taw
