#pragma once

// The debug panel (F1, PLAN 10.3b): frame stats, the marble's state, and live tuning of the push, rolling, camera and
// sound numbers, drawn with Dear ImGui through kiln::DebugUi. In Debug and Release builds; tuning isn't saved (a value
// worth keeping goes into its constant by hand).

#include "level.hpp"
#include "marble.hpp"
#include "rumble.hpp"
#include "sounds.hpp"

#include <kiln/core/frame_stats.hpp>
#include <kiln/render/follow_camera.hpp>

#include <glm/vec3.hpp>

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace taw {

// What the panel shows this frame.
struct DebugReadout {
    kiln::FrameStats::Summary frame;               // the last second's frame stats
    std::span<const std::string_view> gpu_passes; // names of frame.gpu_pass_ms
    std::string_view level;
    glm::vec3 marble_position{0.0f};
    glm::vec3 marble_velocity{0.0f};
    bool grounded = false;
    std::uint32_t marble_seed = 0;
    double run_seconds = 0.0;
    std::uint32_t falls = 0;
    std::optional<std::uint32_t> checkpoint; // the respawn checkpoint's index, if one was reached
    bool flying = false;
};

// What the panel tunes, changed in place; the `..._defaults` are what the reset buttons put back.
struct DebugTunables {
    MarbleTuning* marble = nullptr;
    MarbleTuning marble_defaults; // the level's
    SoundTuning* sound = nullptr;
    RumbleTuning* rumble = nullptr;
    CollapseTuning* collapse = nullptr; // on a course whose track falls away
    CollapseTuning collapse_defaults;   // the level's
    kiln::FollowSettings* camera = nullptr;
    kiln::FollowSettings camera_defaults;
    bool* ambient_occlusion = nullptr;
    bool* hud = nullptr; // hidden for clean F12 shots
};

// Builds the panel's window: call between kiln::DebugUi::begin_frame() and end_frame().
void draw_debug_panel(const DebugReadout& readout, const DebugTunables& tunables);

} // namespace taw
