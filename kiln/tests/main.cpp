// kiln-tests [topic]: Kiln's self tests on the real device (or lavapipe), all of them or one topic. Exits with 0 when
// every check passed.

#include "topics.hpp"

#include "kiln/core/build_info.hpp"
#include "kiln/core/log.hpp"
#include "kiln/physics/physics.hpp"
#include "kiln/platform/platform.hpp"
#include "kiln/platform/window.hpp"
#include "kiln/render/gpu_context.hpp"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <exception>
#include <span>
#include <string>
#include <string_view>

namespace {

struct Topic {
    std::string_view name;
    bool (*run)(kiln::GpuContext& gpu, kiln::Window& window);
};

template <void (*Tests)(const kiln::GpuContext&, kiln::testing::Checker&)>
bool render_topic(kiln::GpuContext& gpu, kiln::Window& /*window*/)
{
    kiln::testing::Checker c;
    Tests(gpu, c);
    return c.failures() == 0;
}

constexpr std::array kTopics{
    Topic{.name = "core", .run = render_topic<kiln::render_tests::core_tests>},
    Topic{.name = "gpu", .run = render_topic<kiln::render_tests::gpu_tests>},
    Topic{.name = "meshes", .run = render_topic<kiln::render_tests::meshes_tests>},
    Topic{.name = "camera", .run = render_topic<kiln::render_tests::camera_tests>},
    Topic{.name = "taa", .run = render_topic<kiln::render_tests::taa_tests>},
    Topic{.name = "motion", .run = render_topic<kiln::render_tests::motion_tests>},
    Topic{.name = "sky", .run = render_topic<kiln::render_tests::sky_tests>},
    Topic{.name = "environment", .run = render_topic<kiln::render_tests::environment_tests>},
    Topic{.name = "materials", .run = render_topic<kiln::render_tests::materials_tests>},
    Topic{.name = "reflections", .run = render_topic<kiln::render_tests::reflections_tests>},
    Topic{.name = "shadows", .run = render_topic<kiln::render_tests::shadows_tests>},
    Topic{.name = "physics",
          .run = [](kiln::GpuContext&, kiln::Window&) { return kiln::physics::run_physics_self_test(); }},
    Topic{.name = "platform",
          .run = [](kiln::GpuContext&, kiln::Window& window) { return kiln::run_platform_self_test(window); }},
    Topic{.name = "audio", .run = [](kiln::GpuContext&, kiln::Window&) { return kiln::run_audio_self_test(); }},
    Topic{.name = "particles", .run = kiln::run_particles_self_test},
    Topic{.name = "presentation", .run = kiln::run_presentation_self_test},
    Topic{.name = "debug-ui", .run = kiln::run_debug_ui_self_test},
};

bool run_topics(kiln::GpuContext& gpu, kiln::Window& window, std::string_view wanted)
{
    std::string names;
    std::string failed;
    bool found = false;
    for (const Topic& topic : kTopics) {
        names.append(names.empty() ? "" : ", ").append(topic.name);
        if (!wanted.empty() && topic.name != wanted) {
            continue;
        }
        found = true;
        const auto start = std::chrono::steady_clock::now();
        const bool passed = topic.run(gpu, window);
        kiln::log::info("Self test topic '{}': {} in {:.2f} s", topic.name, passed ? "passed" : "FAILED",
                        std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
        if (!passed) {
            failed.append(failed.empty() ? "" : ", ").append(topic.name);
        }
    }
    // All test resources are destroyed by now; the allocation count should be back to where it started.
    gpu.log_memory_usage();
    if (!found) {
        kiln::log::error("Self test: no topic '{}'; there are: {}", wanted, names);
        return false;
    }
    if (!failed.empty()) {
        kiln::log::error("Self test: checks failed in: {}", failed);
        return false;
    }
    kiln::log::info("Self test: all checks passed");
    return true;
}

} // namespace

// The catch-all is the process boundary: an allocation failure becomes an exit code instead of std::terminate.
int main(int argc, char** argv) try
{
    const std::span args{argv, static_cast<std::size_t>(argc)};
    if (args.size() > 2) {
        kiln::log::error("usage: kiln-tests [topic]");
        return 2;
    }
    kiln::log_build_info();

    // Jolt's process-wide setup, before anything that simulates (and destroyed after it).
    const kiln::physics::Runtime physics_runtime;

    auto platform =
        kiln::Platform::init({.name = "Kiln tests", .version = "0", .identifier = "io.github.hyzor.kiln.tests"});
    if (!platform) {
        kiln::log::error("{}", platform.error());
        return 1;
    }
    auto window = kiln::Window::create({.title = "Kiln tests", .width = 1280, .height = 720});
    if (!window) {
        kiln::log::error("{}", window.error());
        return 1;
    }
    auto gpu = kiln::GpuContext::create(*window, {.app_name = "Kiln tests"});
    if (!gpu) {
        kiln::log::error("{}", gpu.error());
        return 1;
    }
    return run_topics(**gpu, *window, args.size() == 2 ? args[1] : "") ? 0 : 1;
} catch (const std::exception& e) {
    std::fputs(e.what(), stderr);
    return 1;
} catch (...) {
    return 1;
}
