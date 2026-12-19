#include "hud.hpp"

#include <kiln/core/utf8.hpp>
#include <kiln/ui/ui.hpp>

#include <glm/vec4.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <format>

namespace taw {
namespace {

// Layout in Kiln UI units (1 unit = 1/1080 of the window height, so the same proportions at every resolution).
constexpr float kMargin = 24.0f;
constexpr float kPadX = 18.0f;
constexpr float kPadY = 12.0f;
constexpr float kLineGap = 2.0f;

// Linear colours on the sRGB swapchain: a quiet dark slate panel and warm off-white text.
constexpr glm::vec4 kPanelColor{0.008f, 0.010f, 0.014f, 0.78f};
constexpr glm::vec4 kTitleColor{0.86f, 0.84f, 0.78f, 1.0f};
constexpr glm::vec4 kStatusColor{0.68f, 0.67f, 0.63f, 1.0f};

const char* falls_word(std::uint32_t falls) noexcept
{
    return falls == 1 ? "fall" : "falls";
}

} // namespace

std::string_view format_hud_status(std::span<char> buffer, const Run& run, bool enter_next)
{
    if (buffer.empty()) {
        return {};
    }
    const auto size = static_cast<std::ptrdiff_t>(buffer.size());
    std::format_to_n_result<char*> result{};
    switch (run.state()) {
    case RunState::Ready:
    case RunState::Running:
        // Tenths, rounded down, so the shown time never runs ahead of the clock (as format_run_title()).
        result = std::format_to_n(buffer.data(), size, "{:.1f} s · {} {}", std::floor(run.seconds() * 10.0) / 10.0,
                                  run.falls(), falls_word(run.falls()));
        break;
    case RunState::Finished:
        if (enter_next) {
            result = std::format_to_n(buffer.data(), size,
                                      "Finished in {:.2f} s · {} {} · R to retry · Enter: next course", run.seconds(),
                                      run.falls(), falls_word(run.falls()));
        } else {
            result = std::format_to_n(buffer.data(), size, "Finished in {:.2f} s · {} {} · R to retry", run.seconds(),
                                      run.falls(), falls_word(run.falls()));
        }
        break;
    }
    const std::string_view written{buffer.data(), static_cast<std::size_t>(result.out - buffer.data())};
    return result.size > size ? kiln::utf8::drop_split_character(written) : written;
}

std::string_view format_hud_best(std::span<char> buffer, const CourseProgress& best, bool new_best)
{
    if (buffer.empty() || !best.best_seconds.has_value()) {
        return {};
    }
    const auto size = static_cast<std::ptrdiff_t>(buffer.size());
    const auto result =
        new_best ? std::format_to_n(buffer.data(), size, "Best {:.2f} s · {} {} · New best", *best.best_seconds,
                                    best.best_falls, falls_word(best.best_falls))
                 : std::format_to_n(buffer.data(), size, "Best {:.2f} s · {} {}", *best.best_seconds, best.best_falls,
                                    falls_word(best.best_falls));
    const std::string_view written{buffer.data(), static_cast<std::size_t>(result.out - buffer.data())};
    return result.size > size ? kiln::utf8::drop_split_character(written) : written;
}

void draw_hud(kiln::Ui& ui, std::string_view course_name, const Run& run, bool enter_next, const CourseProgress* best,
              bool new_best)
{
    std::array<char, 160> status_buffer{};
    const std::string_view status = format_hud_status(status_buffer, run, enter_next);
    std::array<char, 96> best_buffer{};
    const std::string_view best_line =
        best != nullptr ? format_hud_best(best_buffer, *best, new_best) : std::string_view{};
    const bool has_best = !best_line.empty();
    const float content_width =
        std::max({ui.text_width(course_name), ui.text_width(status), has_best ? ui.text_width(best_line) : 0.0f});
    const float line = ui.line_height();
    const float lines = has_best ? 3.0f : 2.0f;
    ui.panel(kMargin, kMargin, content_width + (2.0f * kPadX),
             (lines * line) + ((lines - 1.0f) * kLineGap) + (2.0f * kPadY), kPanelColor);
    ui.text(kMargin + kPadX, kMargin + kPadY, course_name, kTitleColor);
    ui.text(kMargin + kPadX, kMargin + kPadY + line + kLineGap, status, kStatusColor);
    if (has_best) {
        ui.text(kMargin + kPadX, kMargin + kPadY + (2.0f * (line + kLineGap)), best_line, kStatusColor);
    }
}

} // namespace taw
