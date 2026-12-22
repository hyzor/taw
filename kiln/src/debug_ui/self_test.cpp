// Debug UI self test (PLAN 10.3b): ImGui drawn over real frames, open and closed, across a swapchain rebuild.

#include "kiln/debug_ui/self_test.hpp"

#include "kiln/core/log.hpp"
#include "kiln/debug_ui/debug_ui.hpp"
#include "kiln/platform/events.hpp"
#include "kiln/platform/keyboard.hpp"
#include "kiln/platform/window.hpp"
#include "kiln/render/gpu_context.hpp"
#include "kiln/render/renderer.hpp"
#include "kiln/render/test_support.hpp"

#include <SDL3/SDL_video.h>
#include <SDL3/SDL_mouse.h>
#include <SDL3/SDL_events.h>
#include <imgui.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace kiln {
namespace {

using testing::Checker;

// A magenta square in the image's top-left corner (logical pixels), drawn by ImGui over everything, plus a window
// with text so the font atlas is built and uploaded.
constexpr float kMarkSize = 48.0f;

// begin_frame() can skip a frame recoverably (e.g. VK_ERROR_OUT_OF_DATE_KHR during a window transition): retry in a
// bounded loop and count only frames that actually drew.
constexpr int kMaxFrameAttempts = 64;

// One frame: an empty scene, tonemapped, and the debug UI (if any) over it while it is open. False if no frame was
// begun (a recoverable skip or renderer failure).
bool draw_frame(Renderer& renderer, DebugUi* ui, Window& window, Keyboard& keyboard)
{
    pump_events(window, keyboard);
    auto frame = renderer.begin_frame();
    if (!frame) {
        return false;
    }
    renderer.set_frame_data(*frame, FrameData{});
    renderer.begin_scene(*frame, glm::vec4{0.1f, 0.2f, 0.3f, 1.0f});
    renderer.end_scene(*frame);
    std::array<OverlayDraw, 1> overlays{};
    std::size_t count = 0;
    if (ui != nullptr && ui->open()) {
        ui->begin_frame();
        ImGui::GetForegroundDrawList()->AddRectFilled(ImVec2{0.0f, 0.0f}, ImVec2{kMarkSize, kMarkSize},
                                                      IM_COL32(255, 0, 255, 255));
        ImGui::SetNextWindowPos(ImVec2{2.0f * kMarkSize, 2.0f * kMarkSize});
        ImGui::Begin("Self test");
        ImGui::Text("Kiln debug UI %d", 42);
        ImGui::End();
        ui->end_frame();
        overlays[count++] = ui->overlay();
    }
    renderer.end_frame(*frame, std::span{overlays}.first(count));
    return !renderer.failed();
}

// Draws `frames` completed frames, retrying recoverable skipped frames within kMaxFrameAttempts; stops at once if
// the renderer failed.
bool draw_frames(Renderer& renderer, DebugUi* ui, Window& window, Keyboard& keyboard, int frames)
{
    int completed = 0;
    for (int attempt = 0; attempt < kMaxFrameAttempts && completed < frames; ++attempt) {
        if (draw_frame(renderer, ui, window, keyboard)) {
            ++completed;
        } else if (renderer.failed()) {
            return false;
        }
    }
    return completed == frames && !renderer.failed();
}

// Draws frames until the one requested is read back (a few completed frames later), or gives up.
std::optional<CapturedImage> capture(Renderer& renderer, DebugUi* ui, Window& window, Keyboard& keyboard)
{
    if (!renderer.request_capture()) {
        return std::nullopt;
    }
    for (int attempt = 0; attempt < kMaxFrameAttempts; ++attempt) {
        if (!draw_frame(renderer, ui, window, keyboard)) {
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
}

// Whether the pixel a few pixels in from the top-left corner is the mark's magenta (same in RGBA and BGRA order).
bool marked(const CapturedImage& image)
{
    constexpr std::uint32_t kAt = 8;
    if (image.width <= kAt || image.height <= kAt) {
        return false;
    }
    const std::size_t i = ((std::size_t{kAt} * image.width) + kAt) * 4;
    const auto channel = [&](std::size_t c) { return std::to_integer<int>(image.pixels[i + c]); };
    return channel(0) > 225 && channel(1) < 30 && channel(2) > 225;
}

} // namespace

bool run_debug_ui_self_test(GpuContext& gpu, Window& window)
{
    Checker c;
    log::info("Self test: debug UI (Dear ImGui overlay)");
    Keyboard keyboard;

    // The pointer (Window::pointer()): the window's mouse events in pixels, its edges for one pump only.
    pump_events(window, keyboard); // whatever is queued already
    const auto push_mouse = [&](std::uint32_t type, std::uint32_t window_id, std::uint8_t button) {
        SDL_Event event{};
        event.type = type;
        if (type == SDL_EVENT_MOUSE_MOTION) {
            event.motion.windowID = window_id;
            event.motion.x = 40.0f;
            event.motion.y = 30.0f;
        } else {
            event.button.windowID = window_id;
            event.button.button = button;
            event.button.down = true;
            event.button.x = 50.0f;
            event.button.y = 60.0f;
        }
        return SDL_PushEvent(&event);
    };
    const float density = SDL_GetWindowPixelDensity(window.native());
    bool pushed = push_mouse(SDL_EVENT_MOUSE_MOTION, window.id(), 0);
    pump_events(window, keyboard);
    const Pointer moved = window.pointer();
    pump_events(window, keyboard);
    const Pointer still = window.pointer();
    pushed = push_mouse(SDL_EVENT_MOUSE_BUTTON_DOWN, window.id(), SDL_BUTTON_LEFT) && pushed;
    pushed = push_mouse(SDL_EVENT_MOUSE_MOTION, window.id(), 0) && pushed; // moving on: the click keeps its place
    pump_events(window, keyboard);
    const Pointer clicked = window.pointer();
    pushed = push_mouse(SDL_EVENT_MOUSE_BUTTON_DOWN, window.id(), SDL_BUTTON_RIGHT) && pushed;
    pushed = push_mouse(SDL_EVENT_MOUSE_BUTTON_DOWN, window.id() + 1000, SDL_BUTTON_LEFT) && pushed;
    pump_events(window, keyboard);
    const Pointer other = window.pointer();
    c.check(pushed && moved.moved && !moved.clicked && moved.x == 40.0f * density && moved.y == 30.0f * density &&
                !still.moved && still.x == moved.x && clicked.clicked && clicked.x == 50.0f * density &&
                clicked.y == 60.0f * density && !other.clicked,
            "the pointer follows the window's mouse; a left click lasts one pump; other buttons and windows don't count");

    auto renderer_created = Renderer::create(gpu, window, {.present_mode = PresentMode::Fifo, .taa_samples = 1});
    std::unique_ptr<Renderer>* renderer_ptr = c.expect(renderer_created, "renderer created");
    if (renderer_ptr == nullptr) {
        return false;
    }
    Renderer& renderer = **renderer_ptr;
    auto ui_created = DebugUi::create(window, renderer, Key::F1);
    std::unique_ptr<DebugUi>* ui_ptr = c.expect(ui_created, "debug UI created (ImGui context, SDL3 and Vulkan backends)");
    if (ui_ptr == nullptr) {
        return false;
    }
    DebugUi& ui = **ui_ptr;
    c.check(!ui.open() && DebugUi::ui_scale_for(720.0f) == 1.0f && DebugUi::ui_scale_for(480.0f) == 1.0f &&
                DebugUi::ui_scale_for(1080.0f) == 1.0f && DebugUi::ui_scale_for(1200.0f) == 1.0f &&
                DebugUi::ui_scale_for(1440.0f) == 1.25f && DebugUi::ui_scale_for(2160.0f) == 2.0f,
            "closed by default; its scale follows the window height over 1080 (at least 1)");

    const bool readable = renderer.swapchain().readable();
    if (!readable) {
        log::warn("Self test: the swapchain can't be read back here; the overlay's pixels aren't checked");
    }
    const auto check_mark = [&](bool expected, std::string_view what) {
        if (!readable) {
            return;
        }
        const std::optional<CapturedImage> image = capture(renderer, &ui, window, keyboard);
        c.check(image && marked(*image) == expected, what);
    };

    check_mark(false, "closed, the debug UI draws nothing");
    ui.set_open(true);
    c.check(draw_frames(renderer, &ui, window, keyboard, 4), "frames with the debug UI open draw and present");
    check_mark(true, "open, the debug UI draws over the tonemapped image");

    renderer.request_swapchain_rebuild();
    c.check(draw_frames(renderer, &ui, window, keyboard, 2),
            "frames with the debug UI open draw after a swapchain rebuild");
    check_mark(true, "after the rebuild, the debug UI still draws");

    ui.set_open(false);
    check_mark(false, "closed again, it draws nothing");

    ui_created = std::unexpected(std::string{"destroyed"});
    c.check(draw_frames(renderer, nullptr, window, keyboard, 1),
            "the renderer goes on after the debug UI is destroyed");
    renderer_created = std::unexpected(std::string{"destroyed"});

    if (c.failures() == 0) {
        log::info("Self test: debug UI passed");
    } else {
        log::error("Self test: debug UI: {} check(s) failed", c.failures());
    }
    return c.failures() == 0;
}

} // namespace kiln
