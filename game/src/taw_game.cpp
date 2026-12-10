#include "taw_game.hpp"

#include <kiln/core/log.hpp>
#include <kiln/procgen/box.hpp>
#include <kiln/render/scene_draws.hpp>
#include <kiln/render/upload.hpp>

#include <glm/gtc/color_space.hpp>

#include <chrono>
#include <memory_resource>
#include <vector>

namespace taw {
namespace {

// Placeholder movement until physics exists (Step 8): metres per second while a key is held.
constexpr float kTestMoveSpeed = 2.0f;
constexpr float kCameraTurnRate = 0.2f;     // radians per second
constexpr float kCameraPitch = -0.12f;      // radians: slightly down, so the horizon sits above the centre
constexpr glm::vec3 kCameraOffset{0.0f, 1.0f, 4.0f}; // behind and above the marble, before yaw
// Low in the sky ahead at yaw 0, so the turning camera sweeps across it. Color = irradiance on a surface facing it.
constexpr kiln::SunLight kSun{.direction = {0.3f, 0.25f, -1.0f}, .color = glm::vec3{1.0f, 0.9f, 0.75f} * 3.0f};
// Placeholder marble until Step 6: a cube spinning about a tilted axis, so every face passes through the light.
constexpr float kCubeSpinRate = 1.2f; // radians per second
constexpr glm::vec3 kCubeSpinAxis{0.3f, 1.0f, 0.2f}; // normalized where used
constexpr glm::vec3 kCubeColorSrgb{0.85f, 0.35f, 0.20f};

} // namespace

TawGame::TawGame(kiln::Renderer& renderer) : renderer_{renderer}
{
    actions_.bind(Action::RollForward, kiln::Key::Up);
    actions_.bind(Action::RollBack, kiln::Key::Down);
    actions_.bind(Action::RollLeft, kiln::Key::Left);
    actions_.bind(Action::RollRight, kiln::Key::Right);
    actions_.bind(Action::Reset, kiln::Key::R);
    actions_.bind(Action::Quit, kiln::Key::Escape);

    marble_ = scene_.create(kiln::Transform{.position = spawn_position_});
}

std::expected<void, std::string> TawGame::load()
{
    kiln::UploadBatch upload{renderer_.gpu()};
    auto cube = renderer_.meshes().add(upload, kiln::procgen::box(glm::vec3{0.5f}));
    if (!cube) {
        return std::unexpected("cube mesh: " + cube.error());
    }
    auto uploaded = upload.submit();
    if (!uploaded) {
        return std::unexpected("mesh upload: " + uploaded.error());
    }
    cube_mesh_ = *cube;
    scene_.set_mesh_renderer(marble_, kiln::MeshRenderer{
                                          .mesh = cube_mesh_,
                                          .color = glm::vec4{glm::convertSRGBToLinear(kCubeColorSrgb), 1.0f},
                                      });
    kiln::log::info("Mesh 'cube': {} vertices at offset {}, {} indices from {} ({} bytes uploaded in {:.2f} ms)",
                    cube_mesh_.vertex_count, cube_mesh_.vertex_offset, cube_mesh_.index_count, cube_mesh_.first_index,
                    uploaded->bytes, std::chrono::duration<double, std::milli>{uploaded->duration}.count());
    return {};
}

void TawGame::tick(const kiln::TickContext& ctx)
{
    scene_.begin_tick();
    previous_camera_yaw_ = camera_yaw_;
    camera_yaw_ += kCameraTurnRate * static_cast<float>(ctx.dt);

    if (actions_.pressed(ctx.keyboard, Action::Quit)) {
        ctx.control.request_quit();
        return;
    }
    if (actions_.pressed(ctx.keyboard, Action::Reset)) {
        scene_.teleport(marble_, kiln::Transform{.position = spawn_position_});
        kiln::log::info("Marble reset to spawn");
        return;
    }

    // Test movement on the ground plane (x right, -z forward), replaced by physics in Step 8.
    const float x = actions_.axis(ctx.keyboard, Action::RollLeft, Action::RollRight);
    const float z = actions_.axis(ctx.keyboard, Action::RollForward, Action::RollBack);
    kiln::Transform& transform = scene_.transform(marble_);
    transform.position += glm::vec3{x, 0.0f, z} * (kTestMoveSpeed * static_cast<float>(ctx.dt));
    transform.rotation =
        glm::normalize(glm::angleAxis(kCubeSpinRate * static_cast<float>(ctx.dt), glm::normalize(kCubeSpinAxis)) * transform.rotation);

    if (ctx.tick % 240 == 0 && (x != 0.0f || z != 0.0f)) {
        kiln::log::info("Marble at ({:.2f}, {:.2f}, {:.2f})", transform.position.x, transform.position.y,
                        transform.position.z);
    }
}

bool TawGame::render(const kiln::FrameContext& ctx)
{
    if (renderer_.failed()) {
        ctx.control.request_quit();
        return false;
    }
    if (const auto gpu = renderer_.take_gpu_times()) {
        ctx.stats.set_gpu_pass_names(kiln::Renderer::kGpuPassNames); // two string_views: cheap per frame
        ctx.stats.record_gpu_time(std::chrono::duration<double>{gpu->total});
        ctx.stats.record_gpu_pass_times(gpu->passes);
    }

    time_ += ctx.frame_dt; // before begin_frame(): a skipped frame's time still counts
    auto frame = renderer_.begin_frame();
    if (!frame) {
        return false;
    }

    const float yaw = previous_camera_yaw_ + (camera_yaw_ - previous_camera_yaw_) * ctx.alpha;
    const glm::quat orientation = kiln::yaw_pitch_orientation(yaw, kCameraPitch);
    const glm::vec3 marble = scene_.interpolated(marble_, ctx.alpha).position;
    const kiln::Camera camera{.position = marble + orientation * kCameraOffset, .orientation = orientation};
    const float aspect = static_cast<float>(frame->extent.width) / static_cast<float>(frame->extent.height);
    renderer_.set_frame_data(*frame, kiln::make_frame_data(camera, aspect, kSun, static_cast<float>(time_)));

    renderer_.begin_scene(*frame, glm::vec4{0.0f, 0.0f, 0.0f, 1.0f}); // fully covered by the sky
    renderer_.draw_sky(*frame);
    // The draw list lives in the frame arena: no heap allocation once warmed up.
    std::pmr::vector<kiln::MeshDraw> draws{ctx.arena.resource()};
    kiln::append_mesh_draws(scene_, ctx.alpha, draws);
    renderer_.draw_meshes(*frame, draws);
    renderer_.end_scene(*frame);
    renderer_.end_frame(*frame);
    return !renderer_.failed(); // a failed submit drew nothing
}

} // namespace taw
