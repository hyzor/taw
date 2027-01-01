// Particles: the simulation, one drawn sprite, and the renderer's pass, which must leave nothing in the temporal history.

#include "topics.hpp"

#include "kiln/core/log.hpp"
#include "kiln/platform/events.hpp"
#include "kiln/platform/keyboard.hpp"
#include "kiln/platform/window.hpp"
#include "kiln/render/camera.hpp"
#include "kiln/render/gpu_context.hpp"
#include "kiln/render/gpu_memory.hpp"
#include "kiln/render/particles.hpp"
#include "kiln/render/pipeline.hpp"
#include "kiln/render/renderer.hpp"
#include "kiln/render/test_support.hpp"

#include <glm/geometric.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <format>
#include <optional>
#include <span>
#include <vector>

namespace kiln {
namespace {

using testing::Checker;
using testing::read_back;
using testing::record_offscreen_test;

void test_simulation(Checker& c)
{
    constexpr ParticleEffect kEffect{.count = 40, .radius = 0.2f, .life_min = 0.5f, .life_max = 1.0f, .drag = 1.0f};
    ParticleSystem system{100, 7};
    for (int i = 0; i < 3; ++i) {
        system.emit(kEffect, glm::vec3{1.0f, 2.0f, 3.0f});
    }
    c.check(system.size() == 100, "a full system drops what doesn't fit");
    const auto born = system.sprites();
    c.check(std::ranges::all_of(born, [](const ParticleSprite& s) {
                return glm::distance(s.position, glm::vec3{1.0f, 2.0f, 3.0f}) <= 0.2001f;
            }),
            "particles are born within the effect's radius");
    system.update(0.45f);
    const bool all_alive = system.size() == 100;
    system.update(0.3f);
    const bool some_dead = system.size() > 0 && system.size() < 100;
    system.update(0.3f);
    c.check(all_alive && some_dead && system.size() == 0, "each lives between the shortest and the longest life");

    // No spread and no drag: free fall from 2 m/s upwards, in small steps.
    ParticleSystem falling{1};
    falling.emit({.count = 1, .speed_min = 0.0f, .speed_max = 0.0f, .life_min = 2.0f, .life_max = 2.0f, .gravity = 10.0f},
                 glm::vec3{0.0f}, glm::vec3{1.0f, 2.0f, 0.0f});
    for (int i = 0; i < 1000; ++i) {
        falling.update(0.001f);
    }
    const auto fallen = falling.sprites();
    c.check(fallen.size() == 1 && glm::distance(fallen[0].position, glm::vec3{1.0f, -3.0f, 0.0f}) < 0.01f &&
                std::abs(fallen[0].color.r - 0.5f) < 0.01f,
            "gravity pulls a particle down, and it fades over its life");

    ParticleSystem mixed{100};
    mixed.emit({.count = 100, .size_start = 0.1f, .scale_min = 0.5f, .scale_max = 2.0f}, glm::vec3{0.0f});
    const auto [smallest, largest] = std::ranges::minmax(mixed.sprites(), {}, &ParticleSprite::size);
    c.check(smallest.size >= 0.05f && smallest.size < 0.08f && largest.size > 0.15f && largest.size <= 0.2f,
            "each has a size of its own within the effect's scales");

    const auto run = [&](std::uint64_t seed) {
        ParticleSystem s{100, seed};
        s.emit(kEffect, glm::vec3{1.0f});
        s.clear(); // back at its seed
        s.emit(kEffect, glm::vec3{0.0f});
        s.update(0.1f);
        const auto sprites = s.sprites();
        return std::vector<ParticleSprite>{sprites.begin(), sprites.end()};
    };
    const auto same = [](const std::vector<ParticleSprite>& a, const std::vector<ParticleSprite>& b) {
        return std::ranges::equal(a, b, [](const ParticleSprite& x, const ParticleSprite& y) {
            return x.position == y.position && x.size == y.size && x.color == y.color;
        });
    };
    c.check(same(run(3), run(3)) && !same(run(3), run(4)), "the same seed repeats, another differs");
}

// One sprite five metres ahead, in the middle of a small image whose left half has something nearer in its depth.
void test_drawing(const GpuContext& gpu, Checker& c)
{
    constexpr std::uint32_t kSize = 33; // odd: the centre pixel looks along the view axis
    constexpr VkExtent2D kExtent{.width = kSize, .height = kSize};
    constexpr VkFormat kFormat = VK_FORMAT_R32G32B32A32_SFLOAT;
    constexpr VkDeviceSize kBytes = VkDeviceSize{kSize} * kSize * sizeof(glm::vec4);
    const auto mapped = [&](std::size_t size, std::string_view name) {
        return Buffer::create(gpu, {.size = size,
                                    .usage = VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                    .memory = MemoryUsage::Dynamic,
                                    .debug_name = name});
    };
    auto frame_data = mapped(sizeof(FrameData), "self-test frame data");
    auto sprites = mapped(sizeof(ParticleSprite), "self-test particle");
    auto color = Image::create(gpu, {.format = kFormat,
                                     .extent = kExtent,
                                     .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                                     .debug_name = "self-test particle output"});
    auto depth = Image::create(gpu, {.format = Renderer::kDepthFormat,
                                     .extent = kExtent,
                                     .usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT,
                                     .aspect = VK_IMAGE_ASPECT_DEPTH_BIT,
                                     .debug_name = "self-test particle depth"});
    auto cache = PipelineCache::create(gpu, {});
    if (!c.expect(frame_data, "frame data buffer created") || !c.expect(sprites, "particle buffer created") ||
        !c.expect(color, "particle output created") || !c.expect(depth, "particle depth created") ||
        !c.expect(cache, "pipeline cache created")) {
        return;
    }
    auto pipeline = create_particle_pipeline(gpu, *cache, kFormat, Renderer::kDepthFormat, "self-test particles");
    if (!c.expect(pipeline, "particle pipeline created")) {
        return;
    }

    const FrameData data = make_frame_data(Camera{}, 1.0f, SunLight{}, 0.0f);
    const auto draw = [&](const ParticleSprite& sprite) {
        std::vector<glm::vec4> pixels;
        if (frame_data->write(std::as_bytes(std::span{&data, 1})) != VK_SUCCESS ||
            sprites->write(std::as_bytes(std::span{&sprite, 1})) != VK_SUCCESS) {
            c.check(false, "particle test data written");
            return pixels;
        }
        const std::vector<std::byte> bytes = read_back(gpu, c, kBytes, [&](VkCommandBuffer cmd, VkBuffer dst) {
            record_offscreen_test(cmd, dst, *color, &*depth, [&](VkCommandBuffer pass) {
                const VkClearAttachment wall{.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT,
                                             .clearValue = {.depthStencil = {.depth = Camera{}.near_plane / 2.0f}}};
                const VkClearRect left{.rect = {.extent = {.width = kSize / 2, .height = kSize}}, .layerCount = 1};
                vkCmdClearAttachments(pass, 1, &wall, 1, &left);
                record_particles(pass, *pipeline, frame_data->device_address(), sprites->device_address(), 1, kSize);
            });
        });
        if (bytes.size() == kBytes) {
            pixels.resize(std::size_t{kSize} * kSize);
            std::memcpy(pixels.data(), bytes.data(), bytes.size());
        }
        return pixels;
    };
    const auto at = [](const std::vector<glm::vec4>& pixels, std::uint32_t x, std::uint32_t y) {
        return pixels[(std::size_t{y} * kSize) + x];
    };
    constexpr std::uint32_t kMid = kSize / 2;
    const ParticleSprite round{.position = {0.0f, 0.0f, -5.0f}, .size = 1.0f, .color = {4.0f, 2.0f, 1.0f, 0.5f}};

    const auto one = draw(round);
    if (one.empty()) {
        return;
    }
    // One metre at five is 5.7 of the 33 pixels at this field of view.
    c.check(glm::distance(at(one, kMid, kMid), round.color) < 0.01f && at(one, kMid + 3, kMid).r > 0.5f &&
                at(one, kMid + 7, kMid) == glm::vec4{0.0f} && at(one, kMid, kMid + 7) == glm::vec4{0.0f},
            "a sprite is brightest in the middle and ends at its size");
    c.check(at(one, kMid - 3, kMid) == glm::vec4{0.0f}, "something nearer hides it");

    ParticleSprite streak = round;
    streak.streak = {0.0f, 4.0f, 0.0f};
    const auto drawn_out = draw(streak);
    c.check(!drawn_out.empty() && at(drawn_out, kMid, kMid + 10).r > 0.1f &&
                at(drawn_out, kMid + 7, kMid) == glm::vec4{0.0f},
            "a streak is drawn out along its motion only");

    ParticleSprite twinkle = round;
    twinkle.size = 2.0f;
    ParticleSprite wide = twinkle;
    twinkle.twinkle = 1.0f;
    const auto rayed = draw(twinkle);
    const auto dot = draw(wide);
    c.check(!rayed.empty() && !dot.empty() && at(rayed, kMid, kMid).r > 0.9f * round.color.r && at(rayed, kMid + 4, kMid).r > 0.5f &&
                at(rayed, kMid + 4, kMid + 4) == glm::vec4{0.0f} && at(dot, kMid + 4, kMid + 4).r > 0.5f,
            "a twinkle has rays, with nothing between them");

    ParticleSprite tiny = round;
    tiny.size = 0.02f; // a ninth of a pixel
    const auto dim = draw(tiny);
    const float shown = dim.empty() ? 0.0f : at(dim, kMid, kMid).r;
    c.check(shown > 0.0f && shown < 0.1f * round.color.r, "one smaller than a pixel is kept, and dimmed");
}

// One completed frame of an empty scene, retrying recoverable skips.
bool draw_frame(Renderer& renderer, Window& window, Keyboard& keyboard, std::span<const ParticleSprite> sprites)
{
    for (int attempt = 0; attempt < 64 && !renderer.failed(); ++attempt) {
        pump_events(window, keyboard);
        const auto frame = renderer.begin_frame();
        if (!frame) {
            continue;
        }
        const float aspect = static_cast<float>(frame->extent.width) / static_cast<float>(frame->extent.height);
        renderer.set_frame_data(*frame, make_frame_data(Camera{}, aspect, SunLight{}, 0.0f));
        renderer.begin_scene(*frame, glm::vec4{0.05f, 0.05f, 0.05f, 1.0f});
        renderer.end_scene(*frame);
        renderer.draw_particles(*frame, sprites);
        renderer.end_frame(*frame);
        return !renderer.failed();
    }
    return false;
}

// The middle pixel's green of the next frame drawn, which has `sprites`.
std::optional<int> captured_green(Renderer& renderer, Window& window, Keyboard& keyboard,
                                  std::span<const ParticleSprite> sprites)
{
    if (!renderer.request_capture() || !draw_frame(renderer, window, keyboard, sprites)) {
        return std::nullopt;
    }
    for (int i = 0; i < 8; ++i) { // read back once its frame slot comes round again
        if (!draw_frame(renderer, window, keyboard, {})) {
            return std::nullopt;
        }
        if (const auto image = renderer.take_capture()) {
            const std::size_t middle = ((std::size_t{image->height / 2} * image->width) + (image->width / 2)) * 4;
            return std::to_integer<int>(image->pixels[middle + 1]);
        }
    }
    return std::nullopt;
}

void test_renderer(GpuContext& gpu, Window& window, Checker& c, std::uint32_t taa_samples)
{
    Keyboard keyboard;
    auto created = Renderer::create(gpu, window, {.present_mode = PresentMode::Fifo, .taa_samples = taa_samples});
    if (!c.expect(created, std::format("renderer created ({} TAA samples)", taa_samples))) {
        return;
    }
    Renderer& renderer = **created;
    const std::array spark{
        ParticleSprite{.position = {0.0f, 0.0f, -5.0f}, .size = 1.0f, .color = {4.0f, 4.0f, 4.0f, 0.0f}}};
    bool drew = true;
    for (int i = 0; i < 4; ++i) {
        drew = draw_frame(renderer, window, keyboard, spark) && drew;
    }
    c.check(drew, "frames with particles draw");
    renderer.request_swapchain_rebuild();
    c.check(draw_frame(renderer, window, keyboard, spark), "and after a swapchain rebuild");
    if (!renderer.swapchain().readable()) {
        log::warn("Self test: the swapchain can't be read back here; the particles' pixels aren't checked");
        return;
    }
    const auto before = captured_green(renderer, window, keyboard, {});
    const auto with = captured_green(renderer, window, keyboard, spark);
    for (int i = 0; i < 4; ++i) {
        drew = draw_frame(renderer, window, keyboard, spark) && drew;
    }
    const auto after = captured_green(renderer, window, keyboard, {}); // the very next frame
    c.check(drew && before && with && after && *with > *before + 100 && *after == *before,
            std::format("a spark shows at full strength at once and leaves no trail ({} before, {} with, {} after)",
                        before.value_or(-1), with.value_or(-1), after.value_or(-1)));
}

} // namespace

bool run_particles_self_test(GpuContext& gpu, Window& window)
{
    Checker c;
    log::info("Self test: particles");
    test_simulation(c);
    test_drawing(gpu, c);
    test_renderer(gpu, window, c, 4);
    test_renderer(gpu, window, c, 1);
    return c.failures() == 0;
}

} // namespace kiln
