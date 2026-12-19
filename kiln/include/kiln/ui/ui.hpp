#pragma once

// The game's own UI (PLAN 10.3c): a resolution-independent 2D overlay of solid panels and text, batched into one
// per-frame vertex buffer and drawn by one pipeline and one draw in Renderer::end_frame()'s overlay stage (after
// tonemapping, before presentation). Coordinates are in units of 1/1080 of the target's height from the top-left
// (y down), so layout is the same at 720p, 1080p and 4K. Colours are linear RGBA; the swapchain is sRGB.
//
// The font atlas is rasterised once at load from a TrueType font with stb_truetype and rebuilt when the target
// height changes the font's pixel size (never per frame). Nothing is allocated per steady-state frame: the vertices
// live in a fixed buffer sized at creation and are copied into one of two persistently mapped per-frame GPU buffers.
// Unlike debug_ui (Dear ImGui), this is the player-facing UI: menus and the HUD use it.

#include "kiln/render/renderer.hpp"

#include <glm/vec4.hpp>

#include <cstdint>
#include <expected>
#include <memory>
#include <span>
#include <string>
#include <string_view>

namespace kiln {

// Fixed batch capacity and other creation settings for Ui.
struct UiDesc {
    std::uint32_t max_quads = 4096; // more are dropped with one warning per frame
};

class Ui {
public:
    // `renderer` supplies the device, swapchain format and pipeline cache and must outlive the Ui. `font_ttf` is a
    // valid TrueType font; it is copied and kept for atlas rebuilds on height changes.
    [[nodiscard]] static std::expected<std::unique_ptr<Ui>, std::string> create(Renderer& renderer,
                                                                                std::span<const std::byte> font_ttf,
                                                                                UiDesc desc = {});

    Ui(const Ui&) = delete;
    Ui& operator=(const Ui&) = delete;
    // Waits until the GPU is done with the UI's buffers and atlas, then releases them.
    ~Ui();

    // Starts a frame for a target of `extent` pixels: resets the batch, recomputes the unit scale and rebuilds the
    // glyph atlas if the window height changed the font's pixel size (and the pipeline if the swapchain format
    // changed). Returns true if either rebuilt (an occasional allocation; the game reports it as one-off work).
    bool begin_frame(VkExtent2D extent);

    [[nodiscard]] bool empty() const noexcept;
    // For Renderer::end_frame(): draws this frame's batch (nothing when empty).
    [[nodiscard]] OverlayDraw overlay() noexcept
    {
        return OverlayDraw{.record = &Ui::record, .user = this};
    }

    // A target height of 1080 units; positions are resolution-independent units of 1/1080 of the target height.
    static constexpr float kHeightUnits = 1080.0f;

    // Text sizes, all packed into the one atlas: Normal covers Latin-1; Medium and Large (headings, the big numbers)
    // cover printable ASCII only, other codepoints draw as '?'.
    enum class TextSize : std::uint8_t { Normal, Medium, Large };

    [[nodiscard]] float width_units() const noexcept;
    [[nodiscard]] float line_height(TextSize size = TextSize::Normal) const noexcept; // units
    // From the top of the line box to the baseline, and the capital height above the baseline: the visible middle of
    // a line of digits or capitals is y + ascent - cap_height / 2, which lines of different sizes can share.
    [[nodiscard]] float ascent(TextSize size = TextSize::Normal) const noexcept;     // units
    [[nodiscard]] float cap_height(TextSize size = TextSize::Normal) const noexcept; // units
    [[nodiscard]] float text_width(std::string_view text, TextSize size = TextSize::Normal) const noexcept; // units
    [[nodiscard]] std::uint32_t dropped_quads() const noexcept;    // quads dropped this frame after the batch filled

    // A solid rectangle in units, top-left origin.
    void panel(float x, float y, float width, float height, const glm::vec4& color) noexcept;
    // One line of text: x is the anchor (left, centre or right edge) and y the top of the line box; the baseline
    // sits `ascent` below it. Supports UTF-8; codepoints outside the packed Latin-1 range draw as '?'.
    enum class Align : std::uint8_t { Left, Center, Right };
    void text(float x, float y, std::string_view text, const glm::vec4& color, Align align = Align::Left,
              TextSize size = TextSize::Normal) noexcept;

private:
    struct Impl;
    explicit Ui(std::unique_ptr<Impl> impl) noexcept;
    static void record(void* user, VkCommandBuffer cmd) noexcept;

    std::unique_ptr<Impl> impl_;
};

} // namespace kiln
