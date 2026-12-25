#include "tests/self_test.hpp"

#include "tests/support.hpp"

#include <kiln/audio/self_test.hpp>
#include <kiln/core/log.hpp>
#include <kiln/debug_ui/self_test.hpp>
#include <kiln/physics/self_test.hpp>
#include <kiln/platform/self_test.hpp>
#include <kiln/render/gpu_context.hpp>
#include <kiln/render/self_test.hpp>

#include <chrono>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace taw {

bool run_self_tests(kiln::GpuContext& gpu, kiln::Window& window, std::string_view wanted)
{
    using namespace tests;
    struct Topic {
        std::string_view name;
        std::function<bool()> run;
    };
    std::vector<Topic> topics;
    const auto add = [&](std::string_view name, std::function<void(Checker&)> run) {
        topics.push_back({.name = name, .run = [run = std::move(run)] {
                              Checker c;
                              run(c);
                              return c.failures() == 0;
                          }});
    };
    for (const kiln::RenderTopic& topic : kiln::render_test_topics()) {
        add(topic.name, [&gpu, run = topic.run](Checker& c) { run(gpu, c); });
    }
    topics.push_back({.name = "physics", .run = kiln::physics::run_physics_self_test});
    topics.push_back({.name = "platform", .run = [&window] { return kiln::run_platform_self_test(window); }});
    topics.push_back({.name = "audio", .run = kiln::run_audio_self_test});
    add("run", run_tests);
    add("saves", saves_tests);
    add("levels", levels_tests);
    add("generator", generator_tests);
    add("marble", marble_tests);
    add("pieces", pieces_tests);
    add("camera", camera_tests);
    add("sounds", sounds_tests);
    add("shots", shots_tests);
    add("glass", [&gpu](Checker& c) { glass_tests(gpu, c); });
    topics.push_back({.name = "presentation", .run = [&] { return kiln::run_presentation_self_test(gpu, window); }});
    topics.push_back({.name = "debug-ui", .run = [&] { return kiln::run_debug_ui_self_test(gpu, window); }});
    add("ui", [&](Checker& c) { ui_tests(gpu, window, c); });
    add("game", [&](Checker& c) { game_tests(gpu, window, c); });
    add("controller", [&](Checker& c) { controller_tests(gpu, window, c); });

    std::string names;
    std::string failed;
    bool found = false;
    for (const Topic& topic : topics) {
        names.append(names.empty() ? "" : ", ").append(topic.name);
        if (!wanted.empty() && topic.name != wanted) {
            continue;
        }
        found = true;
        const auto start = std::chrono::steady_clock::now();
        const bool passed = topic.run();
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

} // namespace taw
