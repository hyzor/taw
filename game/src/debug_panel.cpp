#include "debug_panel.hpp"

#include <imgui.h>

#include <glm/geometric.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <glm/vec2.hpp>

#include <array>
#include <cstddef>
#include <format>
#include <limits>

namespace taw {
namespace {

// printf-style text takes floats as doubles: converted explicitly (-Wdouble-promotion).
double f64(float value) noexcept
{
    return static_cast<double>(value);
}

// A slider with a reset-to-default button on its line, so a value tried can be put back exactly.
void tune(const char* label, float& value, float default_value, float min, float max, const char* format)
{
    ImGui::PushID(label);
    if (ImGui::SmallButton("reset")) {
        value = default_value;
    }
    ImGui::SameLine();
    ImGui::SliderFloat(label, &value, min, max, format, ImGuiSliderFlags_AlwaysClamp);
    ImGui::PopID();
}

void frame_section(const DebugReadout& r)
{
    const kiln::FrameStats::Summary& f = r.frame;
    ImGui::Text("%5.1f fps   frame %5.2f ms (max %5.2f)", f.fps, f.frame_avg_ms, f.frame_max_ms);
    ImGui::Text("CPU %6.3f ms (max %6.3f)   GPU %6.3f ms (max %6.3f)", f.work_avg_ms, f.work_max_ms, f.gpu_avg_ms,
                f.gpu_max_ms);
    for (std::size_t i = 0; i < r.gpu_passes.size() && i < f.gpu_pass_ms.size(); ++i) {
        std::array<char, 64> line{};
        const auto result = std::format_to_n(line.data(), line.size(), "  {:<12} {:6.3f} ms", r.gpu_passes[i],
                                             f.gpu_pass_ms[i]);
        ImGui::TextUnformatted(line.data(), result.out);
    }
    ImGui::Text("%4.0f ticks/s   input gap max %5.2f ms", f.ticks_per_second, f.input_gap_max_ms);
}

void marble_section(const DebugReadout& r)
{
    const glm::vec3& p = r.marble_position;
    const glm::vec3& v = r.marble_velocity;
    std::array<char, 160> title{};
    const auto title_end =
        std::format_to_n(title.data(), title.size(), "Level '{}'{}", r.level, r.flying ? "   (fly camera)" : "").out;
    ImGui::TextUnformatted(title.data(), title_end);
    ImGui::Text("Position (%7.2f, %7.2f, %7.2f)", f64(p.x), f64(p.y), f64(p.z));
    ImGui::Text("Speed %6.2f m/s (%6.2f across, %6.2f up)   %s", f64(glm::length(v)),
                f64(glm::length(glm::vec2{v.x, v.z})), f64(v.y), r.grounded ? "on the ground" : "in the air");
    ImGui::Text("Seed %8u", r.marble_seed);
    if (r.checkpoint) {
        ImGui::Text("Run %7.2f s, %3u fall(s), checkpoint %3u", r.run_seconds, r.falls, *r.checkpoint + 1);
    } else {
        ImGui::Text("Run %7.2f s, %3u fall(s)", r.run_seconds, r.falls);
    }
}

void marble_tuning(MarbleTuning& m, const MarbleTuning& d)
{
    tune("push (m/s^2)", m.push_acceleration, d.push_acceleration, 0.5f, 10.0f, "%.2f");
    tune("push top speed (m/s)", m.push_top_speed, d.push_top_speed, 1.0f, 20.0f, "%.1f");
    tune("assist (m/s^2)", m.assist_acceleration, d.assist_acceleration, 0.0f, 4.0f, "%.2f");
    tune("reverse brake (m/s^2)", m.reverse_acceleration, d.reverse_acceleration, 0.0f, 8.0f, "%.2f");
    tune("cornering (m/s^2)", m.cornering, d.cornering, 0.0f, 12.0f, "%.2f");
    tune("jump height (m, 0 = off)", m.jump_height, d.jump_height, 0.0f, 1.0f, "%.2f");
    tune("bumper kick (times)", m.bumper_kick, d.bumper_kick, 0.2f, 2.0f, "%.2f");
    tune("disk drag (times)", m.disk_drag, d.disk_drag, 0.0f, 3.0f, "%.2f");
    tune("rolling resistance (m/s^2)", m.rolling_resistance, d.rolling_resistance, 0.0f, 2.0f, "%.3f");
    tune("rolling drag (1/s)", m.rolling_drag, d.rolling_drag, 0.0f, 1.0f, "%.3f");
    tune("release brake (m/s^2)", m.brake_resistance, d.brake_resistance, 0.0f, 4.0f, "%.2f");
    tune("release brake drag (1/s)", m.brake_drag, d.brake_drag, 0.0f, 2.0f, "%.2f");
}

void camera_tuning(kiln::FollowSettings& c, const kiln::FollowSettings& d)
{
    ImGui::PushID("camera");
    if (ImGui::SmallButton("reset all")) {
        c = d;
    }
    ImGui::PopID();
    ImGui::SliderAngle("pitch", &c.pitch, -80.0f, 0.0f);
    ImGui::SliderFloat2("offset up, back (m)", glm::value_ptr(c.offset) + 1, 0.0f, 15.0f, "%.2f");
    tune("horizontal stiffness (1/s)", c.horizontal_stiffness, d.horizontal_stiffness, 0.5f, 30.0f, "%.1f");
    tune("vertical stiffness (1/s)", c.vertical_stiffness, d.vertical_stiffness, 0.5f, 30.0f, "%.1f");
    tune("lead time (s)", c.lead_time, d.lead_time, 0.0f, 1.0f, "%.2f");
    tune("max lead (m)", c.max_lead, d.max_lead, 0.0f, 5.0f, "%.2f");
    tune("backing-up speed (m/s)", c.back_speed, d.back_speed, 0.0f, 5.0f, "%.2f");
    ImGui::SliderAngle("backing-up pitch", &c.back_pitch, -80.0f, 0.0f);
    ImGui::SliderFloat2("backing-up offset up, back (m)", glm::value_ptr(c.back_offset) + 1, 0.0f, 15.0f, "%.2f");
    tune("backing-up stiffness (1/s)", c.back_stiffness, d.back_stiffness, 0.5f, 10.0f, "%.1f");
    tune("velocity smoothing (1/s)", c.velocity_smoothing, d.velocity_smoothing, 0.0f, 20.0f, "%.1f");
}

void sound_tuning(SoundTuning& s)
{
    const SoundTuning d;
    tune("rolling on wood loudest", s.wood.max_gain, d.wood.max_gain, 0.0f, 1.0f, "%.2f");
    tune("rolling on wood brightness", s.wood.brightness, d.wood.brightness, 0.25f, 4.0f, "%.2f");
    tune("rolling on wood speeding up", s.wood.speeding, d.wood.speeding, 0.0f, 2.0f, "%.2f");
    tune("rolling on wood swell per turn", s.wood.turn_swell, d.wood.turn_swell, 0.0f, 1.0f, "%.2f");
    tune("rolling on steel loudest", s.steel.max_gain, d.steel.max_gain, 0.0f, 1.0f, "%.2f");
    tune("rolling on steel brightness", s.steel.brightness, d.steel.brightness, 0.25f, 4.0f, "%.2f");
    tune("rolling on steel speeding up", s.steel.speeding, d.steel.speeding, 0.0f, 2.0f, "%.2f");
    tune("rolling on steel swell per turn", s.steel.turn_swell, d.steel.turn_swell, 0.0f, 1.0f, "%.2f");
    tune("rolling on steel tie pulse", s.rolling_tie_pulse, d.rolling_tie_pulse, 0.0f, 1.5f, "%.2f");
    tune("wood knock", s.wood_knock_gain, d.wood_knock_gain, 0.0f, 2.0f, "%.2f");
    tune("steel knock", s.steel_knock_gain, d.steel_knock_gain, 0.0f, 2.0f, "%.2f");
    tune("brass bumper", s.brass_knock_gain, d.brass_knock_gain, 0.0f, 1.0f, "%.2f");
    tune("checkpoint", s.checkpoint_gain, d.checkpoint_gain, 0.0f, 2.0f, "%.2f");
    tune("finish", s.finish_gain, d.finish_gain, 0.0f, 2.0f, "%.2f");
    tune("spinners", s.spinner_gain, d.spinner_gain, 0.0f, 1.0f, "%.2f");
    tune("spinners swell per arm", s.spinner_swell, d.spinner_swell, 0.0f, 1.0f, "%.2f");
    tune("disks", s.disk_gain, d.disk_gain, 0.0f, 1.0f, "%.2f");
    tune("moving blocks", s.block_gain, d.block_gain, 0.0f, 1.0f, "%.2f");
    tune("lifts and shuttles", s.deck_gain, d.deck_gain, 0.0f, 1.0f, "%.2f");
    tune("falling track", s.crack_gain, d.crack_gain, 0.0f, 2.0f, "%.2f");
    tune("falling rails", s.rail_gain, d.rail_gain, 0.0f, 2.0f, "%.2f");
    tune("wind", s.wind_gain, d.wind_gain, 0.0f, 0.5f, "%.3f");
    tune("creaking wood", s.creak_gain, d.creak_gain, 0.0f, 1.0f, "%.2f");
}

void rumble_tuning(RumbleTuning& r)
{
    const RumbleTuning d;
    tune("hits and landings", r.impact, d.impact, 0.0f, 2.0f, "%.2f");
}

} // namespace

void draw_debug_panel(const DebugReadout& readout, const DebugTunables& tunables)
{
    const ImGuiStyle& style = ImGui::GetStyle();
    const float pad = style.WindowPadding.x;
    // Fixed width: an auto-resizing window changes width every frame as the readouts' digits change, which flickers the
    // panel sideways while the marble rolls. The width fits the longest slider row at this scale.
    const float width = 520.0f * style.FontScaleMain;
    ImGui::SetNextWindowPos(ImVec2{pad, pad}, ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSizeConstraints(ImVec2{width, 0.0f}, ImVec2{width, std::numeric_limits<float>::max()});
    ImGui::SetNextWindowBgAlpha(0.85f);
    if (!ImGui::Begin("Taw debug (F1)", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::End();
        return;
    }
    if (ImGui::CollapsingHeader("Frame", ImGuiTreeNodeFlags_DefaultOpen)) {
        frame_section(readout);
    }
    if (ImGui::CollapsingHeader("Marble", ImGuiTreeNodeFlags_DefaultOpen)) {
        marble_section(readout);
    }
    ImGui::SeparatorText("Tuning (not saved)");
    if (tunables.marble != nullptr && ImGui::CollapsingHeader("Push and rolling")) {
        marble_tuning(*tunables.marble, tunables.marble_defaults);
    }
    if (tunables.collapse != nullptr && ImGui::CollapsingHeader("Falling track", ImGuiTreeNodeFlags_DefaultOpen)) {
        tune("pace", tunables.collapse->pace, tunables.collapse_defaults.pace, 0.1f, 3.0f, "%.2f");
        tune("head start (s)", tunables.collapse->head_start, tunables.collapse_defaults.head_start, 0.0f, 10.0f, "%.1f");
        tune("lead before it catches up (s)", tunables.collapse->lead, tunables.collapse_defaults.lead, 0.0f, 10.0f, "%.1f");
        tune("catching up", tunables.collapse->catch_up, tunables.collapse_defaults.catch_up, 0.0f, 3.0f, "%.2f");
    }
    if (tunables.camera != nullptr && ImGui::CollapsingHeader("Camera")) {
        camera_tuning(*tunables.camera, tunables.camera_defaults);
    }
    if (tunables.ambient_occlusion != nullptr) {
        ImGui::Checkbox("ambient occlusion", tunables.ambient_occlusion);
    }
    if (tunables.hud != nullptr) {
        ImGui::Checkbox("HUD", tunables.hud);
    }
    if (tunables.sound != nullptr && ImGui::CollapsingHeader("Sound")) {
        sound_tuning(*tunables.sound);
    }
    if (tunables.rumble != nullptr && ImGui::CollapsingHeader("Rumble")) {
        rumble_tuning(*tunables.rumble);
    }
    ImGui::End();
}

} // namespace taw
