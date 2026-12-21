#include "hud.hpp"

#include <kiln/core/utf8.hpp>
#include <kiln/ui/ui.hpp>

#include <glm/vec4.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <format>
#include <system_error>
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
// Splits: ahead in the record's green, behind in a clear red, even in the quiet status colour.
constexpr glm::vec4 kBehindColor{0.86f, 0.20f, 0.16f, 1.0f};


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

void draw_running(kiln::Ui& ui, std::string_view course_name, const Run& run, bool counts_falls,
                  std::optional<std::int64_t> split)
{
    std::array<char, 32> time_buffer{};
    const std::string_view time = format_hud_time(time_buffer, run);
    std::array<char, 32> split_buffer{};
    const std::string_view split_text = split.has_value() ? format_split(split_buffer, *split) : std::string_view{};
    std::array<char, 32> falls_buffer{};
    const std::string_view falls =
        counts_falls && run.falls() > 0 ? format_hud_falls(falls_buffer, run.falls()) : std::string_view{};

    const float line = ui.line_height();
    const float time_line = ui.line_height(TextSize::Medium);
    const float width = std::max({ui.text_width(course_name), clock_width(ui, time, TextSize::Medium),
                                  ui.text_width(split_text), ui.text_width(falls)});
    const float height = line + kLineGap + time_line + (split_text.empty() ? 0.0f : kLineGap + line) +
                         (falls.empty() ? 0.0f : kLineGap + line) + (2.0f * kPadY);
    ui.panel(kMargin, kMargin, width + (2.0f * kPadX), height, kPanelColor);
    float y = kMargin + kPadY;
    ui.text(kMargin + kPadX, y, course_name, kStatusColor);
    y += line + kLineGap;
    draw_clock(ui, kMargin + kPadX, y, time, kTitleColor, TextSize::Medium);
    y += time_line + kLineGap;
    if (split.has_value()) {
        ui.text(kMargin + kPadX, y, split_text, split_color(*split));
        y += line + kLineGap;
    }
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
    // The split against that best, between the time and the best (PLAN 10.8b). Not on a record: its line above
    // already says what it gained, to the millisecond.
    const std::optional<std::int64_t> split =
        finish.previous_best.has_value() && !finish.new_best
            ? split_hundredths(run.seconds(), *finish.previous_best)
            : std::nullopt;
    std::array<char, 32> split_buffer{};
    const std::string_view split_text = split.has_value() ? format_split(split_buffer, *split) : std::string_view{};
    std::array<char, 32> falls_buffer{};
    const std::string_view falls = counts_falls ? format_hud_falls(falls_buffer, run.falls()) : std::string_view{};
    // The medal earned, and under it the time the next one needs (PLAN 10.5). The creator's medal isn't announced.
    const Medal medal = finish.medals.has_value() ? medal_for(run.seconds(), *finish.medals) : Medal::None;
    std::array<char, 32> medal_buffer{};
    const std::string_view medal_text =
        medal == Medal::None ? std::string_view{}
        : medal == Medal::Creator
            ? std::string_view{"Creator's time beaten!"}
            : written(medal_buffer,
                      std::format_to_n(medal_buffer.data(), static_cast<std::ptrdiff_t>(medal_buffer.size()),
                                       "{} medal", medal_name(medal)));
    const std::optional<MedalGoal> goal = finish.medals.has_value() ? next_medal(medal, *finish.medals) : std::nullopt;
    std::array<char, 48> goal_buffer{};
    const std::string_view goal_text =
        goal.has_value()
            ? written(goal_buffer,
                      std::format_to_n(goal_buffer.data(), static_cast<std::ptrdiff_t>(goal_buffer.size()),
                                       "{} medal: {:.2f} s", medal_name(goal->medal), goal->seconds))
            : std::string_view{};
    const float medal_rows = (medal_text.empty() ? 0.0f : ui.line_height(TextSize::Medium) + kCardRowGap) +
                             (goal_text.empty() ? 0.0f : ui.line_height() + kCardRowGap);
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
    const float split_width = split_text.empty() ? 0.0f : kBestGap + ui.text_width(split_text);
    const float best_width = split_width + (best.empty() ? 0.0f : kBestGap + ui.text_width(best));
    float hints_width = 0.0f;
    for (const Piece& piece : hints) {
        hints_width += ui.text_width(piece.text) + piece.gap_after;
    }
    const float record_width = banner.empty() ? 0.0f : ui.text_width(banner, TextSize::Medium);
    const float content_width = std::max({ui.text_width(kTitle, TextSize::Large), record_width, time_width + best_width,
                                          ui.text_width(falls), ui.text_width(medal_text, TextSize::Medium),
                                          ui.text_width(goal_text), hints_width});
    const float width = content_width + (2.0f * kCardPadX);
    const float record_rows = banner.empty() ? 0.0f : medium_line + kCardRowGap;
    const float height = title_line + kCardRowGap + record_rows + medium_line + falls_rows + medal_rows + kCardHintGap +
                         line + (2.0f * kCardPadY);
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
    // The time, its split and the previous best are centred as one group, the smaller texts on the time's baseline.
    const float time_x = centre - ((time_width + best_width) * 0.5f);
    draw_clock(ui, time_x, y, time, kTitleColor, TextSize::Medium);
    const float small_y = y + ui.ascent(TextSize::Medium) - ui.ascent();
    float beside_x = time_x + time_width + kBestGap;
    if (split.has_value()) {
        ui.text(beside_x, small_y, split_text, split_color(*split));
        beside_x += ui.text_width(split_text) + kBestGap;
    }
    if (!best.empty()) {
        ui.text(beside_x, small_y, best, kStatusColor);
    }
    y += medium_line;
    if (!falls.empty()) {
        y += kCardRowGap;
        ui.text(centre, y, falls, kStatusColor, Align::Center);
        y += line;
    }
    if (!medal_text.empty()) {
        y += kCardRowGap;
        ui.text(centre, y, medal_text, medal_color(medal), Align::Center, TextSize::Medium);
        y += medium_line;
    }
    if (!goal_text.empty()) {
        y += kCardRowGap;
        ui.text(centre, y, goal_text, kStatusColor, Align::Center);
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

glm::vec4 medal_color(Medal medal) noexcept
{
    switch (medal) {
    case Medal::None:
        break;
    case Medal::Bronze:
        return {0.62f, 0.27f, 0.10f, 1.0f};
    case Medal::Silver:
        return {0.62f, 0.67f, 0.74f, 1.0f};
    case Medal::Gold:
        return {1.0f, 0.62f, 0.08f, 1.0f};
    case Medal::Creator:
        return {0.20f, 0.80f, 0.75f, 1.0f};
    }
    return kStatusColor;
}

glm::vec4 split_color(std::int64_t hundredths) noexcept
{
    if (hundredths < 0) {
        return kRecordColor;
    }
    return hundredths > 0 ? kBehindColor : kStatusColor;
}

namespace {

// `seconds` in hundredths, rounded exactly as "{:.2f}" shows it: to_chars is the conversion std::format uses, while
// llround(seconds * 100) can round a tie the other way (41 s + 6 ticks shows "41.02" but its product rounds to
// 4103). 19 characters hold at most "9999999999999999.99", so the digits never overflow and two such values subtract
// safely; a longer (or not finite) value has none: no split rather than a wrapped one.
std::optional<std::int64_t> shown_hundredths(double seconds) noexcept
{
    if (!std::isfinite(seconds)) {
        return std::nullopt; // to_chars would write "inf" or "nan"
    }
    std::array<char, 19> text{};
    const auto [end, error] =
        std::to_chars(text.data(), text.data() + text.size(), std::abs(seconds), std::chars_format::fixed, 2);
    if (error != std::errc{}) {
        return std::nullopt;
    }
    std::int64_t hundredths = 0;
    for (const char* digit = text.data(); digit != end; ++digit) {
        if (*digit != '.') {
            hundredths = (hundredths * 10) + (*digit - '0');
        }
    }
    return std::signbit(seconds) ? -hundredths : hundredths;
}

} // namespace

std::optional<std::int64_t> split_hundredths(double seconds, double reference) noexcept
{
    const std::optional<std::int64_t> shown = shown_hundredths(seconds);
    const std::optional<std::int64_t> shown_reference = shown_hundredths(reference);
    if (!shown.has_value() || !shown_reference.has_value()) {
        return std::nullopt;
    }
    return *shown - *shown_reference;
}

std::string_view format_split(std::span<char> buffer, std::int64_t hundredths)
{
    if (buffer.empty()) {
        return {};
    }
    const auto size = static_cast<std::ptrdiff_t>(buffer.size());
    if (hundredths == 0) {
        return written(buffer, std::format_to_n(buffer.data(), size, "±0.00 s"));
    }
    // Unsigned magnitude: no overflow even for the most negative value.
    const std::uint64_t magnitude =
        hundredths < 0 ? 0U - static_cast<std::uint64_t>(hundredths) : static_cast<std::uint64_t>(hundredths);
    return written(buffer, std::format_to_n(buffer.data(), size, "{}{}.{:02} s", hundredths < 0 ? '-' : '+',
                                            magnitude / 100U, magnitude % 100U));
}

void draw_hud(kiln::Ui& ui, std::string_view course_name, const Run& run, bool counts_falls, const HudFinish& finish,
              std::optional<std::int64_t> split)
{
    if (run.state() == RunState::Finished) {
        draw_finish(ui, run, counts_falls, finish);
    } else {
        draw_running(ui, course_name, run, counts_falls, split);
    }
}

} // namespace taw
