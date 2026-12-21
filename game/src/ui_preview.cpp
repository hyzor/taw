#include "ui_preview.hpp"

#include "hud.hpp"
#include "progress.hpp"
#include "run.hpp"

#include <kiln/ui/ui.hpp>

#include <algorithm>
#include <array>
#include <cstddef>

namespace taw {
namespace {

constexpr MedalTimes kSampleMedals{.gold = 38.0, .silver = 44.0, .bronze = 55.0, .creator = 35.5};

} // namespace

std::optional<UiPreview> parse_ui_preview(std::string_view name) noexcept
{
    if (name == "hud") {
        return UiPreview::Hud;
    }
    if (name == "finish") {
        return UiPreview::Finish;
    }
    if (name == "finish-slow") {
        return UiPreview::FinishSlow;
    }
    if (name == "menu") {
        return UiPreview::Menu;
    }
    return std::nullopt;
}

void draw_ui_preview(kiln::Ui& ui, UiPreview preview, std::string_view course_name,
                     std::span<const MenuCourse> courses)
{
    if (preview == UiPreview::Menu) {
        // All but the last course finished, one medal each from the best down, so every row's look shows.
        CourseRevisions revisions{};
        revisions.fill(1U);
        Progress progress{revisions};
        for (std::size_t i = 0; i + 2 < courses.size(); ++i) {
            const MedalTimes medals = courses[i].medals.value_or(kSampleMedals);
            const double seconds = i == 0 ? medals.gold : i == 1 ? medals.silver : medals.bronze;
            (void)progress.record_finish(i, seconds, static_cast<std::uint32_t>(i));
        }
        CourseMenu{}.draw(ui, courses, std::min<std::size_t>(1, courses.size()), progress, true);
        return;
    }
    Run run;
    run.pushed();
    run.tick(41.23);
    if (preview == UiPreview::Finish) {
        run.finish();
        draw_hud(ui, course_name, run,
                 {.enter_next = true, .previous_best = 42.05, .new_best = true, .medals = kSampleMedals});
        return;
    }
    if (preview == UiPreview::FinishSlow) {
        run.tick(20.0);
        run.finish();
        draw_hud(ui, course_name, run, {.enter_next = true, .previous_best = 42.05, .medals = kSampleMedals});
        return;
    }
    const std::array<HudSplit, 2> splits{HudSplit{.best = 18.42, .run = 18.00}, HudSplit{.best = 42.05}};
    draw_hud(ui, course_name, run, {}, splits);
}

} // namespace taw
