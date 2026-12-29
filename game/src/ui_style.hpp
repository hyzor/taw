#pragma once

// Taw's UI materials on Kiln's plates and relief letters: slate panels in wood frames, and a wooden title with a brass
// rim.

#include <kiln/ui/ui.hpp>

#include <glm/vec4.hpp>

namespace taw {

// A slate plate in a wood frame: lengths in units (kiln::UiPlateStyle), colours linear RGBA.
struct SlatePlate {
    glm::vec4 slate{0.021f, 0.025f, 0.030f, 0.97f};
    glm::vec4 wood{0.130f, 0.056f, 0.026f, 1.0f};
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

// The game's name, cut from wood.
inline constexpr kiln::UiReliefStyle kTitleStyle{
    .color = {0.30f, 0.115f, 0.045f, 1.0f}, .rim = {0.62f, 0.36f, 0.12f, 1.0f}, .grain = 1.0f};

} // namespace taw
