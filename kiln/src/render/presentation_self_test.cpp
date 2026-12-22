// Presentation self test (PLAN 10.2l): a FIFO swapchain on the real window, driven the way the game loop drives it.

#include "kiln/core/log.hpp"
#include "kiln/platform/events.hpp"
#include "kiln/platform/keyboard.hpp"
#include "kiln/platform/window.hpp"
#include "kiln/render/camera.hpp"
#include "kiln/render/gpu_context.hpp"
#include "kiln/render/renderer.hpp"
#include "kiln/render/self_test.hpp"
#include "kiln/render/test_support.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <expected>
#include <format>
#include <memory>
#include <string>
#include <thread>

namespace kiln {
namespace {

using testing::Checker;
using Clock = std::chrono::steady_clock;

// The smallest complete frame: frame data, empty ambient occlusion and scene passes, tonemap and present. `begin_took` gets
// begin_frame()'s duration: after frame_ready() said yes it must not block either.
bool draw_empty_frame(Renderer& renderer, Clock::duration& begin_took)
{
    const Clock::time_point before = Clock::now();
    auto frame = renderer.begin_frame();
    begin_took = Clock::now() - before;
    if (!frame) {
        return false;
    }
    renderer.set_frame_data(*frame, FrameData{});
    renderer.draw_ambient_occlusion(*frame, {}); // its images must follow a swapchain rebuild too
    renderer.begin_scene(*frame, glm::vec4{0.1f, 0.2f, 0.3f, 1.0f});
    renderer.end_scene(*frame);
    renderer.end_frame(*frame);
    return !renderer.failed();
}

// Asks frame_ready() until it says yes, as the loop does (a short sleep between asks), timing every call. False if
// it never did within `limit`.
// Calls slower than this count as blocking: a blocking acquire waits for a vblank (≈ 16.7 ms at 60 Hz, 4.2 ms at
// 240 Hz, 1 ms only past 1000 Hz), while a non-blocking call takes a fraction of a millisecond (≈ 0.3 ms at most on
// the 780M).
constexpr Clock::duration kSlowCall = std::chrono::milliseconds{1};

struct ReadyStats {
    std::uint32_t calls = 0;
    std::uint32_t slow_calls = 0; // over kSlowCall
    std::uint32_t not_ready = 0;
    Clock::duration slowest{};
};

bool wait_until_ready(Renderer& renderer, Window& window, Keyboard& keyboard, Clock::duration limit,
                      ReadyStats& stats)
{
    const Clock::time_point give_up = Clock::now() + limit;
    while (Clock::now() < give_up) {
        pump_events(window, keyboard);
        const Clock::time_point before = Clock::now();
        const bool ready = renderer.frame_ready();
        const Clock::duration took = Clock::now() - before;
        ++stats.calls;
        stats.slow_calls += took > kSlowCall ? 1u : 0u;
        stats.slowest = std::max(stats.slowest, took);
        if (ready) {
            return true;
        }
        ++stats.not_ready;
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
    return false;
}

} // namespace

bool run_presentation_self_test(GpuContext& gpu, Window& window)
{
    Checker c;
    log::info("Self test: presentation (FIFO, non-blocking frame start)");
    Keyboard keyboard;
    auto created = Renderer::create(gpu, window, {.present_mode = PresentMode::Fifo, .taa_samples = 1});
    std::unique_ptr<Renderer>* renderer_ptr = c.expect(created, "FIFO renderer created");
    if (renderer_ptr == nullptr) {
        return false;
    }
    Renderer& renderer = **renderer_ptr;
    c.check(renderer.swapchain().present_mode() == PresentMode::Fifo, "the swapchain presents with FIFO");

    // Enough frames that the queue fills: FIFO then frees an image only at vblank, so frame_ready() must say "not
    // yet" instead of blocking (on a display that never makes it wait, the timing check below still holds).
    constexpr std::uint32_t kFrames = 30;
    constexpr auto kLimit = std::chrono::seconds{2}; // per frame; far beyond any refresh interval
    ReadyStats stats;
    std::uint32_t drawn = 0;
    std::uint32_t slow_begins = 0; // begin_frame() over kSlowCall after frame_ready() said yes
    Clock::duration begin_took{};
    for (std::uint32_t i = 0; i < kFrames; ++i) {
        if (!wait_until_ready(renderer, window, keyboard, kLimit, stats) || !draw_empty_frame(renderer, begin_took)) {
            break;
        }
        slow_begins += begin_took > kSlowCall ? 1u : 0u;
        ++drawn;
    }
    c.check(drawn == kFrames, std::format("{} of {} FIFO frames drawn after frame_ready()", drawn, kFrames));
    // A blocking acquire would be slow on nearly every call once the queue is full (each of the 30 frames waits for
    // a vblank); a descheduled test thread makes only the odd call slow, so a few are allowed.
    const double slowest_ms = std::chrono::duration<double, std::milli>{stats.slowest}.count();
    const std::uint32_t allowed_slow = std::max(3u, stats.calls / 20);
    c.check(stats.slow_calls <= allowed_slow,
            std::format("frame_ready() doesn't block: {} of {} calls over 1 ms (at most {}; slowest {:.2f} ms), {} "
                        "not-ready answers",
                        stats.slow_calls, stats.calls, allowed_slow, slowest_ms, stats.not_ready));
    // If frame_ready() said yes without holding an image, begin_frame() would do the blocking acquire itself.
    c.check(drawn == kFrames && slow_begins <= 3,
            std::format("begin_frame() after frame_ready() doesn't block: {} of {} over 1 ms (at most 3)", slow_begins,
                        drawn));

    // An image frame_ready() acquired early, then a rebuild before any frame uses it: the held image's acquire
    // semaphore must be consumed, or the next acquire on it is invalid (validation reports it at exit). A true answer
    // can also mean a resize or a rebuild is due, with nothing held, so the hold itself is checked.
    const bool held = wait_until_ready(renderer, window, keyboard, kLimit, stats) && renderer.holds_early_image();
    c.check(held, "frame_ready() holds an image before the rebuild");
    renderer.request_swapchain_rebuild();
    c.check(held && draw_empty_frame(renderer, begin_took) && draw_empty_frame(renderer, begin_took),
            "frames render after a swapchain rebuild with an early-acquired image");

    // Shutdown while holding one: the destructor gives it back (drop_held_images()) before waiting for the device.
    // Called here first so its result is checked; the destructor then finds nothing held. The semaphore's state at
    // destruction is checked by the run's validation summary (required clean in Debug, cmake/run_check.cmake).
    c.check(wait_until_ready(renderer, window, keyboard, kLimit, stats) && renderer.holds_early_image(),
            "frame_ready() holds an image before shutdown");
    renderer.drop_held_images();
    c.check(!renderer.failed() && !renderer.holds_early_image(), "an early-acquired image is given back at shutdown");
    created = std::unexpected(std::string{"destroyed"});

    if (c.failures() == 0) {
        log::info("Self test: presentation passed");
    } else {
        log::error("Self test: presentation: {} check(s) failed", c.failures());
    }
    return c.failures() == 0;
}

} // namespace kiln
