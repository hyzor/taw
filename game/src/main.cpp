#include "taw_game.hpp"

#include <kiln/core/build_info.hpp>
#include <kiln/core/game_loop.hpp>
#include <kiln/core/log.hpp>
#include <kiln/platform/keyboard.hpp>
#include <kiln/platform/platform.hpp>
#include <kiln/platform/window.hpp>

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
    constexpr std::string_view kUsage = "Usage: taw [--run-for <seconds>] [--max-fps <n, 0 = uncapped>]";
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

    // Until Vulkan presentation paces frames (Step 3), cap rendering at the display refresh rate.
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
    taw::TawGame game;
    kiln::run_game_loop(*window, keyboard, game, loop_config);

    kiln::log::info("Shutting down");
    return 0;
}
