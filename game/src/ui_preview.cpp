#include "ui_preview.hpp"

#include "course_generator.hpp"
#include "hud.hpp"
#include "progress.hpp"
#include "run.hpp"

#include <kiln/ui/ui.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <vector>

namespace taw {
namespace {

constexpr MedalTimes kSampleMedals{.gold = 38.0, .silver = 44.0, .bronze = 55.0, .creator = 35.5};

} // namespace

std::optional<UiPreview> parse_ui_preview(std::string_view name) noexcept
{
    if (name == "hud") {
        return UiPreview::Hud;
    }
    if (name == "hud-missed") {
        return UiPreview::HudMissed;
    }
    if (name == "tutorial") {
        return UiPreview::Tutorial;
    }
    if (name == "tutorial-finish") {
        return UiPreview::TutorialFinish;
    }
    if (name == "finish") {
        return UiPreview::Finish;
    }
    if (name == "finish-creator") {
        return UiPreview::FinishCreator;
    }
    if (name == "finish-pad") {
        return UiPreview::FinishPad;
    }
    if (name == "finish-slow") {
        return UiPreview::FinishSlow;
    }
    if (name == "menu") {
        return UiPreview::Menu;
    }
    if (name == "menu-courses") {
        return UiPreview::MenuCourses;
    }
    if (name == "menu-tutorial") {
        return UiPreview::MenuTutorial;
    }
    if (name == "menu-locked") {
        return UiPreview::MenuLocked;
    }
    if (name == "menu-random") {
        return UiPreview::MenuRandom;
    }
    if (name == "menu-saved") {
        return UiPreview::MenuSaved;
    }
    if (name == "menu-marbles") {
        return UiPreview::MenuMarbles;
    }
    if (name == "menu-marbles-locked") {
        return UiPreview::MenuMarblesLocked;
    }
    if (name == "menu-controls") {
        return UiPreview::MenuControls;
    }
    if (name == "menu-controls-pad") {
        return UiPreview::MenuControlsPad;
    }
    if (name == "menu-settings") {
        return UiPreview::MenuSettings;
    }
    return std::nullopt;
}

void draw_ui_preview(kiln::Ui& ui, UiPreview preview, std::string_view course_name,
                     std::span<const MenuCourse> courses)
{
    if (preview >= UiPreview::Menu) {
        // All but the last two courses finished, one medal each from the best down, so every row's look shows.
        CourseRevisions revisions{};
        revisions.fill(1U);
        Progress progress{revisions};
        // On the stack, so that a benchmark counts only the menu's own allocations (none).
        std::array<MenuCourse, kCourses.size()> storage;
        const std::span sample = std::span{storage}.first(std::min(courses.size(), storage.size()));
        std::ranges::copy(courses.first(sample.size()), sample.begin());
        for (MenuCourse& course : sample) {
            course.medals = course.medals.value_or(kSampleMedals);
            course.stars = std::max(course.stars, 2U);
        }
        for (std::size_t i = 0; i + 2 < courses.size(); ++i) {
            const MedalTimes medals = sample[i].medals.value_or(kSampleMedals);
            const double seconds = i == 0 ? medals.creator * 0.99 : i == 1 ? medals.gold : medals.silver;
            (void)progress.record_finish(i, seconds, static_cast<std::uint32_t>(i));
            progress.record_stars(i, 0b101);
        }
        // Made once: a benchmark counts the menu's own allocations. Thirty saved courses are enough to scroll.
        static Menu menu = [] {
            Menu made;
            for (std::uint8_t i = 0; i < 30; ++i) {
                const CourseRecipe recipe{.difficulty = static_cast<std::uint8_t>(1 + (i % 5)), .seed = 48213U + (i * 977U)};
                made.generated().saved.push_back({.name = taw::course_name(recipe), .difficulty = recipe.difficulty});
            }
            return made;
        }();
        const std::size_t playing = std::min<std::size_t>(1, courses.size());
        if (preview == UiPreview::MenuCourses) {
            menu.enter_courses(playing);
        } else if (preview == UiPreview::MenuTutorial) {
            menu.enter(Menu::Screen::Courses);
            menu.select(0);
        } else if (preview == UiPreview::MenuLocked) {
            menu.enter_courses(courses.empty() ? 0 : courses.size() - 1);
        } else if (preview == UiPreview::MenuRandom) {
            menu.enter(Menu::Screen::Random);
            menu.select(2);
            menu.point(300.0f / ui.pixel(), 185.0f / ui.pixel()); // on the first tab
        } else if (preview == UiPreview::MenuSaved) {
            menu.enter(Menu::Screen::Saved);
            menu.select(8);
            menu.generated().picture = 8;
            menu.ask_delete();
        } else if (preview == UiPreview::MenuMarbles || preview == UiPreview::MenuMarblesLocked) {
            menu.enter(Menu::Screen::Marbles);
            menu.select(preview == UiPreview::MenuMarbles ? 2 : 4);
            if (preview == UiPreview::MenuMarblesLocked) {
                constexpr std::array<std::string_view, 5> kNeeds{"1 gold medal", "2 gold medals", "3 gold medals",
                                                                 "4 gold medals", "5 gold medals"};
                for (std::size_t i = 0; i < kNeeds.size(); ++i) {
                    menu.marbles()[3 + i] = {.unlocked = false, .needs = kNeeds.at(i)};
                }
            }
        } else if (preview == UiPreview::MenuControls || preview == UiPreview::MenuControlsPad) {
            menu.enter(Menu::Screen::Controls);
        } else if (preview == UiPreview::MenuSettings) {
            menu.enter(Menu::Screen::Settings);
            menu.point(790.0f / ui.pixel(), 477.0f / ui.pixel()); // on the arrow back
        }
        const bool pad = preview == UiPreview::MenuControlsPad; // a PlayStation controller connected and in use
        const InputHints buttons = pad ? InputHints{.jump = "Cross", .restart = "Triangle", .next = "Cross", .menu = "Options", .back = "Circle"}
                                       : kAnyPadHints;
        menu.draw(ui, {.courses = sample, .current = playing, .progress = progress, .rumble = false, .marble = 0,
                       .keys = pad ? buttons : InputHints{}, .pad = buttons});
        return;
    }
    Run run;
    run.pushed();
    run.tick(41.23);
    if (preview == UiPreview::Finish) {
        run.finish();
        draw_hud(ui, course_name, run,
                 {.enter_next = true, .previous_best = 42.05, .new_best = true, .medals = kSampleMedals, .stars = {.taken = 2, .total = 3}, .new_stars = 1, .seconds = 0.9}); // with its confetti
        return;
    }
    if (preview == UiPreview::FinishPad) {
        run.finish();
        draw_hud(ui, course_name, run,
                 {.enter_next = true,
                  .previous_best = 42.05,
                  .new_best = true,
                  .medals = kSampleMedals,
                  .keys = {.roll = "Left stick", .restart = "Triangle", .next = "Cross", .menu = "Options"}});
        return;
    }
    if (preview == UiPreview::FinishCreator) {
        run.finish();
        MedalTimes medals = kSampleMedals;
        medals.creator = 41.5; // just beaten
        draw_hud(ui, course_name, run,
                 {.enter_next = true, .previous_best = 42.05, .new_best = true, .medals = medals});
        return;
    }
    if (preview == UiPreview::FinishSlow) {
        run.tick(20.0);
        run.finish();
        draw_hud(ui, course_name, run, {.enter_next = true, .previous_best = 42.05, .medals = kSampleMedals, .stars = {.taken = 2, .total = 3}, .new_stars = 1});
        return;
    }
    if (preview == UiPreview::Tutorial) {
        draw_prompt(ui, Prompt::Lesson::Camera, {.turned = true}, {});
        return;
    }
    if (preview == UiPreview::TutorialFinish) {
        draw_tutorial_finish(ui, {});
        return;
    }
    (void)run.reach_checkpoint(0);
    if (preview == UiPreview::HudMissed) { // on a first run: no best to show times of
        (void)run.reach_checkpoint(2);
        const std::array<HudSplit, 4> first{HudSplit{.taken = true, .run = 18.00}, HudSplit{}, HudSplit{}, HudSplit{}};
        draw_hud(ui, course_name, run, {}, first);
        return;
    }
    const std::array<HudSplit, 3> splits{HudSplit{.taken = true, .best = 18.42, .run = 18.00}, HudSplit{.best = 31.10},
                                         HudSplit{.best = 42.05}};
    draw_hud(ui, course_name, run, {}, splits, {.taken = 1, .total = 3});
}

} // namespace taw
