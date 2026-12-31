#pragma once

// Taw's UI materials on Kiln's plates and relief letters: black-grey slate in walnut frames, thick ones round the
// windows (the menu, the finish card), and a wooden title with a brass rim.

#include <kiln/ui/ui.hpp>

#include <glm/vec4.hpp>

namespace taw {

// A slate plate in a wood frame: lengths in units (kiln::UiPlateStyle), colours linear RGBA.
struct SlatePlate {
    glm::vec4 slate{0.0130f, 0.0138f, 0.0152f, 0.98f};
    glm::vec4 wood{0.082f, 0.037f, 0.019f, 1.0f};
    float radius = 12.0f;
    float frame = 6.0f; // 0: bare slate
    float shadow = 18.0f;
};

[[nodiscard]] constexpr kiln::UiPlateStyle plate_style(const SlatePlate& plate) noexcept
{
    return {.fill = plate.slate,
            .frame_color = plate.wood,
            .radius = plate.radius,
            .frame = plate.frame,
            .shadow = plate.shadow,
            .mottle = 1.0f,
            .grain = 1.0f};
}

// A window, the menu's screens and the finish card: its frame is wide enough to show its grain and mitres.
inline constexpr float kWindowFrame = 22.0f;
inline constexpr kiln::UiPlateStyle kWindowStyle =
    plate_style({.radius = 24.0f, .frame = kWindowFrame, .shadow = 44.0f});

// The game's name, cut from wood.
inline constexpr kiln::UiReliefStyle kTitleStyle{
    .color = {0.30f, 0.115f, 0.045f, 1.0f}, .rim = {0.62f, 0.36f, 0.12f, 1.0f}, .grain = 1.0f};

} // namespace taw
