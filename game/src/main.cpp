#include "taw_game.hpp"

#include <kiln/core/build_info.hpp>
#include <kiln/core/game_loop.hpp>
#include <kiln/core/log.hpp>
#include <kiln/platform/keyboard.hpp>
#include <kiln/platform/platform.hpp>
#include <kiln/platform/window.hpp>
#include <kiln/render/gpu_context.hpp>
#include <kiln/render/renderer.hpp>
#include <kiln/render/self_test.hpp>
#include <kiln/render/gpu_memory.hpp>

#include <charconv>
#include <chrono>
#include <cmath>
#include <optional>
#include <span>
#include <string_view>

namespace {

struct Options {
    std::optional<std::chrono::duration<double>> run_for; // quit automatically; for agents and CI
    std::optional<std::uint32_t> max_fps;                 // override the frame cap; 0 = uncapped
    kiln::PresentMode present_mode = kiln::PresentMode::Mailbox;
    bool self_test = false; // run GPU self tests and exit
};

template <class T>
std::optional<T> parse_number(std::string_view text)
{
    T value{};
    const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (ec != std::errc{} || end != text.data() + text.size()) {
        return std::nullopt;
    }
    return value;
}

std::optional<Options> parse_options(std::span<char*> args)
{
    constexpr std::string_view kUsage =
        "Usage: taw [--run-for <seconds>] [--max-fps <n, 0 = uncapped>] [--present-mode mailbox|fifo|immediate] "
        "[--self-test]";
    Options options;
    for (std::size_t i = 1; i < args.size(); ++i) {
        const std::string_view arg = args[i];
        const bool has_value = i + 1 < args.size();
        if (arg == "--run-for" && has_value) {
            const auto seconds = parse_number<double>(args[++i]);
            if (!seconds || *seconds <= 0.0) {
                kiln::log::error("Invalid --run-for value. {}", kUsage);
                return std::nullopt;
            }
            options.run_for = std::chrono::duration<double>{*seconds};
        } else if (arg == "--max-fps" && has_value) {
            options.max_fps = parse_number<std::uint32_t>(args[++i]);
            if (!options.max_fps) {
                kiln::log::error("Invalid --max-fps value. {}", kUsage);
                return std::nullopt;
            }
        } else if (arg == "--self-test") {
            options.self_test = true;
        } else if (arg == "--present-mode" && has_value) {
            const std::string_view mode = args[++i];
            if (mode == "mailbox") {
                options.present_mode = kiln::PresentMode::Mailbox;
            } else if (mode == "fifo") {
                options.present_mode = kiln::PresentMode::Fifo;
            } else if (mode == "immediate") {
                options.present_mode = kiln::PresentMode::Immediate;
            } else {
                kiln::log::error("Invalid --present-mode value. {}", kUsage);
                return std::nullopt;
            }
        } else {
            kiln::log::error("Unknown argument '{}'. {}", arg, kUsage);
            return std::nullopt;
        }
    }
    return options;
}

} // namespace

int main(int argc, char** argv)
{
    const auto options = parse_options(std::span{argv, static_cast<std::size_t>(argc)});
    if (!options) {
        return 2;
    }

    kiln::log::info("Taw {}", TAW_VERSION);
    kiln::log_build_info();

    auto platform = kiln::Platform::init({.name = "Taw", .version = TAW_VERSION, .identifier = "io.github.hyzor.taw"});
    if (!platform) {
        kiln::log::error("{}", platform.error());
        return 1;
    }

    auto window = kiln::Window::create({.title = "Taw", .width = 1280, .height = 720});
    if (!window) {
        kiln::log::error("{}", window.error());
        return 1;
    }

    auto gpu = kiln::GpuContext::create(*window, {.app_name = "Taw"});
    if (!gpu) {
        kiln::log::error("{}", gpu.error());
        return 1;
    }
    // DO NOT MERGE: planted GPU + host leak to prove the CI runtime job catches it (PLAN.md C.3 done-when).
    static_cast<void>(new kiln::Buffer(std::move(*kiln::Buffer::create(
        **gpu, {.size = 4096, .usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT, .memory = kiln::MemoryUsage::Upload,
                .debug_name = "planted leak"}))));
    if (options->self_test) {
        return kiln::run_render_self_test(**gpu) ? 0 : 1;
    }

    auto renderer = kiln::Renderer::create(**gpu, *window, {.present_mode = options->present_mode});
    if (!renderer) {
        kiln::log::error("{}", renderer.error());
        return 1;
    }

    (*gpu)->log_memory_usage();

    // Mailbox and immediate presentation don't throttle rendering, so cap it at the display refresh rate by
    // default (--max-fps 0 to measure uncapped). Ticks keep their own 240 Hz schedule either way.
    const float refresh = window->display_refresh_rate();
    const auto default_fps = static_cast<std::uint32_t>(refresh > 0.0f ? std::lround(refresh) : 60);
    const kiln::LoopConfig loop_config{
        .tick_rate = 240,
        .max_frame_rate = options->max_fps.value_or(default_fps),
        .run_for = options->run_for,
    };
    kiln::log::info("Loop: {} Hz simulation, frame cap {}", loop_config.tick_rate,
                    loop_config.max_frame_rate > 0 ? std::to_string(loop_config.max_frame_rate) + " fps" : "off");

    kiln::Keyboard keyboard;
    taw::TawGame game{**renderer};
    kiln::run_game_loop(*window, keyboard, game, loop_config);

    kiln::log::info("Shutting down");
    return (*renderer)->failed() ? 1 : 0;
}
