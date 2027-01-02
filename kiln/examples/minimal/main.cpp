// A turning box under the sky, on kiln::render alone: no physics, sound or text. The smallest program that draws with
// Kiln; build it without the other parts with the preset `minimal`.
//
//   minimal [--run-for <seconds>]
//
// Escape quits.

#include <kiln/core/build_info.hpp>
#include <kiln/core/game_loop.hpp>
#include <kiln/core/log.hpp>
#include <kiln/platform/keyboard.hpp>
#include <kiln/platform/platform.hpp>
#include <kiln/platform/window.hpp>
#include <kiln/procgen/box.hpp>
#include <kiln/render/camera.hpp>
#include <kiln/render/gpu_context.hpp>
#include <kiln/render/renderer.hpp>
#include <kiln/render/scene_draws.hpp>
#include <kiln/render/upload.hpp>
#include <kiln/scene/scene.hpp>

#include <glm/gtc/quaternion.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <charconv>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <exception>
#include <expected>
#include <memory_resource>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace {

constexpr kiln::SunLight kSun{.direction = {0.5f, 0.8f, 0.4f}, .color = {3.6f, 3.3f, 2.9f}};
constexpr kiln::ShadowBounds kShadowBounds{.centre = {0.0f, 0.0f, 0.0f}, .radius = 2.0f};

class TurningBox {
public:
    explicit TurningBox(kiln::Renderer& renderer) : renderer_{renderer} {}

    std::expected<void, std::string> load()
    {
        kiln::UploadBatch upload{renderer_.gpu()};
        const auto mesh = renderer_.meshes().add(upload, kiln::procgen::box(glm::vec3{0.8f}));
        if (!mesh) {
            return std::unexpected("mesh: " + mesh.error());
        }
        if (auto uploaded = upload.submit(); !uploaded) {
            return std::unexpected("mesh upload: " + uploaded.error());
        }
        box_ = scene_.create({});
        scene_.set_mesh_renderer(box_, {.mesh = *mesh, .color = {0.70f, 0.20f, 0.12f, 1.0f}, .roughness = 0.4f});
        return {};
    }

    void tick(const kiln::TickContext& ctx)
    {
        if (ctx.keyboard.pressed(kiln::Key::Escape)) {
            ctx.control.request_quit();
        }
        scene_.begin_tick();
        seconds_ += ctx.dt;
        scene_.transform(box_).rotation = glm::angleAxis(static_cast<float>(seconds_) * 0.6f, glm::vec3{0.0f, 1.0f, 0.0f});
    }

    [[nodiscard]] bool frame_ready() noexcept { return renderer_.frame_ready(); }

    // False when nothing was drawn.
    bool render(const kiln::FrameContext& ctx)
    {
        if (renderer_.failed()) {
            ctx.control.request_quit();
            return false;
        }
        const auto frame = renderer_.begin_frame();
        if (!frame) {
            return false; // minimized, or the swapchain is being rebuilt
        }
        const glm::quat orientation = kiln::yaw_pitch_orientation(0.0f, -0.35f);
        const kiln::Camera camera{.position = orientation * glm::vec3{0.0f, 0.0f, 4.0f}, .orientation = orientation};
        const float aspect = static_cast<float>(frame->extent.width) / static_cast<float>(frame->extent.height);
        renderer_.set_frame_data(
            *frame, kiln::make_frame_data(camera, aspect, kSun, static_cast<float>(seconds_), kShadowBounds));

        std::pmr::vector<kiln::MeshDraw> draws{ctx.arena.resource()}; // this frame's scratch memory: no heap
        kiln::append_mesh_draws(scene_, ctx.alpha, draws);
        renderer_.draw_shadows(*frame, draws);
        renderer_.begin_scene(*frame, glm::vec4{0.0f, 0.0f, 0.0f, 1.0f});
        renderer_.draw_sky(*frame);
        renderer_.draw_meshes(*frame, draws);
        renderer_.end_scene(*frame);
        renderer_.end_frame(*frame);
        return !renderer_.failed();
    }

private:
    kiln::Renderer& renderer_;
    kiln::Scene scene_;
    kiln::Entity box_{};
    double seconds_ = 0.0;
};

// Empty: until the window is closed.
using RunFor = std::optional<std::chrono::duration<double>>;

std::expected<RunFor, std::string> parse_run_for(std::span<char*> args)
{
    if (args.size() == 1) {
        return RunFor{};
    }
    double seconds = 0.0;
    const std::string_view value{args.size() == 3 ? args[2] : ""};
    const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), seconds);
    if (std::string_view{args[1]} != "--run-for" || value.empty() || error != std::errc{} ||
        end != value.data() + value.size() || !std::isfinite(seconds) || seconds <= 0.0) {
        return std::unexpected("usage: minimal [--run-for <seconds>]");
    }
    return RunFor{seconds};
}

std::expected<void, std::string> run(RunFor run_for)
{
    // Each of these uses the ones before it, and is destroyed before them.
    auto platform =
        kiln::Platform::init({.name = "Minimal", .version = "0", .identifier = "io.github.hyzor.kiln.minimal"});
    if (!platform) {
        return std::unexpected(platform.error());
    }
    auto window = kiln::Window::create({.title = "Minimal", .width = 1280, .height = 720});
    if (!window) {
        return std::unexpected(window.error());
    }
    auto gpu = kiln::GpuContext::create(*window, {.app_name = "Minimal"});
    if (!gpu) {
        return std::unexpected(gpu.error());
    }
    // One sample: temporal anti-aliasing needs the jitter and history that falling_boxes shows.
    auto renderer =
        kiln::Renderer::create(**gpu, *window, {.present_mode = kiln::PresentMode::Fifo, .taa_samples = 1});
    if (!renderer) {
        return std::unexpected(renderer.error());
    }
    TurningBox demo{**renderer};
    if (auto loaded = demo.load(); !loaded) {
        return loaded;
    }
    kiln::Keyboard keyboard;
    kiln::run_game_loop(*window, keyboard, nullptr, demo, {.run_for = run_for});

    (*renderer)->drop_held_images();
    (*renderer)->wait_idle(); // so an error in the last frames is seen here
    if ((*renderer)->failed()) {
        return std::unexpected("the renderer failed");
    }
    return {};
}

} // namespace

int main(int argc, char** argv) try
{
    kiln::log_build_info();
    const auto run_for = parse_run_for(std::span{argv, static_cast<std::size_t>(argc)});
    if (!run_for) {
        kiln::log::error("{}", run_for.error());
        return 2;
    }
    if (auto done = run(*run_for); !done) {
        kiln::log::error("{}", done.error());
        return 1;
    }
    return 0;
} catch (const std::exception& e) {
    std::fputs(e.what(), stderr);
    return 1;
} catch (...) {
    return 1;
}
