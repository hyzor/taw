#include "kiln/ui/ui.hpp"

#include "kiln/core/log.hpp"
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
// covering the HUD, course names and the middle dot; Medium and Large only printable ASCII (space .. ~), which keeps
// their large glyphs from growing the atlas past what a 4K target needs.
constexpr int kFirstCodepoint = 32;
constexpr int kSizeCount = 3;
constexpr std::array<float, kSizeCount> kSizeScale{1.0f, 1.75f, 3.5f};
constexpr std::array<int, kSizeCount> kSizeGlyphCount{224, 95, 95};
constexpr std::array<int, kSizeCount> kSizeGlyphOffset{0, 224, 224 + 95};
constexpr int kGlyphCount = 224 + 95 + 95;
constexpr int kAtlasMinSize = 256;
constexpr int kAtlasMaxSize = 4096; // only reached by very tall targets (8K): sizes are tried from the smallest
constexpr std::size_t kVerticesPerQuad = 6;

struct UiVertex {
    glm::vec2 position; // units from the target's top-left
    glm::vec2 uv;       // atlas coordinates; u < 0 marks a solid quad
    glm::vec4 color;    // straight linear RGBA
};
static_assert(sizeof(UiVertex) == 32, "UiVertex must match ui.vert's interleaved layout");

struct SizeMetrics {
    float ascent_px = 0.0f;
    float line_height_px = 0.0f;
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

std::expected<BuiltAtlas, std::string> build_atlas(std::span<const std::byte> font, int pixel_height)
{
    if (font.empty() || font.size() > (std::size_t{1} << 24)) {
        return std::unexpected(std::string{"invalid font data size"});
    }
    const auto* bytes = reinterpret_cast<const unsigned char*>(font.data());
    stbtt_fontinfo info{};
    const int offset = stbtt_GetFontOffsetForIndex(bytes, 0);
    if (offset < 0 || stbtt_InitFont(&info, bytes, offset) == 0) {
        return std::unexpected(std::string{"not a valid TrueType font"});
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
        std::array<stbtt_pack_range, kSizeCount> ranges{};
        for (std::size_t i = 0; i < ranges.size(); ++i) {
            ranges[i] = stbtt_pack_range{
                .font_size = size_pixel_height(pixel_height, i),
                .first_unicode_codepoint_in_range = kFirstCodepoint,
                .array_of_unicode_codepoints = nullptr,
                .num_chars = kSizeGlyphCount[i],
                .chardata_for_range = &built.glyphs[static_cast<std::size_t>(kSizeGlyphOffset[i])],
                .h_oversample = 0,
                .v_oversample = 0,
            };
        }
        const int packed = stbtt_PackFontRanges(&context, bytes, 0, ranges.data(), kSizeCount);
        stbtt_PackEnd(&context);
        if (packed == 0) {
            continue;
        }
        int ascent = 0;
        int descent = 0;
        stbtt_GetFontVMetrics(&info, &ascent, &descent, nullptr);
        for (std::size_t i = 0; i < built.metrics.size(); ++i) {
            const float scale = stbtt_ScaleForPixelHeight(&info, size_pixel_height(pixel_height, i));
            built.metrics[i] = {.ascent_px = static_cast<float>(ascent) * scale,
                                .line_height_px = static_cast<float>(ascent - descent) * scale};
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
    if (codepoint < static_cast<char32_t>(kFirstCodepoint) ||
        codepoint >= static_cast<char32_t>(kFirstCodepoint + kSizeGlyphCount[size])) {
        codepoint = U'?';
    }
    return static_cast<std::size_t>(kSizeGlyphOffset[size]) + static_cast<std::size_t>(codepoint) -
           static_cast<std::size_t>(kFirstCodepoint);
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
    std::array<Buffer, Renderer::kFramesInFlight> buffers;
    std::vector<std::byte> font;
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

    float pixels_per_unit = 1.0f;
    float width_units = 0.0f;
    std::array<float, kSizeCount> ascent_units{};
    std::array<float, kSizeCount> line_height_units{};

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
        const std::array<VkVertexInputAttributeDescription, 3> attributes{{
            {.location = 0, .binding = 0, .format = VK_FORMAT_R32G32_SFLOAT, .offset = offsetof(UiVertex, position)},
            {.location = 1, .binding = 0, .format = VK_FORMAT_R32G32_SFLOAT, .offset = offsetof(UiVertex, uv)},
            {.location = 2,
             .binding = 0,
             .format = VK_FORMAT_R32G32B32A32_SFLOAT,
             .offset = offsetof(UiVertex, color)},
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

    [[nodiscard]] std::expected<void, std::string> rebuild_atlas(int pixel_height)
    {
        auto built = build_atlas(font, pixel_height);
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

    void add_quad(float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1,
                  const glm::vec4& color) noexcept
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
        v[0] = {.position = {x0, y0}, .uv = {u0, v0}, .color = color};
        v[1] = {.position = {x1, y0}, .uv = {u1, v0}, .color = color};
        v[2] = {.position = {x1, y1}, .uv = {u1, v1}, .color = color};
        v[3] = {.position = {x0, y0}, .uv = {u0, v0}, .color = color};
        v[4] = {.position = {x1, y1}, .uv = {u1, v1}, .color = color};
        v[5] = {.position = {x0, y1}, .uv = {u0, v1}, .color = color};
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

std::expected<std::unique_ptr<Ui>, std::string> Ui::create(Renderer& renderer, std::span<const std::byte> font_ttf,
                                                            UiDesc desc)
{
    if (desc.max_quads == 0) {
        return std::unexpected(std::string{"UI: max_quads must be at least 1"});
    }
    const auto* font_bytes = reinterpret_cast<const unsigned char*>(font_ttf.data());
    stbtt_fontinfo info{};
    if (font_ttf.empty() || font_ttf.size() > (std::size_t{1} << 24)) {
        return std::unexpected(std::string{"UI: empty or oversized font data"});
    }
    const int font_offset = stbtt_GetFontOffsetForIndex(font_bytes, 0);
    if (font_offset < 0 || stbtt_InitFont(&info, font_bytes, font_offset) == 0) {
        return std::unexpected(std::string{"UI: not a valid TrueType font"});
    }

    const GpuContext& gpu = renderer.gpu();
    auto impl = std::make_unique<Impl>();
    impl->gpu = &gpu;
    impl->renderer = &renderer;
    impl->max_quads = desc.max_quads;
    impl->font.assign(font_ttf.begin(), font_ttf.end());
    impl->vertices.resize(static_cast<std::size_t>(desc.max_quads) * kVerticesPerQuad);

    const VkDescriptorSetLayoutBinding atlas_binding{
        .binding = 0,
        .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        .descriptorCount = 1,
        .stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT,
    };
    auto set_layout = DescriptorSetLayout::create_push(gpu, std::span{&atlas_binding, 1}, "ui");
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

float Ui::cap_height(TextSize size) const noexcept
{
    const Impl& u = *impl_;
    if (u.atlas_px_height <= 0 || u.pixels_per_unit <= 0.0f) {
        return 0.0f;
    }
    // The packed 'H' reaches from the baseline up to the capital height (yoff is its top, negative is up).
    return -u.glyphs[glyph_index(U'H', size_index(size))].yoff / u.pixels_per_unit;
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
        width += u.glyphs[glyph_index(codepoint.value, size_index(size))].xadvance / u.pixels_per_unit;
    }
    return width;
}

std::uint32_t Ui::dropped_quads() const noexcept
{
    return impl_->dropped;
}

void Ui::panel(float x, float y, float width, float height, const glm::vec4& color) noexcept
{
    if (width <= 0.0f || height <= 0.0f) {
        return;
    }
    impl_->add_quad(x, y, x + width, y + height, -1.0f, -1.0f, -1.0f, -1.0f, color);
}

void Ui::text(float x, float y, std::string_view text, const glm::vec4& color, Align align, TextSize size) noexcept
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
        const float x0 = cursor + (glyph.xoff * inv_px);
        const float y0 = baseline + (glyph.yoff * inv_px);
        const float x1 = cursor + (glyph.xoff2 * inv_px);
        const float y1 = baseline + (glyph.yoff2 * inv_px);
        if (x1 > x0 && y1 > y0) {
            u.add_quad(x0, y0, x1, y1, static_cast<float>(glyph.x0) * inv_width,
                       static_cast<float>(glyph.y0) * inv_height, static_cast<float>(glyph.x1) * inv_width,
                       static_cast<float>(glyph.y1) * inv_height, color);
        }
        cursor += glyph.xadvance * inv_px;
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
    const VkDescriptorImageInfo atlas_info{
        .sampler = u.sampler.handle(),
        .imageView = u.atlas.view(),
        .imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
    };
    const VkWriteDescriptorSet write{
        .sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
        .dstBinding = 0,
        .descriptorCount = 1,
        .descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
        .pImageInfo = &atlas_info,
    };
    const glm::vec2 viewport_units{u.width_units, kHeightUnits};
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, u.pipeline.handle());
    vkCmdPushDescriptorSetKHR(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, u.pipeline.layout(), 0, 1, &write);
    vkCmdPushConstants(cmd, u.pipeline.layout(), VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                       sizeof(viewport_units), &viewport_units);
    const VkBuffer handle = buffer.handle();
    constexpr VkDeviceSize kOffset = 0;
    vkCmdBindVertexBuffers(cmd, 0, 1, &handle, &kOffset);
    vkCmdDraw(cmd, static_cast<std::uint32_t>(u.vertex_count), 1, 0, 0);
}

} // namespace kiln
