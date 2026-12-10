#include <vector>
#include "taw_game.hpp"

#include <kiln/core/log.hpp>

#include <glm/gtc/color_space.hpp>

#include <algorithm>
#include <cmath>

namespace taw {
// DO NOT MERGE: planted defects to prove clang-tidy reports them in CI (PLAN.md C.2 done-when).
int planted_leak(int value);
int planted_leak(int value)
{
    int* leaked = new int(value);
    return *leaked;
}
std::size_t planted_use_after_move(std::vector<int> values);
std::size_t planted_use_after_move(std::vector<int> values)
{
    std::vector<int> taken = std::move(values);
    return values.size() + taken.size();
}
namespace {

// Placeholder movement until physics exists (Step 8): metres per second while a key is held.
constexpr float kTestMoveSpeed = 2.0f;
constexpr float kColorRange = 5.0f; // metres from spawn mapped onto the clear color (until there is geometry)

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

void TawGame::tick(const kiln::TickContext& ctx)
{
    scene_.begin_tick();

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

    if (ctx.tick % 240 == 0 && (x != 0.0f || z != 0.0f)) {
        kiln::log::info("Marble at ({:.2f}, {:.2f}, {:.2f})", transform.position.x, transform.position.y,
                        transform.position.z);
    }
}

void TawGame::render(const kiln::FrameContext& ctx)
{
    if (renderer_.failed()) {
        ctx.control.request_quit();
        return;
    }
    if (const auto gpu_time = renderer_.take_gpu_time()) {
        ctx.stats.record_gpu_time(std::chrono::duration<double>{*gpu_time});
    }

    auto frame = renderer_.begin_frame();
    if (!frame) {
        return;
    }

    // Until there is geometry (Step 4), the interpolated test position shifts the clear color, which makes
    // smooth, frame-rate independent motion visible. Colors are authored in sRGB; the swapchain is sRGB.
    const glm::vec3 position = scene_.interpolated(marble_, ctx.alpha).position - spawn_position_;
    const auto shade = [](float v) { return std::clamp(v / kColorRange, -1.0f, 1.0f) * 0.25f; };
    const glm::vec3 srgb{0.45f + shade(position.x), 0.30f, 0.18f + shade(-position.z)};
    renderer_.clear(*frame, glm::vec4{glm::convertSRGBToLinear(srgb), 1.0f});
    renderer_.end_frame(*frame);
}

} // namespace taw
