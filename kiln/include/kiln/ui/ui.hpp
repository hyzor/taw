#pragma once

// The player's UI: a resolution-independent 2D overlay of solid panels and text, batched into one
// per-frame vertex buffer and drawn by one pipeline and one draw in Renderer::end_frame()'s overlay stage (after
// tonemapping, before presentation). Coordinates are in units of 1/1080 of the target's height from the top-left
// (y down), so layout is the same at 720p, 1080p and 4K. Colours are linear RGBA; the swapchain is sRGB.
//
// The font atlas is rasterised once at load from a TrueType font with stb_truetype and rebuilt when the target
// height changes the font's pixel size (never per frame). Nothing is allocated per steady-state frame: the vertices
// live in a fixed buffer sized at creation and are copied into one of two persistently mapped per-frame GPU buffers.
// Unlike debug_ui (Dear ImGui), this is the player-facing UI: menus and the HUD use it.

#include "kiln/platform/image.hpp"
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
    // Icons for Ui::icon(), by index: square, all the same power-of-two size, straight alpha (load_png()). Only read by
    // create(). Kept on the GPU as one mipmapped array, so they scale to any size without bleeding into each other.
    std::span<const LoadedImage> icons;
    // Pictures for Ui::image(), by index: all the same size, up to 2048 px a side, read and kept like the icons. They are
    // mipmapped as far as both sides halve evenly (1024x576: down to 16x9).
    std::span<const LoadedImage> pictures;
    std::uint32_t max_quads = 4096; // more are dropped with one warning per frame
};

// The TrueType fonts of a Ui: `text` for Normal text, `heading` (a bolder face) for Medium and Large.
struct UiFonts {
    std::span<const std::byte> text;
    std::span<const std::byte> heading;
};

// A plate's look (Ui::plate()), lengths in units. Colours are linear RGBA. The defaults are plain; `mottle` and `grain`
// give the two parts a material's texture, from 0 (flat colour) to 1.
struct UiPlateStyle {
    glm::vec4 fill{0.020f, 0.022f, 0.025f, 0.95f};
    glm::vec4 frame_color{0.080f, 0.085f, 0.095f, 1.0f};
    float radius = 12.0f; // the outer corners'
    float frame = 2.0f;   // the bevelled frame's width, inside the plate's rectangle; 0: none
    float shadow = 18.0f; // how far the soft shadow reaches outside; 0: none
    float mottle = 0.0f;  // cloudy patches, grit and faint cleft lines on the fill, as in split stone
    float grain = 0.0f;   // the frame as carved wood: rings, fibres and pores along its sides, which meet in mitres
};

// The look of Ui::relief_text(). Colours are linear RGBA.
struct UiReliefStyle {
    glm::vec4 color{0.60f, 0.60f, 0.60f, 1.0f}; // the letters' face; its alpha fades the whole
    glm::vec4 rim{0.90f, 0.90f, 0.90f, 1.0f};   // the thin line round each letter; alpha unused
    float grain = 0.0f; // upright fibres on the face, as in wood, from 0 (flat colour) to 1
};

class Ui {
public:
    // `renderer` supplies the device, swapchain format and pipeline cache and must outlive the Ui. `fonts` are
    // valid TrueType fonts; they are copied and kept for atlas rebuilds on height changes.
    [[nodiscard]] static std::expected<std::unique_ptr<Ui>, std::string> create(Renderer& renderer,
                                                                                const UiFonts& fonts,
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
    // use the heading font and cover printable ASCII only, other codepoints draw as '?'. Digits all take the widest
    // one's width, so a running clock doesn't shift. Title, for a game's name, has the letters a to z only.
    enum class TextSize : std::uint8_t { Normal, Medium, Large, Title };

    [[nodiscard]] float width_units() const noexcept;
    [[nodiscard]] float line_height(TextSize size = TextSize::Normal) const noexcept; // units
    // From the top of the line box to the baseline: lines of different sizes share a baseline at equal y + ascent.
    [[nodiscard]] float ascent(TextSize size = TextSize::Normal) const noexcept; // units
    // One physical pixel of the current target in units (a hairline's minimum thickness).
    [[nodiscard]] float pixel() const noexcept;
    [[nodiscard]] float text_width(std::string_view text, TextSize size = TextSize::Normal) const noexcept; // units
    [[nodiscard]] std::uint32_t dropped_quads() const noexcept;    // quads dropped this frame after the batch filled

    // Fades everything drawn from here on (0: invisible, 1: as given), until changed; begin_frame() sets it back to 1.
    void set_opacity(float opacity) noexcept;
    // Moves everything drawn from here on by so many units, likewise: for motion, the layout staying where it ends up.
    void set_offset(float x, float y) noexcept;

    // A solid rectangle in units, top-left origin.
    void panel(float x, float y, float width, float height, const glm::vec4& color) noexcept;
    // One turned by `angle` radians (clockwise) round its middle, (x, y), its corners rounded by `radius` units: soft-edged at
    // any angle.
    void turned_panel(float x, float y, float width, float height, float angle, const glm::vec4& color,
                      float radius = 0.0f) noexcept;
    // A rounded slab in a bevelled frame, with a soft shadow round it: a backing for panels, cards and buttons.
    void plate(float x, float y, float width, float height, const UiPlateStyle& style = {}) noexcept;
    // Icon `index` (UiDesc::icons) in a square of `size` units, faded by `alpha`. Sharpest up to its own pixel size.
    void icon(float x, float y, float size, std::uint32_t index, float alpha = 1.0f) noexcept;
    // Picture `index` (UiDesc::pictures) stretched over the rectangle, its corners rounded by `radius` units and its
    // colours multiplied by `tint` (linear; alpha fades it).
    void image(float x, float y, float width, float height, std::uint32_t index, float radius = 0.0f,
               const glm::vec4& tint = glm::vec4{1.0f}) noexcept;
    // One more picture, of any size create() would take, that can be replaced while running: image() draws it as index
    // kExtraPicture (nothing until it is set). Not between begin_frame() and Renderer::end_frame(); waits for the GPU, so
    // for occasional changes. On failure the previous one stays.
    static constexpr std::uint32_t kExtraPicture = ~0U;
    [[nodiscard]] std::expected<void, std::string> set_extra_picture(const LoadedImage& picture);
    // One line of text: x is the anchor (left, centre or right edge) and y the top of the line box; the baseline
    // sits `ascent` below it. Supports UTF-8; codepoints outside the packed Latin-1 range draw as '?'.
    enum class Align : std::uint8_t { Left, Center, Right };
    void text(float x, float y, std::string_view text, const glm::vec4& color, Align align = Align::Left,
              TextSize size = TextSize::Normal) noexcept;
    // Like text(), the letters standing out with a bevel and a rim: for a title.
    void relief_text(float x, float y, std::string_view text, const UiReliefStyle& style, Align align = Align::Left,
                     TextSize size = TextSize::Title) noexcept;

private:
    struct Impl;
    explicit Ui(std::unique_ptr<Impl> impl) noexcept;
    // `relief`: null for plain text in `color`.
    void draw_glyphs(float x, float y, std::string_view text, const glm::vec4& color, Align align, TextSize size,
                     const UiReliefStyle* relief) noexcept;
    static void record(void* user, VkCommandBuffer cmd) noexcept;

    std::unique_ptr<Impl> impl_;
};

} // namespace kiln
