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
constexpr float kHintSpacing = 48.0f;

// The clock's unit sits closer to its number than a space would put it.
constexpr std::string_view kSecondsUnit = "s";
constexpr float kUnitGap = 4.0f;

// Linear colours on the sRGB swapchain: a quiet dark slate panel, warm off-white text and a clear green record.
constexpr glm::vec4 kPanelColor{0.008f, 0.010f, 0.014f, 0.78f};
constexpr glm::vec4 kCardColor{0.008f, 0.010f, 0.014f, 0.72f};
constexpr glm::vec4 kTitleColor{0.86f, 0.84f, 0.78f, 1.0f};
constexpr glm::vec4 kStatusColor{0.68f, 0.67f, 0.63f, 1.0f};
constexpr glm::vec4 kRecordColor{0.22f, 0.78f, 0.28f, 1.0f};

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

void draw_running(kiln::Ui& ui, std::string_view course_name, const Run& run)
{
    std::array<char, 32> time_buffer{};
    const std::string_view time = format_hud_time(time_buffer, run);
    std::array<char, 32> falls_buffer{};
    const std::string_view falls = run.falls() > 0 ? format_hud_falls(falls_buffer, run.falls()) : std::string_view{};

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

void draw_finish(kiln::Ui& ui, const Run& run, const HudFinish& finish)
{
    constexpr std::string_view kTitle = "Finish!";
    constexpr std::string_view kRecord = "New record!";
    constexpr std::string_view kRetry = "R to restart";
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
    const std::string_view falls = format_hud_falls(falls_buffer, run.falls());
    // After the last course there is no next one: the menu (Esc) is where to pick another.
    const std::string_view next = finish.enter_next ? "Enter for the next course" : "Esc for the menu";

    const float title_line = ui.line_height(TextSize::Large);
    const float medium_line = ui.line_height(TextSize::Medium);
    const float line = ui.line_height();
    const float time_width = clock_width(ui, time, TextSize::Medium);
    const float best_width = best.empty() ? 0.0f : kBestGap + ui.text_width(best);
    const float hints_width = ui.text_width(kRetry) + kHintSpacing + ui.text_width(next);
    const float record_width = finish.new_best ? ui.text_width(kRecord, TextSize::Medium) : 0.0f;
    const float content_width = std::max({ui.text_width(kTitle, TextSize::Large), record_width, time_width + best_width,
                                          ui.text_width(falls), hints_width});
    const float width = content_width + (2.0f * kCardPadX);
    const float record_rows = finish.new_best ? medium_line + kCardRowGap : 0.0f;
    const float height = title_line + kCardRowGap + record_rows + medium_line + kCardRowGap + line + kCardHintGap +
                         line + (2.0f * kCardPadY);
    const float centre = ui.width_units() * 0.5f;
    const float x = centre - (width * 0.5f);
    float y = (kiln::Ui::kHeightUnits - height) * 0.5f;

    ui.panel(x, y, width, height, kCardColor);
    y += kCardPadY;
    ui.text(centre, y, kTitle, kTitleColor, Align::Center, TextSize::Large);
    y += title_line + kCardRowGap;
    if (finish.new_best) {
        ui.text(centre, y, kRecord, kRecordColor, Align::Center, TextSize::Medium);
        y += medium_line + kCardRowGap;
    }
    // The time and the previous best are centred as one group; the smaller best shares the time's visible middle
    // (half the capital height above the baseline), not its line box, whose descender room would lift it.
    const float time_x = centre - ((time_width + best_width) * 0.5f);
    draw_clock(ui, time_x, y, time, kTitleColor, TextSize::Medium);
    if (!best.empty()) {
        const float middle = y + ui.ascent(TextSize::Medium) - (ui.cap_height(TextSize::Medium) * 0.5f);
        ui.text(time_x + time_width + kBestGap, middle - ui.ascent() + (ui.cap_height() * 0.5f), best, kStatusColor);
    }
    y += medium_line + kCardRowGap;
    ui.text(centre, y, falls, kStatusColor, Align::Center);
    y += line + kCardHintGap;
    const float hints_x = centre - (hints_width * 0.5f);
    ui.text(hints_x, y, kRetry, kTitleColor);
    ui.text(hints_x + hints_width, y, next, kTitleColor, Align::Right);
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

void draw_hud(kiln::Ui& ui, std::string_view course_name, const Run& run, const HudFinish& finish)
{
    if (run.state() == RunState::Finished) {
        draw_finish(ui, run, finish);
    } else {
        draw_running(ui, course_name, run);
    }
}

} // namespace taw
