#include "kiln/ui/ui.hpp"

#include "kiln/core/log.hpp"
#include "kiln/core/srgb.hpp"
#include "kiln/render/gpu_context.hpp"
#include "kiln/render/gpu_memory.hpp"
#include "kiln/render/pipeline.hpp"
#include "kiln/render/renderer.hpp"
#include "kiln/render/upload.hpp"

#define STB_TRUETYPE_IMPLEMENTATION
#include <stb_truetype.h>

#include <glm/vec2.hpp>
#include <glm/vec4.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <format>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace kiln {
namespace {

// At a 1080-unit-high target, Normal text is rasterised 24 px tall; other heights scale this and rebuild the atlas.
constexpr float kFontPixelHeightAt1080 = 24.0f;
// Each TextSize's height relative to Normal, and its glyph range: Normal is basic Latin and Latin-1 (space .. ÿ),
// covering a HUD, names and the middle dot; Medium and Large only printable ASCII (space .. ~), which keeps
// their large glyphs from growing the atlas past what a 4K target needs; Title, for the same reason, only a .. z.
constexpr int kSizeCount = 4;
constexpr std::array<float, kSizeCount> kSizeScale{1.0f, 1.75f, 3.5f, 7.5f};
constexpr std::array<int, kSizeCount> kSizeFirstCodepoint{' ', ' ', ' ', 'a'};
constexpr std::array<char32_t, kSizeCount> kSizeFallback{U'?', U'?', U'?', U'x'};
constexpr std::array<int, kSizeCount> kSizeGlyphCount{224, 95, 95, 26};
constexpr std::array<int, kSizeCount> kSizeGlyphOffset{0, 224, 224 + 95, 224 + 95 + 95};
constexpr int kGlyphCount = 224 + 95 + 95 + 26;
constexpr int kAtlasMinSize = 256;
constexpr int kAtlasMaxSize = 4096; // only reached by very tall targets (8K): sizes are tried from the smallest
constexpr std::size_t kVerticesPerQuad = 6;

struct UiVertex {
    glm::vec2 position{0.0f}; // units from the target's top-left
    glm::vec2 uv{0.0f};       // glyphs: atlas coordinates; plates: units from the plate's centre
    glm::vec4 color{0.0f};    // straight linear RGBA
    // Plates and relief letters (ui.frag):
    glm::vec4 frame_color{0.0f}; // relief: the rim
    glm::vec4 shape{0.0f}; // half width, half height, corner radius, frame width
    glm::vec4 kind{0.0f};  // a kKind* below; the shadow's reach; the fill's mottle; the frame's (relief: the face's) grain
};
// What a quad draws, as ui.frag tells them apart.
constexpr float kKindGlyph = 0.0f;
constexpr float kKindSolid = 1.0f;
constexpr float kKindPlate = 2.0f;
constexpr float kKindIcon = 3.0f;
constexpr float kKindImage = 5.0f;
constexpr float kKindExtraImage = 6.0f;
constexpr float kKindRelief = 4.0f; // a glyph standing out: `shape` its corner uvs, `kind.y` the pixels per unit
static_assert(sizeof(UiVertex) == 80, "UiVertex must match ui.vert's interleaved layout");

struct SizeMetrics {
    float ascent_px = 0.0f;
    float line_height_px = 0.0f;
    float digit_advance_px = 0.0f; // the widest digit's: every digit takes it
};

struct BuiltAtlas {
    int size = 0;
    std::vector<std::byte> pixels;
    std::array<stbtt_packedchar, kGlyphCount> glyphs{};
    std::array<SizeMetrics, kSizeCount> metrics{};
};

constexpr std::size_t size_index(Ui::TextSize size) noexcept
{
    return static_cast<std::size_t>(size);
}

// The pixel height of TextSize `index` when Normal is `pixel_height` tall.
float size_pixel_height(int pixel_height, std::size_t index) noexcept
{
    return std::round(static_cast<float>(pixel_height) * kSizeScale[index]);
}

// The font behind each TextSize: Normal is the text font, the larger sizes the heading font.
using SizeFonts = std::array<std::span<const std::byte>, kSizeCount>;

std::expected<stbtt_fontinfo, std::string> open_font(std::span<const std::byte> font)
{
    if (font.empty() || font.size() > (std::size_t{1} << 24)) {
        return std::unexpected(std::string{"empty or oversized font data"});
    }
    const auto* bytes = reinterpret_cast<const unsigned char*>(font.data());
    stbtt_fontinfo info{};
    const int offset = stbtt_GetFontOffsetForIndex(bytes, 0);
    if (offset < 0 || stbtt_InitFont(&info, bytes, offset) == 0) {
        return std::unexpected(std::string{"not a valid TrueType font"});
    }
    return info;
}

// The slots of the digits in TextSize `size`'s glyphs (none in Title).
std::span<const stbtt_packedchar> digits(std::span<const stbtt_packedchar> glyphs, std::size_t size) noexcept
{
    if (kSizeFirstCodepoint[size] > '0') {
        return {};
    }
    return glyphs.subspan(static_cast<std::size_t>(kSizeGlyphOffset[size] + '0' - kSizeFirstCodepoint[size]), 10);
}

std::expected<BuiltAtlas, std::string> build_atlas(const SizeFonts& fonts, int pixel_height)
{
    std::array<stbtt_fontinfo, kSizeCount> infos{};
    for (std::size_t i = 0; i < infos.size(); ++i) {
        auto info = open_font(fonts[i]);
        if (!info) {
            return std::unexpected(info.error());
        }
        infos[i] = *info;
    }
    for (int size = kAtlasMinSize; size <= kAtlasMaxSize; size *= 2) {
        BuiltAtlas built;
        built.size = size;
        built.pixels.resize(static_cast<std::size_t>(size) * static_cast<std::size_t>(size));
        stbtt_pack_context context{};
        if (stbtt_PackBegin(&context, reinterpret_cast<unsigned char*>(built.pixels.data()), size, size, 0, 1,
                            nullptr) == 0) {
            return std::unexpected(std::string{"could not start font packing"});
        }
        bool packed = true;
        for (std::size_t i = 0; i < fonts.size() && packed; ++i) {
            stbtt_pack_range range{
                .font_size = size_pixel_height(pixel_height, i),
                .first_unicode_codepoint_in_range = kSizeFirstCodepoint[i],
                .array_of_unicode_codepoints = nullptr,
                .num_chars = kSizeGlyphCount[i],
                .chardata_for_range = &built.glyphs[static_cast<std::size_t>(kSizeGlyphOffset[i])],
                .h_oversample = 0,
                .v_oversample = 0,
            };
            packed = stbtt_PackFontRanges(&context, reinterpret_cast<const unsigned char*>(fonts[i].data()), 0, &range,
                                          1) != 0;
        }
        stbtt_PackEnd(&context);
        if (!packed) {
            continue;
        }
        for (std::size_t i = 0; i < built.metrics.size(); ++i) {
            int ascent = 0;
            int descent = 0;
            stbtt_GetFontVMetrics(&infos[i], &ascent, &descent, nullptr);
            const float scale = stbtt_ScaleForPixelHeight(&infos[i], size_pixel_height(pixel_height, i));
            float digit_advance = 0.0f;
            for (const stbtt_packedchar& digit : digits(built.glyphs, i)) {
                digit_advance = std::max(digit_advance, digit.xadvance);
            }
            built.metrics[i] = {.ascent_px = static_cast<float>(ascent) * scale,
                                .line_height_px = static_cast<float>(ascent - descent) * scale,
                                .digit_advance_px = digit_advance};
        }
        return built;
    }
    return std::unexpected(std::format("{} glyphs at {} px did not fit in a {}x{} atlas", kGlyphCount, pixel_height,
                                       kAtlasMaxSize, kAtlasMaxSize));
}

// One UTF-8 codepoint; invalid bytes become '?' and advance one byte, so drawing and measuring always agree.
struct Codepoint {
    char32_t value = U'?';
    std::size_t next = 0;
};

Codepoint decode_utf8(std::string_view text, std::size_t at) noexcept
{
    const auto byte = [&](std::size_t index) { return static_cast<unsigned char>(text[index]); };
    const unsigned char lead = byte(at);
    if (lead < 0x80) {
        return {.value = static_cast<char32_t>(lead), .next = at + 1};
    }
    int extra = 0;
    char32_t value = 0;
    if (lead >= 0xC2 && lead <= 0xDF) {
        extra = 1;
        value = lead & 0x1FU;
    } else if (lead >= 0xE0 && lead <= 0xEF) {
        extra = 2;
        value = lead & 0x0FU;
    } else if (lead >= 0xF0 && lead <= 0xF4) {
        extra = 3;
        value = lead & 0x07U;
    } else {
        return {.value = U'?', .next = at + 1};
    }
    if (at + static_cast<std::size_t>(extra) >= text.size()) {
        return {.value = U'?', .next = at + 1};
    }
    for (int i = 1; i <= extra; ++i) {
        const unsigned char follow = byte(at + static_cast<std::size_t>(i));
        if ((follow & 0xC0U) != 0x80U) {
            return {.value = U'?', .next = at + 1};
        }
        value = (value << 6) | (follow & 0x3FU);
    }
    return {.value = value, .next = at + 1 + static_cast<std::size_t>(extra)};
}

// The glyph slot of `codepoint` in TextSize `size`'s range; codepoints outside it map to '?'.
std::size_t glyph_index(char32_t codepoint, std::size_t size) noexcept
{
    const auto first = static_cast<char32_t>(kSizeFirstCodepoint[size]);
    if (codepoint < first || codepoint >= first + static_cast<char32_t>(kSizeGlyphCount[size])) {
        codepoint = kSizeFallback[size];
    }
    return static_cast<std::size_t>(kSizeGlyphOffset[size]) + static_cast<std::size_t>(codepoint - first);
}

// Same-sized images, ready for the GPU: every mip level of every layer, premultiplied and sRGB-encoded.
struct BuiltImages {
    std::uint32_t width = 1;
    std::uint32_t height = 1;
    std::uint32_t layers = 2; // at least two, so the default view is always an array; unused ones stay clear
    std::uint32_t levels = 1;
    std::vector<std::byte> pixels;
};

// Premultiplying before the averaging keeps whatever colour hides in transparent texels out of the edges, and
// averaging in linear light keeps small sizes as bright as the original.
std::expected<BuiltImages, std::string> build_images(std::span<const LoadedImage> images)
{
    constexpr std::uint32_t kMaxSide = 2048;
    constexpr std::size_t kMaxImages = 256; // every Vulkan device has at least this many layers
    BuiltImages built;
    if (images.empty()) {
        built.pixels.resize(std::size_t{built.layers} * 4);
        return built;
    }
    const std::uint32_t width = images.front().width;
    const std::uint32_t height = images.front().height;
    if (width == 0 || height == 0 || width > kMaxSide || height > kMaxSide || images.size() > kMaxImages) {
        return std::unexpected(std::format("{} images of {}x{} px: at most {}, up to {} px a side", images.size(), width,
                                           height, kMaxImages, kMaxSide));
    }
    built.width = width;
    built.height = height;
    built.layers = std::max(static_cast<std::uint32_t>(images.size()), built.layers);
    // Halved while that is exact, so the box filter below never drops a row.
    built.levels = 1 + static_cast<std::uint32_t>(std::countr_zero(width | height));
    const std::size_t texels = std::size_t{width} * height;
    std::array<float, 256> linear{};
    for (std::size_t i = 0; i < linear.size(); ++i) {
        linear[i] = srgb_to_linear(static_cast<float>(i) / 255.0f);
    }
    std::vector<glm::vec4> level(texels * built.layers, glm::vec4{0.0f});
    for (std::size_t i = 0; i < images.size(); ++i) {
        const LoadedImage& image = images[i];
        if (image.width != width || image.height != height || image.rgba.size() != texels * 4) {
            return std::unexpected(std::format("image {} is {}x{}, the first one {}x{}", i, image.width, image.height, width,
                                               height));
        }
        for (std::size_t t = 0; t < texels; ++t) {
            const auto channel = [&](std::size_t c) { return std::to_integer<std::size_t>(image.rgba[(t * 4) + c]); };
            const float alpha = static_cast<float>(channel(3)) / 255.0f;
            level[(i * texels) + t] = {linear[channel(0)] * alpha, linear[channel(1)] * alpha, linear[channel(2)] * alpha,
                                       alpha};
        }
    }
    std::size_t w = width;
    std::size_t h = height;
    for (std::uint32_t mip = 0;; ++mip) {
        for (const glm::vec4& texel : level) {
            built.pixels.insert(built.pixels.end(),
                                {linear_to_srgb8(texel.r), linear_to_srgb8(texel.g), linear_to_srgb8(texel.b),
                                 static_cast<std::byte>(std::lround(texel.a * 255.0f))});
        }
        if (mip + 1 == built.levels) {
            return built;
        }
        const std::size_t half_w = w / 2;
        const std::size_t half_h = h / 2;
        std::vector<glm::vec4> next(half_w * half_h * built.layers);
        for (std::size_t layer = 0; layer < built.layers; ++layer) {
            const glm::vec4* from = &level[layer * w * h];
            for (std::size_t y = 0; y < half_h; ++y) {
                for (std::size_t x = 0; x < half_w; ++x) {
                    const glm::vec4* corner = from + (y * 2 * w) + (x * 2);
                    next[(layer * half_w * half_h) + (y * half_w) + x] =
                        (corner[0] + corner[1] + corner[w] + corner[w + 1]) * 0.25f;
                }
            }
        }
        level = std::move(next);
        w = half_w;
        h = half_h;
    }
}

} // namespace

struct Ui::Impl {
    const GpuContext* gpu = nullptr;
    Renderer* renderer = nullptr;
    DescriptorSetLayout set_layout;
    GraphicsPipeline pipeline;
    VkFormat format = VK_FORMAT_UNDEFINED;
    bool pipeline_ok = true;
    Sampler sampler;
    Image atlas;
    Image icons;
    std::uint32_t icon_count = 0;
    Image pictures;
    std::uint32_t picture_count = 0;
    Image extra_picture; // set_extra_picture()'s, or a blank
    bool has_extra_picture = false;
    std::array<Buffer, Renderer::kFramesInFlight> buffers;
    std::vector<std::byte> text_font;
    std::vector<std::byte> heading_font;
    std::vector<UiVertex> vertices;
    std::size_t max_quads = 0;
    std::size_t vertex_count = 0;
    std::uint32_t dropped = 0;
    bool overflowed = false;
    std::uint32_t next_buffer = 0;
    std::uint32_t buffer_index = 0;

    int atlas_width = 0;
    int atlas_height = 0;
    int atlas_px_height = 0;
    int failed_px_height = 0;
    std::array<stbtt_packedchar, kGlyphCount> glyphs{};
    std::array<SizeMetrics, kSizeCount> metrics{}; // pixels

    float opacity = 1.0f; // set_opacity()
    glm::vec2 offset{0.0f}; // set_offset()
    float pixels_per_unit = 1.0f;
    float width_units = 0.0f;
    std::array<float, kSizeCount> ascent_units{};
    std::array<float, kSizeCount> line_height_units{};

    // How far `codepoint` moves the cursor in TextSize `size`, in pixels.
    [[nodiscard]] float advance_px(char32_t codepoint, std::size_t size) const noexcept
    {
        const bool digit = codepoint >= U'0' && codepoint <= U'9' && metrics[size].digit_advance_px > 0.0f;
        return digit ? metrics[size].digit_advance_px : glyphs[glyph_index(codepoint, size)].xadvance;
    }

    // The draw pipeline for swapchain `format`: reloaded and recreated only when the format changes (begin_frame()).
    [[nodiscard]] std::expected<GraphicsPipeline, std::string> make_pipeline(VkFormat pipeline_format) const
    {
        auto vertex = ShaderModule::load(*gpu, "ui.vert");
        if (!vertex) {
            return std::unexpected(vertex.error());
        }
        auto fragment = ShaderModule::load(*gpu, "ui.frag");
        if (!fragment) {
            return std::unexpected(fragment.error());
        }
        const std::array<VkVertexInputAttributeDescription, 6> attributes{{
            {.location = 0, .binding = 0, .format = VK_FORMAT_R32G32_SFLOAT, .offset = offsetof(UiVertex, position)},
            {.location = 1, .binding = 0, .format = VK_FORMAT_R32G32_SFLOAT, .offset = offsetof(UiVertex, uv)},
            {.location = 2,
             .binding = 0,
             .format = VK_FORMAT_R32G32B32A32_SFLOAT,
             .offset = offsetof(UiVertex, color)},
            {.location = 3,
             .binding = 0,
             .format = VK_FORMAT_R32G32B32A32_SFLOAT,
             .offset = offsetof(UiVertex, frame_color)},
            {.location = 4,
             .binding = 0,
             .format = VK_FORMAT_R32G32B32A32_SFLOAT,
             .offset = offsetof(UiVertex, shape)},
            {.location = 5,
             .binding = 0,
             .format = VK_FORMAT_R32G32B32A32_SFLOAT,
             .offset = offsetof(UiVertex, kind)},
        }};
        const VkDescriptorSetLayout set_layout_handle = set_layout.handle();
        return GraphicsPipeline::create(
            *gpu, renderer->pipeline_cache(),
            {.vertex = vertex->handle(),
             .fragment = fragment->handle(),
             .vertex_layout = {.stride = sizeof(UiVertex), .attributes = attributes},
             .cull_mode = VK_CULL_MODE_NONE,
             .depth_test = false,
             .depth_write = false,
             .color_formats = std::span{&pipeline_format, 1},
             .blend = BlendMode::PremultipliedAlpha,
             .push_constant_size = sizeof(glm::vec2),
             .set_layouts = std::span{&set_layout_handle, 1},
             .debug_name = "ui"});
    }

    [[nodiscard]] std::expected<Image, std::string> upload_images(std::span<const LoadedImage> images,
                                                                  const char* debug_name) const
    {
        const auto built = build_images(images);
        if (!built) {
            return std::unexpected(built.error());
        }
        auto image = Image::create(*gpu, {.format = VK_FORMAT_R8G8B8A8_SRGB,
                                          .extent = {.width = built->width, .height = built->height},
                                          .usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                                          .mip_levels = built->levels,
                                          .array_layers = built->layers,
                                          .debug_name = debug_name});
        if (!image) {
            return std::unexpected(image.error());
        }
        UploadBatch upload{*gpu};
        upload.add_image_levels(*image, built->pixels);
        if (auto submitted = upload.submit(); !submitted) {
            return std::unexpected(submitted.error());
        }
        return image;
    }

    [[nodiscard]] std::expected<void, std::string> rebuild_atlas(int pixel_height)
    {
        auto built = build_atlas(SizeFonts{text_font, heading_font, heading_font, heading_font}, pixel_height);
        if (!built) {
            return std::unexpected(built.error());
        }
        auto image = Image::create(*gpu, {.format = VK_FORMAT_R8_UNORM,
                                          .extent = {.width = static_cast<std::uint32_t>(built->size),
                                                     .height = static_cast<std::uint32_t>(built->size)},
                                          .usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                                          .debug_name = "ui atlas"});
        if (!image) {
            return std::unexpected("creating the atlas image: " + image.error());
        }
        UploadBatch upload{*gpu};
        upload.add_image(*image, built->pixels);
        if (auto submitted = upload.submit(); !submitted) {
            return std::unexpected("uploading the atlas image: " + submitted.error());
        }
        if (atlas) {
            // The previous atlas may still be sampled by a frame in flight; the rebuild is a resize-time event.
            if (const VkResult r = vkDeviceWaitIdle(gpu->device()); r != VK_SUCCESS) {
                log::error("UI atlas: vkDeviceWaitIdle failed ({})", static_cast<int>(r));
            }
        }
        atlas = std::move(*image);
        glyphs = built->glyphs;
        atlas_width = built->size;
        atlas_height = built->size;
        atlas_px_height = pixel_height;
        metrics = built->metrics;
        return {};
    }

    // A quad from `min` to `max` (its position and uv); everything else comes from `min`. Turned by `angle` radians round its middle.
    void add_quad(const UiVertex& min, const UiVertex& max, float angle = 0.0f) noexcept
    {
        if (vertex_count + kVerticesPerQuad > vertices.size()) {
            if (!overflowed) {
                overflowed = true;
                log::warn("UI: batch of {} quads full; dropping the rest of this frame", max_quads);
            }
            ++dropped;
            return;
        }
        UiVertex* v = &vertices[vertex_count];
        UiVertex vertex = min;
        vertex.color.a *= opacity;
        vertex.frame_color.a *= opacity;
        std::fill_n(v, kVerticesPerQuad, vertex);
        v[1].position.x = v[2].position.x = v[4].position.x = max.position.x;
        v[1].uv.x = v[2].uv.x = v[4].uv.x = max.uv.x;
        v[2].position.y = v[4].position.y = v[5].position.y = max.position.y;
        v[2].uv.y = v[4].uv.y = v[5].uv.y = max.uv.y;
        if (angle != 0.0f) {
            const glm::vec2 middle = (min.position + max.position) * 0.5f;
            const glm::vec2 way{std::cos(angle), std::sin(angle)};
            for (std::size_t i = 0; i < kVerticesPerQuad; ++i) {
                const glm::vec2 from = v[i].position - middle;
                v[i].position = middle + glm::vec2{(from.x * way.x) - (from.y * way.y), (from.x * way.y) + (from.y * way.x)};
            }
        }
        for (std::size_t i = 0; i < kVerticesPerQuad; ++i) {
            v[i].position += offset;
        }
        vertex_count += kVerticesPerQuad;
    }
};

Ui::Ui(std::unique_ptr<Impl> impl) noexcept : impl_{std::move(impl)} {}

Ui::~Ui()
{
    if (impl_ && impl_->gpu != nullptr) {
        if (const VkResult r = vkDeviceWaitIdle(impl_->gpu->device()); r != VK_SUCCESS) {
            log::error("UI: vkDeviceWaitIdle failed ({})", static_cast<int>(r));
        }
    }
}

std::expected<std::unique_ptr<Ui>, std::string> Ui::create(Renderer& renderer, const UiFonts& fonts,
                                                            UiDesc desc)
{
    if (desc.max_quads == 0) {
        return std::unexpected(std::string{"UI: max_quads must be at least 1"});
    }
    if (auto text = open_font(fonts.text); !text) {
        return std::unexpected("UI text font: " + text.error());
    }
    if (auto heading = open_font(fonts.heading); !heading) {
        return std::unexpected("UI heading font: " + heading.error());
    }

    const GpuContext& gpu = renderer.gpu();
    auto impl = std::make_unique<Impl>();
    impl->gpu = &gpu;
    impl->renderer = &renderer;
    impl->max_quads = desc.max_quads;
    impl->text_font.assign(fonts.text.begin(), fonts.text.end());
    impl->heading_font.assign(fonts.heading.begin(), fonts.heading.end());
    impl->vertices.resize(static_cast<std::size_t>(desc.max_quads) * kVerticesPerQuad);

    std::array<VkDescriptorSetLayoutBinding, 4> bindings{}; // the font atlas, icons, pictures and the extra picture
    for (std::uint32_t i = 0; i < bindings.size(); ++i) {
        bindings[i] = {.binding = i,
                       .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                       .descriptorCount = 1,
                       .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT};
    }
    auto set_layout = DescriptorSetLayout::create_push(gpu, bindings, "ui");
    if (!set_layout) {
        return std::unexpected(set_layout.error());
    }
    impl->set_layout = std::move(*set_layout);

    auto sampler = Sampler::create(gpu, {.filter = VK_FILTER_LINEAR,
                                         .address = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
                                         .debug_name = "ui atlas"});
    if (!sampler) {
        return std::unexpected(sampler.error());
    }
    impl->sampler = std::move(*sampler);
    if (!desc.icons.empty() &&
        (desc.icons.front().width != desc.icons.front().height || !std::has_single_bit(desc.icons.front().width))) {
        return std::unexpected(std::string{"UI icons: not square, or not a power of two"});
    }
    auto icons = impl->upload_images(desc.icons, "ui icons");
    if (!icons) {
        return std::unexpected("UI icons: " + icons.error());
    }
    impl->icons = std::move(*icons);
    impl->icon_count = static_cast<std::uint32_t>(desc.icons.size());
    auto pictures = impl->upload_images(desc.pictures, "ui pictures");
    if (!pictures) {
        return std::unexpected("UI pictures: " + pictures.error());
    }
    impl->pictures = std::move(*pictures);
    impl->picture_count = static_cast<std::uint32_t>(desc.pictures.size());
    auto blank = impl->upload_images({}, "ui extra picture"); // something to bind until there is one
    if (!blank) {
        return std::unexpected("UI extra picture: " + blank.error());
    }
    impl->extra_picture = std::move(*blank);

    const VkFormat format = renderer.swapchain().format();
    auto pipeline = impl->make_pipeline(format);
    if (!pipeline) {
        return std::unexpected(pipeline.error());
    }
    impl->format = format;
    impl->pipeline = std::move(*pipeline);

    const VkDeviceSize buffer_size = impl->vertices.size() * sizeof(UiVertex);
    for (std::size_t i = 0; i < impl->buffers.size(); ++i) {
        auto buffer = Buffer::create(gpu, {.size = buffer_size,
                                           .usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                                           .memory = MemoryUsage::Dynamic,
                                           .debug_name = i == 0 ? "ui vertices 0" : "ui vertices 1"});
        if (!buffer) {
            return std::unexpected(buffer.error());
        }
        impl->buffers[i] = std::move(*buffer);
    }
    return std::unique_ptr<Ui>{new Ui{std::move(impl)}};
}

bool Ui::begin_frame(VkExtent2D extent)
{
    Impl& u = *impl_;
    u.vertex_count = 0;
    u.dropped = 0;
    u.overflowed = false;
    u.opacity = 1.0f;
    u.offset = glm::vec2{0.0f};
    if (extent.width == 0 || extent.height == 0) {
        u.width_units = 0.0f;
        return false;
    }
    u.pixels_per_unit = static_cast<float>(extent.height) / kHeightUnits;
    u.width_units = static_cast<float>(extent.width) / u.pixels_per_unit;
    const int wanted_px = std::max(1, static_cast<int>(std::lround(kFontPixelHeightAt1080 * u.pixels_per_unit)));
    bool rebuilt = false;
    // A swapchain rebuild can land on the other sRGB format: the pipeline's color format must follow it, as the
    // DebugUi's does (the old pipeline can't be destroyed while a frame in flight still binds it, hence the wait).
    const VkFormat format = u.renderer->swapchain().format();
    if (format != u.format) {
        if (const VkResult r = vkDeviceWaitIdle(u.gpu->device()); r != VK_SUCCESS) {
            log::error("UI pipeline: vkDeviceWaitIdle failed ({})", static_cast<int>(r));
        }
        if (auto made = u.make_pipeline(format); made) {
            u.pipeline = std::move(*made);
            u.format = format;
            u.pipeline_ok = true;
        } else {
            log::error("UI pipeline: {}", made.error());
            u.format = VK_FORMAT_UNDEFINED;
            u.pipeline_ok = false;
        }
        rebuilt = true;
    }
    if (wanted_px != u.atlas_px_height && wanted_px != u.failed_px_height) {
        if (auto rebuilt_atlas = u.rebuild_atlas(wanted_px); rebuilt_atlas) {
            rebuilt = true;
            u.failed_px_height = 0;
        } else {
            log::error("UI font: {}", rebuilt_atlas.error());
            u.failed_px_height = wanted_px;
        }
    }
    if (u.atlas_px_height > 0) {
        for (std::size_t i = 0; i < u.metrics.size(); ++i) {
            u.ascent_units[i] = u.metrics[i].ascent_px / u.pixels_per_unit;
            u.line_height_units[i] = u.metrics[i].line_height_px / u.pixels_per_unit;
        }
    }
    u.buffer_index = u.next_buffer;
    u.next_buffer = (u.next_buffer + 1) % static_cast<std::uint32_t>(Renderer::kFramesInFlight);
    return rebuilt;
}

bool Ui::empty() const noexcept
{
    return impl_->vertex_count == 0;
}

float Ui::width_units() const noexcept
{
    return impl_->width_units;
}

float Ui::line_height(TextSize size) const noexcept
{
    return impl_->line_height_units[size_index(size)];
}

float Ui::ascent(TextSize size) const noexcept
{
    return impl_->ascent_units[size_index(size)];
}

float Ui::pixel() const noexcept
{
    return impl_->pixels_per_unit > 0.0f ? 1.0f / impl_->pixels_per_unit : 1.0f;
}

float Ui::text_width(std::string_view text, TextSize size) const noexcept
{
    const Impl& u = *impl_;
    if (u.atlas_px_height <= 0 || u.pixels_per_unit <= 0.0f) {
        return 0.0f;
    }
    float width = 0.0f;
    for (std::size_t at = 0; at < text.size();) {
        const Codepoint codepoint = decode_utf8(text, at);
        at = codepoint.next;
        width += u.advance_px(codepoint.value, size_index(size)) / u.pixels_per_unit;
    }
    return width;
}

std::uint32_t Ui::dropped_quads() const noexcept
{
    return impl_->dropped;
}

void Ui::set_opacity(float opacity) noexcept
{
    impl_->opacity = std::clamp(opacity, 0.0f, 1.0f);
}

void Ui::set_offset(float x, float y) noexcept
{
    impl_->offset = {x, y};
}

void Ui::panel(float x, float y, float width, float height, const glm::vec4& color) noexcept
{
    if (width <= 0.0f || height <= 0.0f) {
        return;
    }
    impl_->add_quad({.position = {x, y}, .uv = {0.0f, 0.0f}, .color = color, .kind = {kKindSolid, 0.0f, 0.0f, 0.0f}},
                    {.position = {x + width, y + height}, .uv = {0.0f, 0.0f}, .color = color});
}

void Ui::turned_panel(float x, float y, float width, float height, float angle, const glm::vec4& color, float radius) noexcept
{
    if (width <= 0.0f || height <= 0.0f) {
        return;
    }
    const glm::vec2 half{width * 0.5f, height * 0.5f};
    const glm::vec2 corner = half + glm::vec2{pixel()}; // room for the soft edge
    const glm::vec2 centre{x, y};
    impl_->add_quad({.position = centre - corner,
                     .uv = -corner,
                     .color = color,
                     .shape = {half.x, half.y, std::clamp(radius, 0.0f, std::min(half.x, half.y)), 0.0f},
                     .kind = {kKindPlate, 0.0f, 0.0f, 0.0f}}, // without a frame or a shadow
                    {.position = centre + corner, .uv = corner, .color = color}, angle);
}

void Ui::plate(float x, float y, float width, float height, const UiPlateStyle& style) noexcept
{
    if (width <= 0.0f || height <= 0.0f) {
        return;
    }
    const glm::vec2 half{width * 0.5f, height * 0.5f};
    const glm::vec2 centre = glm::vec2{x, y} + half;
    const float shortest = std::min(half.x, half.y);
    // Room round the plate for the shadow, which is shifted down by less than its reach, and for the soft edge.
    const float margin = (std::max(style.shadow, 0.0f) * 1.1f) + pixel();
    const glm::vec2 corner = half + glm::vec2{margin};
    impl_->add_quad({.position = centre - corner,
                     .uv = -corner,
                     .color = style.fill,
                     .frame_color = style.frame_color,
                     .shape = {half.x, half.y, std::clamp(style.radius, 0.0f, shortest),
                               std::clamp(style.frame, 0.0f, shortest)},
                     .kind = {kKindPlate, std::max(style.shadow, 0.0f), std::clamp(style.mottle, 0.0f, 1.0f),
                              std::clamp(style.grain, 0.0f, 1.0f)}},
                    {.position = centre + corner, .uv = corner, .color = style.fill});
}

void Ui::icon(float x, float y, float size, std::uint32_t index, float alpha) noexcept
{
    if (size <= 0.0f || index >= impl_->icon_count) {
        return;
    }
    impl_->add_quad({.position = {x, y},
                     .uv = {0.0f, 0.0f},
                     .color = {1.0f, 1.0f, 1.0f, alpha},
                     .kind = {kKindIcon, static_cast<float>(index), 0.0f, 0.0f}},
                    {.position = {x + size, y + size}, .uv = {1.0f, 1.0f}, .color = glm::vec4{1.0f}});
}

std::expected<void, std::string> Ui::set_extra_picture(const LoadedImage& picture)
{
    Impl& u = *impl_;
    auto image = u.upload_images({&picture, 1}, "ui extra picture");
    if (!image) {
        return std::unexpected("UI extra picture: " + image.error());
    }
    // The previous one may still be sampled by a frame in flight; like the atlas, this is an occasional event.
    if (const VkResult r = vkDeviceWaitIdle(u.gpu->device()); r != VK_SUCCESS) {
        return std::unexpected(std::format("UI extra picture: vkDeviceWaitIdle failed ({})", static_cast<int>(r)));
    }
    u.extra_picture = std::move(*image);
    u.has_extra_picture = true;
    return {};
}

void Ui::image(float x, float y, float width, float height, std::uint32_t index, float radius,
               const glm::vec4& tint) noexcept
{
    if (width <= 0.0f || height <= 0.0f || (index == kExtraPicture ? !impl_->has_extra_picture : index >= impl_->picture_count)) {
        return;
    }
    const bool extra = index == kExtraPicture;
    const glm::vec4 kind{extra ? kKindExtraImage : kKindImage, extra ? 0.0f : static_cast<float>(index), 0.0f, 0.0f};
    const glm::vec2 half{width * 0.5f, height * 0.5f};
    impl_->add_quad({.position = {x, y},
                     .uv = {0.0f, 0.0f},
                     .color = tint,
                     .shape = {half.x, half.y, std::clamp(radius, 0.0f, std::min(half.x, half.y)), 0.0f},
                     .kind = kind},
                    {.position = {x + width, y + height}, .uv = {1.0f, 1.0f}, .color = tint});
}

void Ui::text(float x, float y, std::string_view text, const glm::vec4& color, Align align, TextSize size) noexcept
{
    draw_glyphs(x, y, text, color, align, size, nullptr);
}

void Ui::relief_text(float x, float y, std::string_view text, const UiReliefStyle& style, Align align,
                     TextSize size) noexcept
{
    draw_glyphs(x, y, text, style.color, align, size, &style);
}

void Ui::draw_glyphs(float x, float y, std::string_view text, const glm::vec4& color, Align align, TextSize size,
                     const UiReliefStyle* relief) noexcept
{
    Impl& u = *impl_;
    if (text.empty() || u.atlas_px_height <= 0 || u.pixels_per_unit <= 0.0f || u.atlas_width <= 0 ||
        u.atlas_height <= 0) {
        return;
    }
    const std::size_t sized = size_index(size);
    const float width = text_width(text, size);
    float cursor = x;
    switch (align) {
    case Align::Left:
        break;
    case Align::Center:
        cursor -= width * 0.5f;
        break;
    case Align::Right:
        cursor -= width;
        break;
    }
    const float baseline = y + u.ascent_units[sized];
    const float inv_px = 1.0f / u.pixels_per_unit;
    const float inv_width = 1.0f / static_cast<float>(u.atlas_width);
    const float inv_height = 1.0f / static_cast<float>(u.atlas_height);
    for (std::size_t at = 0; at < text.size();) {
        const Codepoint codepoint = decode_utf8(text, at);
        at = codepoint.next;
        const stbtt_packedchar& glyph = u.glyphs[glyph_index(codepoint.value, sized)];
        const float advance = u.advance_px(codepoint.value, sized);
        const float left = cursor + ((advance - glyph.xadvance) * 0.5f * inv_px); // a narrow digit, centred in its cell
        const float x0 = left + (glyph.xoff * inv_px);
        const float y0 = baseline + (glyph.yoff * inv_px);
        const float x1 = left + (glyph.xoff2 * inv_px);
        const float y1 = baseline + (glyph.yoff2 * inv_px);
        if (x1 > x0 && y1 > y0) {
            const glm::vec2 uv0{static_cast<float>(glyph.x0) * inv_width, static_cast<float>(glyph.y0) * inv_height};
            const glm::vec2 uv1{static_cast<float>(glyph.x1) * inv_width, static_cast<float>(glyph.y1) * inv_height};
            u.add_quad({.position = {x0, y0},
                        .uv = uv0,
                        .color = color,
                        .frame_color = relief != nullptr ? relief->rim : glm::vec4{0.0f},
                        .shape = relief != nullptr ? glm::vec4{uv0, uv1} : glm::vec4{0.0f},
                        .kind = relief != nullptr ? glm::vec4{kKindRelief, u.pixels_per_unit, 0.0f,
                                                              std::clamp(relief->grain, 0.0f, 1.0f)}
                                                  : glm::vec4{kKindGlyph, 0.0f, 0.0f, 0.0f}},
                       {.position = {x1, y1}, .uv = uv1, .color = color});
        }
        cursor += advance * inv_px;
    }
}

void Ui::record(void* user, VkCommandBuffer cmd) noexcept
{
    auto* ui = static_cast<Ui*>(user);
    Impl& u = *ui->impl_;
    if (u.vertex_count == 0 || u.atlas_px_height <= 0 || !u.atlas || !u.pipeline_ok) {
        return;
    }
    Buffer& buffer = u.buffers[u.buffer_index];
    const std::size_t bytes = u.vertex_count * sizeof(UiVertex);
    const auto vertices = std::span<const std::byte>{reinterpret_cast<const std::byte*>(u.vertices.data()), bytes};
    if (buffer.write(vertices) != VK_SUCCESS) {
        log::error("UI: uploading vertices failed");
        return;
    }
    const std::array<VkImageView, 4> views{u.atlas.view(), u.icons.view(), u.pictures.view(), u.extra_picture.view()};
    std::array<VkDescriptorImageInfo, 4> infos{};
    std::array<VkWriteDescriptorSet, 4> writes{};
    for (std::uint32_t i = 0; i < writes.size(); ++i) {
        infos[i] = {.sampler = u.sampler.handle(),
                    .imageView = views[i],
                    .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        writes[i] = {.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
                     .dstBinding = i,
                     .descriptorCount = 1,
                     .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                     .pImageInfo = &infos[i]};
    }
    const glm::vec2 viewport_units{u.width_units, kHeightUnits};
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, u.pipeline.handle());
    vkCmdPushDescriptorSetKHR(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, u.pipeline.layout(), 0,
                              static_cast<std::uint32_t>(writes.size()), writes.data());
    vkCmdPushConstants(cmd, u.pipeline.layout(), VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                       sizeof(viewport_units), &viewport_units);
    const VkBuffer handle = buffer.handle();
    constexpr VkDeviceSize kOffset = 0;
    vkCmdBindVertexBuffers(cmd, 0, 1, &handle, &kOffset);
    vkCmdDraw(cmd, static_cast<std::uint32_t>(u.vertex_count), 1, 0, 0);
}

} // namespace kiln
