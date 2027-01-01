// Boxes falling on a floor: the smallest complete game on Kiln. A window, the renderer, physics, a scene drawn at the
// interpolated transforms, a burst of sparks, a turning camera and a line of text; copy it to start your own.
//
//   falling-boxes [--run-for <seconds>]
//
// Space drops the boxes again, Escape quits.

#include <kiln/core/build_info.hpp>
#include <kiln/core/file.hpp>
#include <kiln/core/game_loop.hpp>
#include <kiln/core/log.hpp>
#include <kiln/physics/physics.hpp>
#include <kiln/platform/keyboard.hpp>
#include <kiln/platform/platform.hpp>
#include <kiln/platform/window.hpp>
#include <kiln/procgen/box.hpp>
#include <kiln/render/camera.hpp>
#include <kiln/render/gpu_context.hpp>
#include <kiln/render/particles.hpp>
#include <kiln/render/renderer.hpp>
#include <kiln/render/scene_draws.hpp>
#include <kiln/render/upload.hpp>
#include <kiln/scene/scene.hpp>
#include <kiln/ui/ui.hpp>

#include <glm/geometric.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/vec4.hpp>

#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <expected>
#include <memory>
#include <memory_resource>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace {

constexpr glm::vec3 kFloorHalfExtents{6.0f, 0.25f, 6.0f}; // its top is at height 0
constexpr glm::vec3 kBoxHalfExtents{0.4f};
constexpr int kColumns = 3; // boxes in each layer: kColumns x kColumns
constexpr int kLayers = 3;
constexpr kiln::SunLight kSun{.direction = {0.5f, 0.8f, 0.4f}, .color = {3.6f, 3.3f, 2.9f}};
constexpr kiln::ShadowBounds kShadowBounds{.centre = {0.0f, 2.0f, 0.0f}, .radius = 10.0f};

// Thrown out of the pile whenever the boxes drop.
constexpr kiln::ParticleEffect kSparks{.count = 200,
                                       .speed_min = 2.0f,
                                       .speed_max = 7.0f,
                                       .life_min = 0.5f,
                                       .life_max = 1.4f,
                                       .size_start = 0.03f,
                                       .size_end = 0.01f,
                                       .color_start = {12.0f, 7.0f, 2.0f},
                                       .color_end = {5.0f, 1.0f, 0.2f},
                                       .gravity = 6.0f,
                                       .drag = 0.8f,
                                       .stretch = 0.03f};
constexpr glm::vec3 kSparksFrom{0.0f, 3.5f, 0.0f};

// Where a box starts: loose layers, each turned a little further, so they tumble.
kiln::Transform start_transform(int column, int row, int layer)
{
    const auto offset = [](int i) { return (static_cast<float>(i) - (static_cast<float>(kColumns - 1) * 0.5f)) * 1.1f; };
    const auto level = static_cast<float>(layer);
    return {.position = {offset(column) + (0.15f * level), 2.0f + (1.5f * level), offset(row)},
            .rotation = glm::angleAxis(0.35f * static_cast<float>(layer + column + 1),
                                       glm::normalize(glm::vec3{1.0f, 0.5f, 0.3f}))};
}

class FallingBoxes {
public:
    FallingBoxes(kiln::Renderer& renderer, kiln::physics::World world) : renderer_{renderer}, world_{std::move(world)} {}

    std::expected<void, std::string> load()
    {
        // Meshes go to the GPU once, together.
        kiln::UploadBatch upload{renderer_.gpu()};
        const auto floor_mesh = renderer_.meshes().add(upload, kiln::procgen::box(kFloorHalfExtents));
        const auto box_mesh = renderer_.meshes().add(upload, kiln::procgen::box(kBoxHalfExtents));
        if (!floor_mesh || !box_mesh) {
            return std::unexpected("meshes: " + (!floor_mesh ? floor_mesh.error() : box_mesh.error()));
        }
        if (auto uploaded = upload.submit(); !uploaded) {
            return std::unexpected("mesh upload: " + uploaded.error());
        }

        const kiln::physics::Shape floor{.kind = kiln::physics::Shape::Kind::Box,
                                         .position = {0.0f, -kFloorHalfExtents.y, 0.0f},
                                         .half_extents = kFloorHalfExtents};
        if (auto body = world_.add_static_body({&floor, 1}, {.friction = 0.6f}); !body) {
            return std::unexpected(body.error());
        }
        scene_.set_mesh_renderer(scene_.create({.position = floor.position}),
                                 {.mesh = *floor_mesh, .color = {0.35f, 0.37f, 0.40f, 1.0f}, .roughness = 0.8f});

        const kiln::physics::Shape shape{.kind = kiln::physics::Shape::Kind::Box, .half_extents = kBoxHalfExtents};
        constexpr std::array kColors{glm::vec4{0.70f, 0.20f, 0.12f, 1.0f}, glm::vec4{0.12f, 0.35f, 0.65f, 1.0f},
                                     glm::vec4{0.75f, 0.55f, 0.12f, 1.0f}};
        for (int layer = 0; layer < kLayers; ++layer) {
            for (int row = 0; row < kColumns; ++row) {
                for (int column = 0; column < kColumns; ++column) {
                    const kiln::Transform start = start_transform(column, row, layer);
                    auto body = world_.add_dynamic_body({.shapes = {&shape, 1},
                                                         .position = start.position,
                                                         .rotation = start.rotation,
                                                         .density = 500.0f,
                                                         .material = {.friction = 0.5f, .restitution = 0.2f}});
                    if (!body) {
                        return std::unexpected(body.error());
                    }
                    const kiln::Entity entity = scene_.create(start);
                    // Dynamic: it moves by itself, which temporal anti-aliasing has to know.
                    const auto color = static_cast<std::size_t>(column + row + layer) % kColors.size();
                    scene_.set_mesh_renderer(entity, {.mesh = *box_mesh,
                                                      .color = kColors[color],
                                                      .roughness = 0.45f,
                                                      .dynamic = true});
                    boxes_.push_back({.body = *body, .entity = entity, .start = start});
                }
            }
        }
        motion_history_.resize(scene_.mesh_renderers().size());

        const auto base = kiln::base_path();
        if (!base) {
            return std::unexpected(base.error());
        }
        const auto font = kiln::read_file(*base / "fonts" / "Roboto-Medium.ttf");
        if (!font) {
            return std::unexpected(font.error());
        }
        auto ui = kiln::Ui::create(renderer_, {.text = *font, .heading = *font}); // copies it
        if (!ui) {
            return std::unexpected(ui.error());
        }
        ui_ = std::move(*ui);
        particles_.emit(kSparks, kSparksFrom);
        return {};
    }

    // A fixed step of the simulation (LoopConfig::tick_rate a second).
    void tick(const kiln::TickContext& ctx)
    {
        if (ctx.keyboard.pressed(kiln::Key::Escape)) {
            ctx.control.request_quit();
        }
        scene_.begin_tick();
        const bool restart = ctx.keyboard.pressed(kiln::Key::Space);
        if (restart) {
            for (const Box& box : boxes_) {
                world_.reset(box.body, box.start.position, box.start.rotation);
                scene_.teleport(box.entity, box.start);
            }
            particles_.clear();
            particles_.emit(kSparks, kSparksFrom);
            cut_ = true;
        }
        world_.step(static_cast<float>(ctx.dt));
        for (const Box& box : boxes_) {
            kiln::Transform& transform = scene_.transform(box.entity);
            transform.position = world_.position(box.body);
            transform.rotation = world_.rotation(box.body);
        }
        particles_.update(static_cast<float>(ctx.dt));
        seconds_ += ctx.dt;
    }

    [[nodiscard]] bool frame_ready() noexcept { return renderer_.frame_ready(); }

    // A frame between the last two ticks. False when nothing was drawn.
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

        // The camera circles the pile slowly.
        const float yaw = static_cast<float>(seconds_) * 0.15f;
        constexpr float kPitch = -0.42f;
        const glm::quat orientation = kiln::yaw_pitch_orientation(yaw, kPitch);
        const kiln::Camera camera{.position = glm::vec3{0.0f, 0.8f, 0.0f} + (orientation * glm::vec3{0.0f, 0.0f, 9.5f}),
                                  .orientation = orientation};
        const float aspect = static_cast<float>(frame->extent.width) / static_cast<float>(frame->extent.height);
        kiln::FrameData data =
            kiln::make_frame_data(camera, aspect, kSun, static_cast<float>(seconds_), kShadowBounds);

        // Temporal anti-aliasing: a sub-pixel shift each frame, and where the last frame saw things.
        if (std::exchange(cut_, false)) {
            renderer_.reset_temporal_history();
            motion_history_.reset();
            previous_view_projection_.reset();
        }
        const glm::mat4 view_projection = data.view_projection;
        const glm::vec2 jitter = renderer_.taa_samples() > 1
                                     ? kiln::temporal_jitter(jitter_index_++, frame->extent.width, frame->extent.height)
                                     : glm::vec2{0.0f};
        const bool has_previous = previous_view_projection_.has_value();
        kiln::apply_temporal_jitter(data, jitter, previous_view_projection_.value_or(view_projection),
                                    has_previous ? previous_jitter_ : jitter);
        previous_view_projection_ = view_projection;
        previous_jitter_ = jitter;
        renderer_.set_frame_data(*frame, data);

        std::pmr::vector<kiln::MeshDraw> draws{ctx.arena.resource()}; // this frame's scratch memory: no heap
        kiln::append_mesh_draws(scene_, ctx.alpha, draws, &motion_history_);
        renderer_.draw_shadows(*frame, draws);
        renderer_.draw_ambient_occlusion(*frame, draws);
        renderer_.begin_scene(*frame, glm::vec4{0.0f, 0.0f, 0.0f, 1.0f});
        renderer_.draw_sky(*frame);
        renderer_.draw_meshes(*frame, draws);
        renderer_.end_scene(*frame);
        renderer_.draw_motion_vectors(*frame, draws);
        renderer_.draw_particles(*frame, particles_.sprites());

        if (ui_->begin_frame(frame->extent)) {
            ctx.control.mark_one_off(); // a new window height rebuilds the font's atlas, which allocates
        }
        constexpr std::string_view kHint = "Space  drop again     Esc  quit";
        const float line = ui_->line_height();
        ui_->plate(32.0f, 32.0f, ui_->text_width(kHint) + 40.0f, line + 24.0f);
        ui_->text(52.0f, 44.0f, kHint, glm::vec4{0.85f, 0.86f, 0.88f, 1.0f});
        const std::array overlays{ui_->overlay()};
        renderer_.end_frame(*frame, overlays);
        if (renderer_.failed()) {
            return false;
        }
        motion_history_.commit();
        return true;
    }

private:
    struct Box {
        kiln::physics::BodyId body;
        kiln::Entity entity;
        kiln::Transform start;
    };

    kiln::Renderer& renderer_;
    kiln::physics::World world_;
    kiln::Scene scene_;
    kiln::MotionHistory motion_history_;
    std::unique_ptr<kiln::Ui> ui_;
    std::vector<Box> boxes_;
    kiln::ParticleSystem particles_{512};
    double seconds_ = 0.0;
    bool cut_ = true; // the next frame doesn't continue the last one
    std::uint32_t jitter_index_ = 0;
    std::optional<glm::mat4> previous_view_projection_;
    glm::vec2 previous_jitter_{0.0f};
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
        return std::unexpected("usage: falling-boxes [--run-for <seconds>]");
    }
    return RunFor{seconds};
}

std::expected<void, std::string> run(RunFor run_for)
{
    // Each of these uses the ones before it, and is destroyed before them.
    const kiln::physics::Runtime physics_runtime;
    auto platform = kiln::Platform::init(
        {.name = "Falling boxes", .version = "0", .identifier = "io.github.hyzor.kiln.falling-boxes"});
    if (!platform) {
        return std::unexpected(platform.error());
    }
    auto window = kiln::Window::create({.title = "Falling boxes", .width = 1280, .height = 720});
    if (!window) {
        return std::unexpected(window.error());
    }
    auto gpu = kiln::GpuContext::create(*window, {.app_name = "Falling boxes"});
    if (!gpu) {
        return std::unexpected(gpu.error());
    }
    auto renderer = kiln::Renderer::create(**gpu, *window, {.present_mode = kiln::PresentMode::Fifo});
    if (!renderer) {
        return std::unexpected(renderer.error());
    }
    auto world = kiln::physics::World::create();
    if (!world) {
        return std::unexpected(world.error());
    }
    FallingBoxes game{**renderer, std::move(*world)};
    if (auto loaded = game.load(); !loaded) {
        return loaded;
    }
    kiln::Keyboard keyboard;
    kiln::run_game_loop(*window, keyboard, nullptr, game, {.run_for = run_for});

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
