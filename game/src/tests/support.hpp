#pragma once

// Shared by Taw's self tests: one file per topic, listed in self_test.cpp for `taw --self-test [topic]`.

#include "level.hpp"

#include <kiln/render/test_support.hpp>


#include <string_view>

namespace kiln {
class GpuContext;
class Window;
} // namespace kiln

namespace taw::tests {

using kiln::testing::Checker;

// A small level using every piece type and every ramp direction.
constexpr std::string_view kTestLevel = R"(
name = "Test"
[start]
position = [0, 0, 0]
[goal]                       # on the platform along X: a line spans the platform it is on
position = [10, 0.5, 0]
direction = "right"
[[platform]]
position = [0, 0, -1.75]
size = [3, 0.3, 6.5]
[[platform]]                 # along X: planks run along its longer side
position = [10, 0.5, 0]       # clear of the ramps, so the ramp checks below only see ramp vertices
size = [9.5, 0.2, 2]
[[ramp]]
position = [0, 0, -5]
width = 3
length = 4
rise = 1
[[ramp]]
position = [2, 0, 0]
width = 1.5
length = 2.5
rise = 0.5
thickness = 0.2
direction = "right"
[[ramp]]
position = [-2, 0, 0]
width = 1
length = 2
rise = 0.4
direction = "left"
[[ramp]]
position = [0, 0, 3]
width = 1
length = 2
rise = 0.4
direction = "back"
[[block]]
position = [0.6, 1, -10.8]
size = [0.8, 0.8, 0.8]
)";

[[nodiscard]] bool close(glm::vec3 a, glm::vec3 b, float tolerance);

// The sharp (unrounded) axis-aligned bounds of a collision shape.
[[nodiscard]] Bounds sharp_bounds(const CollisionShape& shape);

void run_tests(Checker& c);
void saves_tests(Checker& c);
void levels_tests(Checker& c);
void generator_tests(Checker& c);
void marble_tests(Checker& c);
void pieces_tests(Checker& c);
void collapse_tests(Checker& c);
void camera_tests(Checker& c);
void sounds_tests(Checker& c);
void shots_tests(Checker& c);
void glass_tests(const kiln::GpuContext& gpu, Checker& c);
void ui_tests(kiln::GpuContext& gpu, kiln::Window& window, Checker& c);
void game_tests(kiln::GpuContext& gpu, kiln::Window& window, Checker& c);
void controller_tests(kiln::GpuContext& gpu, kiln::Window& window, Checker& c);

} // namespace taw::tests
