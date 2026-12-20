#include "hud.hpp"

#include <kiln/core/utf8.hpp>
#include <kiln/ui/ui.hpp>

#include <glm/vec4.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <format>
#include <utility>

namespace taw {
namespace {

using TextSize = kiln::Ui::TextSize;
using Align = kiln::Ui::Align;

// Layout in Kiln UI units (1 unit = 1/1080 of the window height, so the same proportions at every resolution).
constexpr float kMargin = 24.0f;
constexpr float kPadX = 18.0f;
constexpr float kPadY = 12.0f;
constexpr float kLineGap = 2.0f;
// The finish card: roomier, its rows further apart, the previous best a gap right of the time.
constexpr float kCardPadX = 56.0f;
constexpr float kCardPadY = 32.0f;
constexpr float kCardRowGap = 10.0f;
constexpr float kCardHintGap = 22.0f;
constexpr float kBestGap = 16.0f;
constexpr float kHintGap = 28.0f;

// The clock's unit sits closer to its number than a space would put it.
constexpr std::string_view kSecondsUnit = "s";
constexpr float kUnitGap = 4.0f;

// Linear colours on the sRGB swapchain: a quiet dark slate panel, warm off-white text and a clear green record.
constexpr glm::vec4 kPanelColor{0.008f, 0.010f, 0.014f, 0.78f};
constexpr glm::vec4 kCardColor{0.008f, 0.010f, 0.014f, 0.72f};
constexpr glm::vec4 kTitleColor{0.86f, 0.84f, 0.78f, 1.0f};
constexpr glm::vec4 kStatusColor{0.68f, 0.67f, 0.63f, 1.0f};
constexpr glm::vec4 kRecordColor{0.22f, 0.78f, 0.28f, 1.0f};
constexpr glm::vec4 kKeyColor{0.95f, 0.66f, 0.26f, 1.0f}; // keys in hints: a warm amber, apart from the text

// What std::format_to_n wrote into `buffer`, without a UTF-8 character split by truncation.
std::string_view written(std::span<char> buffer, const std::format_to_n_result<char*>& result)
{
    const std::string_view text{buffer.data(), static_cast<std::size_t>(result.out - buffer.data())};
    return std::cmp_greater(result.size, buffer.size()) ? kiln::utf8::drop_split_character(text) : text;
}

// The clock's width and drawing: the number from format_hud_time(), then the unit a kUnitGap right of it.
float clock_width(const kiln::Ui& ui, std::string_view number, TextSize size) noexcept
{
    return ui.text_width(number, size) + kUnitGap + ui.text_width(kSecondsUnit, size);
}

void draw_clock(kiln::Ui& ui, float x, float y, std::string_view number, const glm::vec4& color, TextSize size)
{
    ui.text(x, y, number, color, Align::Left, size);
    ui.text(x + ui.text_width(number, size) + kUnitGap, y, kSecondsUnit, color, Align::Left, size);
}

void draw_running(kiln::Ui& ui, std::string_view course_name, const Run& run, bool counts_falls)
{
    std::array<char, 32> time_buffer{};
    const std::string_view time = format_hud_time(time_buffer, run);
    std::array<char, 32> falls_buffer{};
    const std::string_view falls =
        counts_falls && run.falls() > 0 ? format_hud_falls(falls_buffer, run.falls()) : std::string_view{};

    const float line = ui.line_height();
    const float time_line = ui.line_height(TextSize::Medium);
    const float width =
        std::max({ui.text_width(course_name), clock_width(ui, time, TextSize::Medium), ui.text_width(falls)});
    const float height = line + kLineGap + time_line + (falls.empty() ? 0.0f : kLineGap + line) + (2.0f * kPadY);
    ui.panel(kMargin, kMargin, width + (2.0f * kPadX), height, kPanelColor);
    float y = kMargin + kPadY;
    ui.text(kMargin + kPadX, y, course_name, kStatusColor);
    y += line + kLineGap;
    draw_clock(ui, kMargin + kPadX, y, time, kTitleColor, TextSize::Medium);
    y += time_line + kLineGap;
    if (!falls.empty()) {
        ui.text(kMargin + kPadX, y, falls, kStatusColor);
    }
}

} // namespace

std::string_view format_record_gain(std::span<char> buffer, double seconds, std::uint32_t falls,
                                    std::optional<double> previous_seconds, std::uint32_t previous_falls)
{
    if (!previous_seconds.has_value()) {
        return written(buffer, std::format_to_n(buffer.data(), static_cast<std::ptrdiff_t>(buffer.size()),
                                                "New record!"));
    }
    if (seconds < *previous_seconds) {
        return written(buffer, std::format_to_n(buffer.data(), static_cast<std::ptrdiff_t>(buffer.size()),
                                                "New record! -{:.3f} s", *previous_seconds - seconds));
    }
    const std::uint32_t saved = previous_falls > falls ? previous_falls - falls : 0;
    return written(buffer, std::format_to_n(buffer.data(), static_cast<std::ptrdiff_t>(buffer.size()),
                                            "New record! {} {} fewer", saved, saved == 1 ? "fall" : "falls"));
}

namespace {

void draw_finish(kiln::Ui& ui, const Run& run, bool counts_falls, const HudFinish& finish)
{
    constexpr std::string_view kTitle = "Finish!";
    constexpr std::string_view kTuned = "Tuned run: not saved";
    // One line under the title: a tuned run's notice, else a new record's, with what it gained.
    std::array<char, 48> record_buffer{};
    const std::string_view record =
        finish.new_best ? format_record_gain(record_buffer, run.seconds(), run.falls(), finish.previous_best,
                                             finish.previous_falls)
                        : std::string_view{};
    const std::string_view banner = finish.tuned ? kTuned : record;
    const glm::vec4 banner_color = finish.tuned ? kStatusColor : kRecordColor;
    std::array<char, 32> time_buffer{};
    const std::string_view time = format_hud_time(time_buffer, run);
    // The best as it was before this finish, beside the time: the record beaten ("Previous best"), or the one still
    // to beat ("Best").
    std::array<char, 40> best_buffer{};
    const std::string_view best =
        finish.previous_best.has_value()
            ? written(best_buffer, std::format_to_n(best_buffer.data(), static_cast<std::ptrdiff_t>(best_buffer.size()),
                                                    "({} {:.2f} s)", finish.new_best ? "Previous best" : "Best",
                                                    *finish.previous_best))
            : std::string_view{};
    std::array<char, 32> falls_buffer{};
    const std::string_view falls = counts_falls ? format_hud_falls(falls_buffer, run.falls()) : std::string_view{};
    const float falls_rows = falls.empty() ? 0.0f : ui.line_height() + kCardRowGap;
    // "R to restart", a gap, "Enter for next course", the keys in their own colour. After the last course there is no
    // next one: the menu (Esc) is where to pick another.
    struct Piece {
        std::string_view text;
        glm::vec4 color;
        float gap_after = 0.0f; // the space between the two hints
    };
    const std::array<Piece, 4> hints{{
        {.text = "R", .color = kKeyColor},
        {.text = " to restart", .color = kStatusColor, .gap_after = kHintGap},
        {.text = finish.enter_next ? "Enter" : "Esc", .color = kKeyColor},
        {.text = finish.enter_next ? " for next course" : " for the menu", .color = kStatusColor},
    }};

    const float title_line = ui.line_height(TextSize::Large);
    const float medium_line = ui.line_height(TextSize::Medium);
    const float line = ui.line_height();
    const float time_width = clock_width(ui, time, TextSize::Medium);
    const float best_width = best.empty() ? 0.0f : kBestGap + ui.text_width(best);
    float hints_width = 0.0f;
    for (const Piece& piece : hints) {
        hints_width += ui.text_width(piece.text) + piece.gap_after;
    }
    const float record_width = banner.empty() ? 0.0f : ui.text_width(banner, TextSize::Medium);
    const float content_width = std::max({ui.text_width(kTitle, TextSize::Large), record_width, time_width + best_width,
                                          ui.text_width(falls), hints_width});
    const float width = content_width + (2.0f * kCardPadX);
    const float record_rows = banner.empty() ? 0.0f : medium_line + kCardRowGap;
    const float height = title_line + kCardRowGap + record_rows + medium_line + falls_rows + kCardHintGap + line +
                         (2.0f * kCardPadY);
    const float centre = ui.width_units() * 0.5f;
    const float x = centre - (width * 0.5f);
    float y = (kiln::Ui::kHeightUnits - height) * 0.5f;

    ui.panel(x, y, width, height, kCardColor);
    y += kCardPadY;
    ui.text(centre, y, kTitle, kTitleColor, Align::Center, TextSize::Large);
    y += title_line + kCardRowGap;
    if (!banner.empty()) {
        ui.text(centre, y, banner, banner_color, Align::Center, TextSize::Medium);
        y += medium_line + kCardRowGap;
    }
    // The time and the previous best are centred as one group, the smaller best on the time's baseline.
    const float time_x = centre - ((time_width + best_width) * 0.5f);
    draw_clock(ui, time_x, y, time, kTitleColor, TextSize::Medium);
    if (!best.empty()) {
        ui.text(time_x + time_width + kBestGap, y + ui.ascent(TextSize::Medium) - ui.ascent(), best, kStatusColor);
    }
    y += medium_line;
    if (!falls.empty()) {
        y += kCardRowGap;
        ui.text(centre, y, falls, kStatusColor, Align::Center);
        y += line;
    }
    y += kCardHintGap;
    float hint_x = centre - (hints_width * 0.5f);
    for (const Piece& piece : hints) {
        ui.text(hint_x, y, piece.text, piece.color);
        hint_x += ui.text_width(piece.text) + piece.gap_after;
    }
}

} // namespace

std::string_view format_hud_time(std::span<char> buffer, const Run& run)
{
    if (buffer.empty()) {
        return {};
    }
    const auto size = static_cast<std::ptrdiff_t>(buffer.size());
    if (run.state() == RunState::Finished) {
        return written(buffer, std::format_to_n(buffer.data(), size, "{:.2f}", run.seconds()));
    }
    // Tenths, rounded down, so the shown time never runs ahead of the clock (as format_run_title()).
    return written(buffer, std::format_to_n(buffer.data(), size, "{:.1f}", std::floor(run.seconds() * 10.0) / 10.0));
}

std::string_view format_hud_falls(std::span<char> buffer, std::uint32_t falls)
{
    if (buffer.empty()) {
        return {};
    }
    const auto size = static_cast<std::ptrdiff_t>(buffer.size());
    if (falls == 0) {
        return written(buffer, std::format_to_n(buffer.data(), size, "No falls"));
    }
    return written(buffer, std::format_to_n(buffer.data(), size, "{} {}", falls, falls == 1 ? "fall" : "falls"));
}

void draw_hud(kiln::Ui& ui, std::string_view course_name, const Run& run, bool counts_falls, const HudFinish& finish)
{
    if (run.state() == RunState::Finished) {
        draw_finish(ui, run, counts_falls, finish);
    } else {
        draw_running(ui, course_name, run, counts_falls);
    }
}

} // namespace taw
