#include "menu.hpp"

#include <glm/vec4.hpp>

#include <algorithm>
#include <array>
#include <format>
#include <string>
#include <utility>

namespace taw {
namespace {

// Layout in Kiln UI units (1 unit = 1/1080 of the window height).
constexpr float kPadX = 28.0f;
constexpr float kPadY = 20.0f;
constexpr float kRowGap = 4.0f;
constexpr float kErrorGap = 12.0f;

constexpr glm::vec4 kPanelColor{0.008f, 0.010f, 0.014f, 0.88f};
constexpr glm::vec4 kTitleColor{0.86f, 0.84f, 0.78f, 1.0f};
constexpr glm::vec4 kTextColor{0.72f, 0.71f, 0.67f, 1.0f};
constexpr glm::vec4 kSelectedColor{0.95f, 0.93f, 0.88f, 1.0f};
constexpr glm::vec4 kSelectedBackground{0.30f, 0.32f, 0.38f, 0.85f};
constexpr glm::vec4 kErrorColor{0.85f, 0.35f, 0.30f, 1.0f};

std::string_view current_suffix(std::size_t index, std::optional<std::size_t> current) noexcept
{
    return current.has_value() && *current == index ? "  · playing" : "";
}

} // namespace

void CourseMenu::move(int delta, std::size_t courses) noexcept
{
    const auto count = static_cast<int>(entry_count(courses));
    int next = static_cast<int>(selected_) + delta;
    next = (next % count + count) % count;
    selected_ = static_cast<std::size_t>(next);
}

CourseMenu::Choice CourseMenu::activate(std::size_t courses) const noexcept
{
    if (selected_ == 0) {
        return {.kind = Kind::Resume};
    }
    if (selected_ <= courses) {
        return {.kind = Kind::Course, .course = selected_ - 1};
    }
    if (selected_ == courses + 1) {
        return {.kind = Kind::Restart};
    }
    return {.kind = Kind::Quit};
}

void CourseMenu::draw(kiln::Ui& ui, std::span<const std::string> course_names,
                      std::optional<std::size_t> current) const
{
    const std::size_t courses = course_names.size();
    const std::size_t rows = entry_count(courses);
    const float line = ui.line_height();
    if (line <= 0.0f) {
        return;
    }

    std::array<std::string, 8> labels{};
    labels[0] = "Resume";
    for (std::size_t i = 0; i < courses; ++i) {
        labels[1 + i] = std::format("{}{}", course_names[i], current_suffix(i, current));
    }
    labels[1 + courses] = "Restart course";
    labels[2 + courses] = "Quit";

    float content_width = ui.text_width("Taw");
    for (std::size_t i = 0; i < rows; ++i) {
        content_width = std::max(content_width, ui.text_width(labels[i]));
    }
    const float error_width = error_.empty() ? 0.0f : ui.text_width(error_);
    content_width = std::max(content_width, error_width);

    const float width = content_width + (2.0f * kPadX);
    const float height = (2.0f * kPadY) + line + kRowGap + (static_cast<float>(rows) * (line + kRowGap)) -
                         kRowGap + (error_.empty() ? 0.0f : kErrorGap + line);
    const float x = (ui.width_units() - width) * 0.5f;
    const float y = (kiln::Ui::kHeightUnits - height) * 0.5f;

    ui.panel(x, y, width, height, kPanelColor);
    ui.text(x + width * 0.5f, y + kPadY, "Taw", kTitleColor, kiln::Ui::Align::Center);
    float row_y = y + kPadY + line + kRowGap;
    for (std::size_t i = 0; i < rows; ++i) {
        if (i == selected_) {
            ui.panel(x + kPadX * 0.5f, row_y - 2.0f, width - kPadX, line + 4.0f, kSelectedBackground);
        }
        ui.text(x + kPadX, row_y, labels[i], i == selected_ ? kSelectedColor : kTextColor);
        row_y += line + kRowGap;
    }
    if (!error_.empty()) {
        ui.text(x + kPadX, row_y - kRowGap + kErrorGap, error_, kErrorColor);
    }
}

} // namespace taw
