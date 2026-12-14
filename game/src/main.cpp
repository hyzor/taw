#include "marble_look.hpp"
#include "self_test.hpp"
#include "taw_game.hpp"

#include <kiln/audio/self_test.hpp>
#include <kiln/core/build_info.hpp>
#include <kiln/core/game_loop.hpp>
#include <kiln/core/log.hpp>
#include <kiln/physics/physics.hpp>
#include <kiln/physics/self_test.hpp>
#include <kiln/platform/keyboard.hpp>
#include <kiln/platform/platform.hpp>
#include <kiln/platform/window.hpp>
#include <kiln/render/gpu_context.hpp>
#include <kiln/render/renderer.hpp>
#include <kiln/render/self_test.hpp>

#include <bit>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string_view>
#include <utility>

namespace {

struct Options {
    std::optional<std::chrono::duration<double>> run_for; // quit automatically; for agents and CI
    std::optional<std::uint32_t> max_fps;                 // override the frame cap; 0 = uncapped
    kiln::PresentMode present_mode = kiln::PresentMode::Mailbox;
    bool self_test = false; // run GPU self tests and exit
    kiln::ReflectionProbeDesc probe; // --probe-size / --probe-interval (PLAN 10.2i): compared without a rebuild
    taw::GameOptions game;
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
        "[--marble-seed <n>] [--level <file.toml>] [--playground] [--test-scene] [--fullscreen] [--self-test] "
        "[--benchmark] [--probe-size <64..512, power of two>] [--probe-interval <frames>]";
    Options options;
    // A cursor rather than a for-loop counter: options with a value consume the next argument too.
    std::size_t next = 1;
    while (next < args.size()) {
        const std::string_view arg = args[next++];
        const bool has_value = next < args.size();
        if (arg == "--run-for" && has_value) {
            const auto seconds = parse_number<double>(args[next++]);
            if (!seconds || *seconds <= 0.0) {
                kiln::log::error("Invalid --run-for value. {}", kUsage);
                return std::nullopt;
            }
            options.run_for = std::chrono::duration<double>{*seconds};
        } else if (arg == "--max-fps" && has_value) {
            options.max_fps = parse_number<std::uint32_t>(args[next++]);
            if (!options.max_fps) {
                kiln::log::error("Invalid --max-fps value. {}", kUsage);
                return std::nullopt;
            }
        } else if (arg == "--marble-seed" && has_value) {
            const auto seed = parse_number<std::uint32_t>(args[next++]);
            if (!seed || *seed > taw::kMaxMarbleSeed) {
                kiln::log::error("Invalid --marble-seed value (0 to {}). {}", taw::kMaxMarbleSeed, kUsage);
                return std::nullopt;
            }
            options.game.marble_seed = *seed;
        } else if (arg == "--level" && has_value) {
            options.game.level_path = args[next++];
        } else if (arg == "--playground") {
            options.game.shipped_level = "playground.toml";
        } else if (arg == "--test-scene") {
            options.game.test_scene = true;
        } else if (arg == "--fullscreen") {
            options.game.fullscreen = true;
        } else if (arg == "--self-test") {
            options.self_test = true;
        } else if (arg == "--benchmark") {
            options.game.benchmark = true;
        } else if (arg == "--probe-size" && has_value) {
            const auto size = parse_number<std::uint32_t>(args[next++]);
            if (!size || *size < 64 || *size > 512 || !std::has_single_bit(*size)) {
                kiln::log::error("Invalid --probe-size value. {}", kUsage);
                return std::nullopt;
            }
            options.probe.face_size = *size;
        } else if (arg == "--probe-interval" && has_value) {
            const auto interval = parse_number<std::uint32_t>(args[next++]);
            if (!interval || *interval < 1 || *interval > 60) {
                kiln::log::error("Invalid --probe-interval value (1 to 60). {}", kUsage);
                return std::nullopt;
            }
            options.probe.capture_interval_frames = *interval;
        } else if (arg == "--present-mode" && has_value) {
            const std::string_view mode = args[next++];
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
    // The benchmark level unless another one was asked for (--level, --playground).
    if (options.game.benchmark && options.game.shipped_level == taw::GameOptions{}.shipped_level) {
        options.game.shipped_level = "benchmark.toml";
    }
    return options;
}

} // namespace

// The catch-all is the process boundary: an allocation failure from the STL calls below (strings, paths)
// becomes a logged exit 1 instead of std::terminate. (clang-tidy's bugprone-exception-escape flags this on
// Windows, where the MSVC STL's throwing paths are visible to the analyzer; HANDBOOK F-037.)
int main(int argc, char** argv) try
{
    const auto options = parse_options(std::span{argv, static_cast<std::size_t>(argc)});
    if (!options) {
        return 2;
    }

    kiln::log::info("Taw {}", TAW_VERSION);
    kiln::log_build_info();

    // Jolt's process-wide setup, before anything that simulates (and destroyed after it).
    const kiln::physics::Runtime physics_runtime;

    auto platform = kiln::Platform::init({.name = "Taw", .version = TAW_VERSION, .identifier = "io.github.hyzor.taw"});
    if (!platform) {
        kiln::log::error("{}", platform.error());
        return 1;
    }

    auto window = kiln::Window::create(
        {.title = "Taw", .width = 1280, .height = 720, .fullscreen = options->game.fullscreen});
    if (!window) {
        kiln::log::error("{}", window.error());
        return 1;
    }

    auto gpu = kiln::GpuContext::create(*window, {.app_name = "Taw"});
    if (!gpu) {
        kiln::log::error("{}", gpu.error());
        return 1;
    }
    if (options->self_test) {
        // Both run even if Kiln's fail, so one run reports everything.
        const bool kiln_passed = kiln::run_render_self_test(**gpu);
        const bool physics_passed = kiln::physics::run_physics_self_test();
        const bool audio_passed = kiln::run_audio_self_test();
        const bool taw_passed = taw::run_game_self_test(**gpu);
        return kiln_passed && physics_passed && audio_passed && taw_passed ? 0 : 1;
    }

    // Without a writable preference directory the game still runs; pipelines are just compiled every time.
    std::filesystem::path pipeline_cache_path;
    if (auto prefs = kiln::pref_path("Taw"); prefs) {
        pipeline_cache_path = *prefs / "pipeline_cache.bin";
    } else {
        kiln::log::warn("{}; the pipeline cache won't be saved", prefs.error());
    }
    auto renderer = kiln::Renderer::create(
        **gpu, *window,
        {.present_mode = options->present_mode,
         .pipeline_cache_path = std::move(pipeline_cache_path),
         .reflection_probe = options->probe});
    if (!renderer) {
        kiln::log::error("{}", renderer.error());
        return 1;
    }

    (*gpu)->log_memory_usage();

    // Mailbox and immediate presentation don't throttle rendering, so cap it at the display refresh rate by
    // default (--max-fps 0 to measure uncapped). Ticks keep their own 240 Hz schedule either way.
    const float refresh = window->display_refresh_rate();
    const auto default_fps = static_cast<std::uint32_t>(refresh > 0.0f ? std::lround(refresh) : 60);
    // A benchmark measures uncapped unless --max-fps says otherwise.
    const std::uint32_t fps_cap = options->game.benchmark ? 0 : default_fps;
    const kiln::LoopConfig loop_config{
        .tick_rate = 240,
        .max_frame_rate = options->max_fps.value_or(fps_cap),
        .run_for = options->run_for,
    };
    kiln::log::info("Loop: {} Hz simulation, frame cap {}", loop_config.tick_rate,
                    loop_config.max_frame_rate > 0 ? std::to_string(loop_config.max_frame_rate) + " fps" : "off");

    kiln::Keyboard keyboard;
    taw::TawGame game{**renderer, *window, options->game};
    if (auto loaded = game.load(); !loaded) {
        kiln::log::error("Loading failed: {}", loaded.error());
        return 1;
    }
    kiln::run_game_loop(*window, keyboard, game, loop_config);

    kiln::log::info("Shutting down");
    if (game.benchmark_incomplete()) {
        // No table was logged: a script reading the results must not take this run for a finished one.
        kiln::log::error("Benchmark: stopped before every view was measured; no results");
        return 1;
    }
    return (*renderer)->failed() ? 1 : 0;
} catch (...) {
    kiln::log::error("Unhandled exception; exiting");
    return 1;
}
