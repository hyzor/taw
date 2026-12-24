#include "course_driver.hpp"
#include "marble_look.hpp"
#include "self_test.hpp"
#include "level.hpp"
#include "taw_game.hpp"

#include <kiln/audio/self_test.hpp>
#include <kiln/core/build_info.hpp>
#include <kiln/debug_ui/self_test.hpp>
#include <kiln/core/game_loop.hpp>
#include <kiln/core/log.hpp>
#include <kiln/physics/physics.hpp>
#include <kiln/physics/self_test.hpp>
#include <kiln/platform/gamepad.hpp>
#include <kiln/platform/keyboard.hpp>
#include <kiln/platform/platform.hpp>
#include <kiln/platform/self_test.hpp>
#include <kiln/platform/window.hpp>
#include <kiln/render/gpu_context.hpp>
#include <kiln/render/renderer.hpp>
#include <kiln/render/self_test.hpp>

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include <bit>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <utility>

namespace {

struct Options {
    std::optional<std::chrono::duration<double>> run_for; // quit automatically; for agents and CI
    std::optional<std::uint32_t> max_fps;                 // override the frame cap; 0 = uncapped
    // --present-mode; unset: FIFO (vsync, even frame pacing; HANDBOOK A-089), mailbox for --benchmark (uncapped).
    std::optional<kiln::PresentMode> present_mode;
    bool self_test = false; // run GPU self tests and exit
    std::optional<std::uint32_t> generator_sweep; // --generator-sweep: drive this many generated courses and exit
    // --probe-size / --probe-interval (PLAN 10.2i): compared without a rebuild. Every 3rd frame by default: the
    // benchmark puts it at 0.43-0.50 ms against 1.28-1.46 ms every frame, with no visible lag (PLAN 10.2g, F-052).
    kiln::ReflectionProbeDesc probe{.capture_interval_frames = 3};
    std::uint32_t taa_samples = kiln::RendererDesc{}.taa_samples; // --samples (PLAN 10.2k): 1 = TAA off
    glm::uvec2 window_size{1280, 720}; // --size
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

// "x,y,z" (metres, as in a level's vec3s).
std::optional<glm::vec3> parse_vec3(std::string_view text)
{
    glm::vec3 v{0.0f};
    for (int i = 0; i < 3; ++i) {
        const std::size_t comma = i < 2 ? text.find(',') : text.size();
        if (comma == std::string_view::npos) {
            return std::nullopt;
        }
        const auto value = parse_number<float>(text.substr(0, comma));
        if (!value || !std::isfinite(*value)) {
            return std::nullopt;
        }
        v[i] = *value;
        text.remove_prefix(i < 2 ? comma + 1 : comma);
    }
    return v;
}

// "<width>x<height>" in pixels, 320x180 to 7680x4320.
std::optional<glm::uvec2> parse_size(std::string_view text)
{
    const std::size_t cross = text.find('x');
    if (cross == std::string_view::npos) {
        return std::nullopt;
    }
    const auto width = parse_number<std::uint32_t>(text.substr(0, cross));
    const auto height = parse_number<std::uint32_t>(text.substr(cross + 1));
    if (!width || !height || *width < 320 || *width > 7680 || *height < 180 || *height > 4320) {
        return std::nullopt;
    }
    return glm::uvec2{*width, *height};
}

std::optional<Options> parse_options(std::span<char*> args)
{
    constexpr std::string_view kUsage =
        "Usage: taw [--run-for <seconds>] [--max-fps <n, 0 = uncapped>] [--present-mode mailbox|fifo|immediate] "
        "[--marble-seed <n>] [--level <file.toml>] [--playground] [--test-scene] [--fullscreen] [--debug-menu] [--self-test] "
        "[--benchmark] [--probe-size <64..512, power of two>] [--probe-interval <frames>] [--samples <1..16>] [--no-occlusion] "
        "[--screenshots] [--view <name>] [--screenshot --camera <x,y,z> --target <x,y,z> [--marble <x,y,z>] [--at <seconds>]] "
        "[--generate <seed>] [--difficulty <1..5>] [--length short|medium|long] [--generator-sweep <n>] "
        "[--ui hud|finish|finish-creator|finish-slow|finish-pad|menu] [--shots <directory>] [--size <width>x<height>]";
    Options options;
    // --screenshot's pose, checked once all arguments are read.
    std::optional<glm::vec3> camera;
    std::optional<glm::vec3> target;
    std::optional<glm::vec3> marble;
    std::optional<double> at;
    bool screenshot = false;
    // A cursor rather than a for-loop counter: options with a value consume the next argument too.
    std::size_t next = 1;
    const auto vec3_option = [&](std::string_view name, std::optional<glm::vec3>& out) {
        out = parse_vec3(args[next++]);
        if (!out) {
            kiln::log::error("Invalid {} value (x,y,z in metres). {}", name, kUsage);
        }
        return out.has_value();
    };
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
        } else if (arg == "--generate" && has_value) {
            const auto seed = parse_number<std::uint32_t>(args[next++]);
            if (!seed) {
                kiln::log::error("Invalid --generate value (a seed, 0 to 4294967295). {}", kUsage);
                return std::nullopt;
            }
            options.game.recipe.seed = *seed;
            options.game.generate = true;
        } else if (arg == "--difficulty" && has_value) {
            const auto difficulty = parse_number<std::uint8_t>(args[next++]);
            if (!difficulty || *difficulty < 1 || *difficulty > taw::kMaxCourseDifficulty) {
                kiln::log::error("Invalid --difficulty value (1 to {}). {}", taw::kMaxCourseDifficulty, kUsage);
                return std::nullopt;
            }
            options.game.recipe.difficulty = *difficulty;
        } else if (arg == "--length" && has_value) {
            const auto length = taw::parse_length(args[next++]);
            if (!length) {
                kiln::log::error("Invalid --length value. {}", kUsage);
                return std::nullopt;
            }
            options.game.recipe.length = *length;
        } else if (arg == "--generator-sweep" && has_value) {
            options.generator_sweep = parse_number<std::uint32_t>(args[next++]);
            if (!options.generator_sweep || *options.generator_sweep < 1 || *options.generator_sweep > 1'000'000) {
                kiln::log::error("Invalid --generator-sweep value (1 to 1000000 courses). {}", kUsage);
                return std::nullopt;
            }
        } else if (arg == "--playground") {
            options.game.shipped_level = "playground.toml";
        } else if (arg == "--test-scene") {
            options.game.test_scene = true;
        } else if (arg == "--fullscreen") {
            options.game.fullscreen = true;
        } else if (arg == "--debug-menu") {
            options.game.debug_menu = true;
        } else if (arg == "--self-test") {
            options.self_test = true;
        } else if (arg == "--benchmark") {
            options.game.benchmark = true;
        } else if (arg == "--screenshots") {
            options.game.screenshots = true;
        } else if (arg == "--screenshot") {
            screenshot = true;
        } else if (arg == "--view" && has_value) {
            options.game.only_view = args[next++];
        } else if (arg == "--shots" && has_value) {
            options.game.shots_root = args[next++];
        } else if (arg == "--ui" && has_value) {
            options.game.ui_preview = taw::parse_ui_preview(args[next++]);
            if (!options.game.ui_preview) {
                kiln::log::error("Invalid --ui value. {}", kUsage);
                return std::nullopt;
            }
        } else if (arg == "--size" && has_value) {
            const auto size = parse_size(args[next++]);
            if (!size) {
                kiln::log::error("Invalid --size value (320x180 to 7680x4320). {}", kUsage);
                return std::nullopt;
            }
            options.window_size = *size;
        } else if (arg == "--camera" && has_value) {
            if (!vec3_option(arg, camera)) {
                return std::nullopt;
            }
        } else if (arg == "--target" && has_value) {
            if (!vec3_option(arg, target)) {
                return std::nullopt;
            }
        } else if (arg == "--marble" && has_value) {
            if (!vec3_option(arg, marble)) {
                return std::nullopt;
            }
        } else if (arg == "--at" && has_value) {
            at = parse_number<double>(args[next++]);
            if (!at || !std::isfinite(*at) || *at <= 0.0 || *at > 60.0) {
                kiln::log::error("Invalid --at value (seconds, above 0 and at most 60). {}", kUsage);
                return std::nullopt;
            }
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
        } else if (arg == "--no-occlusion") {
            options.game.ambient_occlusion = false;
        } else if (arg == "--samples" && has_value) {
            const auto samples = parse_number<std::uint32_t>(args[next++]);
            if (!samples || *samples < 1 || *samples > kiln::kMaxTemporalSamples) {
                kiln::log::error("Invalid --samples value (1 to {}, 1 = no temporal anti-aliasing). {}",
                                 kiln::kMaxTemporalSamples, kUsage);
                return std::nullopt;
            }
            options.taa_samples = *samples;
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
    if (screenshot) {
        if (!camera || !target) {
            kiln::log::error("--screenshot needs --camera and --target. {}", kUsage);
            return std::nullopt;
        }
        if (auto direction = taw::check_view_direction(*camera, *target); !direction) {
            kiln::log::error("--screenshot: the view's {}", direction.error());
            return std::nullopt;
        }
        options.game.shot = taw::ShotRequest{.camera = *camera, .target = *target, .marble = marble,
                                             .at = at.value_or(1.0)};
        options.game.screenshots = true;
    } else if (camera || target || marble || at) {
        kiln::log::error("--camera, --target, --marble and --at go with --screenshot. {}", kUsage);
        return std::nullopt;
    }
    if (options.game.generate && (!options.game.level_path.empty() || options.game.test_scene ||
                                  options.game.shipped_level != taw::GameOptions{}.shipped_level)) {
        kiln::log::error("--generate makes the level; it doesn't go with --level, --playground or --test-scene. {}",
                         kUsage);
        return std::nullopt;
    }
    if (options.generator_sweep && options.self_test) {
        kiln::log::error("--generator-sweep and --self-test are separate runs. {}", kUsage);
        return std::nullopt;
    }
    if (options.game.ui_preview && !options.game.screenshots && !options.game.benchmark) {
        kiln::log::error("--ui goes with --screenshot, --screenshots or --benchmark. {}", kUsage);
        return std::nullopt;
    }
    if (options.game.benchmark && options.game.screenshots) {
        kiln::log::error("--benchmark already saves a screenshot per view; use it or --screenshots/--screenshot. {}",
                         kUsage);
        return std::nullopt;
    }
    if (!options.game.only_view.empty() && (screenshot || !(options.game.benchmark || options.game.screenshots))) {
        kiln::log::error("--view picks one of a level's views for --benchmark or --screenshots. {}", kUsage);
        return std::nullopt;
    }
    // The benchmark level for a run of fixed views unless another one was asked for (--level, --playground).
    const bool fixed_views = options.game.benchmark || (options.game.screenshots && !screenshot);
    if (fixed_views && options.game.shipped_level == taw::GameOptions{}.shipped_level) {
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
    if (options->generator_sweep) {
        return taw::sweep_courses(1, *options->generator_sweep) ? 0 : 1; // needs no window or GPU
    }

    auto platform = kiln::Platform::init({.name = "Taw", .version = TAW_VERSION, .identifier = "io.github.hyzor.taw"});
    if (!platform) {
        kiln::log::error("{}", platform.error());
        return 1;
    }

    auto window = kiln::Window::create(
        {.title = "Taw", .width = options->window_size.x, .height = options->window_size.y,
         .fullscreen = options->game.fullscreen});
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
        const bool platform_passed = kiln::run_platform_self_test(*window);
        const bool audio_passed = kiln::run_audio_self_test();
        const bool taw_passed = taw::run_game_self_test(**gpu);
        const bool presentation_passed = kiln::run_presentation_self_test(**gpu, *window);
        const bool debug_ui_passed = kiln::run_debug_ui_self_test(**gpu, *window);
        const bool ui_passed = taw::run_ui_self_test(**gpu, *window);
        return kiln_passed && physics_passed && platform_passed && audio_passed && taw_passed && presentation_passed && debug_ui_passed &&
                       ui_passed
                   ? 0
                   : 1;
    }

    // Without a writable preference directory the game still runs; pipelines are just compiled every time.
    std::filesystem::path pipeline_cache_path;
    if (auto prefs = kiln::pref_path("Taw"); prefs) {
        pipeline_cache_path = *prefs / "pipeline_cache.bin";
    } else {
        kiln::log::warn("{}; the pipeline cache won't be saved", prefs.error());
    }
    // A benchmark measures how fast frames render, which FIFO would hold to the refresh rate.
    const kiln::PresentMode present_mode =
        options->present_mode.value_or(options->game.benchmark ? kiln::PresentMode::Mailbox : kiln::PresentMode::Fifo);
    auto renderer = kiln::Renderer::create(
        **gpu, *window,
        {.present_mode = present_mode,
         .pipeline_cache_path = std::move(pipeline_cache_path),
         .reflection_probe = options->probe,
         .taa_samples = options->taa_samples});
    if (!renderer) {
        kiln::log::error("{}", renderer.error());
        return 1;
    }

    (*gpu)->log_memory_usage();

    // FIFO throttles rendering to the display itself, so it runs without a frame cap: a sleep-timed cap at the
    // refresh rate drifts against vblank and judders (A-089). Mailbox and immediate don't throttle, so they are
    // capped at the display refresh rate by default (--max-fps 0 to measure uncapped). The cap follows the mode
    // the swapchain actually got (mailbox falls back to FIFO where unsupported). Ticks keep their own 240 Hz
    // schedule either way.
    const float refresh = window->display_refresh_rate();
    const auto default_fps = static_cast<std::uint32_t>(refresh > 0.0f ? std::lround(refresh) : 60);
    const bool vsynced = (*renderer)->swapchain().present_mode() == kiln::PresentMode::Fifo;
    // A benchmark measures uncapped unless --max-fps says otherwise.
    const std::uint32_t fps_cap = options->game.benchmark || vsynced ? 0 : default_fps;
    const kiln::LoopConfig loop_config{
        .tick_rate = 240,
        .max_frame_rate = options->max_fps.value_or(fps_cap),
        .run_for = options->run_for,
    };
    kiln::log::info("Loop: {} Hz simulation, frame cap {}", loop_config.tick_rate,
                    loop_config.max_frame_rate > 0 ? std::to_string(loop_config.max_frame_rate) + " fps" : "off");

    kiln::Keyboard keyboard;
    // A benchmark or screenshot run takes no input, so it starts no controller support. Without it (no permission, no
    // driver) the keyboard still plays.
    std::unique_ptr<kiln::Gamepad> gamepad;
    if (!options->game.benchmark && !options->game.screenshots) {
        if (auto created = kiln::Gamepad::create(); created) {
            gamepad = std::move(*created);
        } else {
            kiln::log::warn("{}; playing without controllers", created.error());
        }
    }
    taw::TawGame game{**renderer, *window, options->game};
    if (auto loaded = game.load(); !loaded) {
        kiln::log::error("Loading failed: {}", loaded.error());
        return 1;
    }
    kiln::run_game_loop(*window, keyboard, gamepad.get(), game, loop_config);

    kiln::log::info("Shutting down");
    if (game.view_run_failed()) {
        // A script reading the results or images must not take this run for a complete one.
        kiln::log::error("{}: stopped before every view was done, or an image is missing",
                         options->game.benchmark ? "Benchmark" : "Screenshots");
        return 1;
    }
    // An image frame_ready() took for a frame that never came (the loop quit first) is given back here, not only in
    // the destructor, so a failed release reaches the exit code (A-018).
    (*renderer)->drop_held_images();
    (*renderer)->wait_idle(); // likewise a GPU that hung in the last frames (HANDBOOK F-057)
    return (*renderer)->failed() ? 1 : 0;
} catch (...) {
    kiln::log::error("Unhandled exception; exiting");
    return 1;
}
