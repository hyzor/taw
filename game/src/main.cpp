#include <kiln/core/build_info.hpp>
#include <kiln/core/log.hpp>
#include <kiln/platform/events.hpp>
#include <kiln/platform/keyboard.hpp>
#include <kiln/platform/platform.hpp>
#include <kiln/platform/window.hpp>

#include <array>
#include <charconv>
#include <chrono>
#include <optional>
#include <span>
#include <string_view>
#include <thread>

namespace {

using Clock = std::chrono::steady_clock;

struct Options {
    // Quit automatically after this long; used for automated runs (e.g. CI, agents).
    std::optional<std::chrono::duration<double>> run_for;
};

std::optional<Options> parse_options(std::span<char*> args)
{
    Options options;
    for (std::size_t i = 1; i < args.size(); ++i) {
        const std::string_view arg = args[i];
        if (arg == "--run-for" && i + 1 < args.size()) {
            const std::string_view value = args[++i];
            double seconds = 0.0;
            const auto [end, ec] = std::from_chars(value.data(), value.data() + value.size(), seconds);
            if (ec != std::errc{} || end != value.data() + value.size() || seconds <= 0.0) {
                kiln::log::error("Invalid --run-for value '{}'", value);
                return std::nullopt;
            }
            options.run_for = std::chrono::duration<double>{seconds};
        } else {
            kiln::log::error("Unknown argument '{}'. Usage: taw [--run-for <seconds>]", arg);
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

    kiln::Keyboard keyboard;
    constexpr std::array kWatchedKeys{kiln::Key::Up, kiln::Key::Down, kiln::Key::Left, kiln::Key::Right,
                                      kiln::Key::R};

    // Temporary loop for Step 1: poll input at the planned 240 Hz tick rate.
    // Replaced by the fixed-timestep Application loop in Step 2.
    constexpr auto kTick = std::chrono::nanoseconds{1'000'000'000 / 240};
    const auto start = Clock::now();
    auto next_tick = start;

    while (!window->close_requested()) {
        kiln::pump_events(*window, keyboard);

        if (keyboard.pressed(kiln::Key::Escape)) {
            break;
        }
        for (const kiln::Key key : kWatchedKeys) {
            if (keyboard.pressed(key)) {
                kiln::log::info("Key {} pressed", kiln::key_name(key));
            }
            if (keyboard.released(key)) {
                kiln::log::info("Key {} released", kiln::key_name(key));
            }
        }
        if (window->consume_resized()) {
            const kiln::Extent2D size = window->pixel_size();
            kiln::log::info("Window resized to {}x{} pixels", size.width, size.height);
        }
        if (!window->minimized()) {
            // Warm wood-like placeholder color until Vulkan presents (Step 3).
            window->present_placeholder(0.45f, 0.30f, 0.18f);
        }
        if (options->run_for && Clock::now() - start >= *options->run_for) {
            break;
        }

        next_tick += kTick;
        std::this_thread::sleep_until(next_tick);
    }

    kiln::log::info("Shutting down");
    return 0;
}
