#pragma once

// The UI's icons (game/assets/icons, copied to <build>/icons): their files, in the order kiln::Ui draws them by, and
// which one shows a medal.

#include "courses.hpp"
#include "marble_look.hpp"
#include "medals.hpp"

#include <kiln/platform/image.hpp>

#include <array>
#include <cstdint>
#include <expected>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace taw {

inline constexpr std::array<std::string_view, 30> kIconFiles{
    // Whole medals: tall, for the finish card.
    "medal_bronze.png", "medal_silver.png", "medal_gold.png", "medal_creator.png",
    // The discs alone: readable at a text row's height.
    "disc_bronze.png", "disc_silver.png", "disc_gold.png", "disc_creator.png",
    "timer.png",           // a stopwatch, beside the running clock
    "flag_checkpoint.png", // red, beside a checkpoint's split
    "flag_finish.png",     // checkered, beside the finish's
    "arrow_back.png",      // the menu's way back
    "lock.png",            // over a locked marble
    "flag_checkpoint_taken.png", // green, once it is taken
    // Before the main menu's entries.
    "menu_resume.png", "menu_restart.png", "menu_courses.png", "menu_marbles.png", "menu_controls.png",
    "menu_settings.png", "menu_quit.png",
    // The designed marbles (kNamedMarbles), in order; tools/marble_pictures.cmake takes them.
    "marble_1.png", "marble_2.png", "marble_3.png", "marble_4.png", "marble_5.png", "marble_6.png", "marble_7.png",
    "marble_8.png",
    "star.png", // beside how many stars are taken
};

// The share of its square a whole medal's icon fills across (its height fills it, but for the margin).
inline constexpr float kMedalIconAspect = 0.63f;

inline constexpr std::uint32_t kTimerIcon = 8;
inline constexpr std::uint32_t kCheckpointFlagIcon = 9;
inline constexpr std::uint32_t kFinishFlagIcon = 10;
inline constexpr std::uint32_t kBackIcon = 11;
inline constexpr std::uint32_t kLockIcon = 12;
inline constexpr std::uint32_t kTakenFlagIcon = 13;
inline constexpr std::uint32_t kResumeIcon = 14;
inline constexpr std::uint32_t kRestartIcon = 15;
inline constexpr std::uint32_t kCoursesIcon = 16;
inline constexpr std::uint32_t kMarblesIcon = 17;
inline constexpr std::uint32_t kControlsIcon = 18;
inline constexpr std::uint32_t kSettingsIcon = 19;
inline constexpr std::uint32_t kQuitIcon = 20;
inline constexpr std::uint32_t kFirstMarbleIcon = 21;
inline constexpr std::uint32_t kStarIcon = kFirstMarbleIcon + kNamedMarbles.size();
static_assert(kStarIcon + 1 == kIconFiles.size());
static_assert(kIconFiles[kTimerIcon] == "timer.png" && kIconFiles[kCheckpointFlagIcon] == "flag_checkpoint.png" &&
              kIconFiles[kFinishFlagIcon] == "flag_finish.png" && kIconFiles[kBackIcon] == "arrow_back.png" &&
              kIconFiles[kLockIcon] == "lock.png" && kIconFiles[kTakenFlagIcon] == "flag_checkpoint_taken.png" &&
              kIconFiles[kResumeIcon] == "menu_resume.png" && kIconFiles[kRestartIcon] == "menu_restart.png" &&
              kIconFiles[kCoursesIcon] == "menu_courses.png" && kIconFiles[kMarblesIcon] == "menu_marbles.png" &&
              kIconFiles[kControlsIcon] == "menu_controls.png" && kIconFiles[kSettingsIcon] == "menu_settings.png" &&
              kIconFiles[kQuitIcon] == "menu_quit.png" &&
              kIconFiles[kFirstMarbleIcon] == "marble_1.png" && kIconFiles[kStarIcon] == "star.png");

// Kiln::Ui icon indices. None for no medal.
[[nodiscard]] std::optional<std::uint32_t> medal_icon(Medal medal) noexcept;
[[nodiscard]] std::optional<std::uint32_t> medal_disc_icon(Medal medal) noexcept;

// Every kIconFiles entry from `directory`, in order.
[[nodiscard]] std::expected<std::vector<kiln::LoadedImage>, std::string>
load_icons(const std::filesystem::path& directory);

// Each shipped course's picture for the menu (game/assets/courses, copied to <build>/courses; tools/course_pictures.cmake
// takes them), in kCourses' order, then the tutorial's: kiln::Ui picture indices.
inline constexpr std::uint32_t kTutorialPicture = kCourses.size();
[[nodiscard]] std::expected<std::vector<kiln::LoadedImage>, std::string>
load_course_pictures(const std::filesystem::path& directory);

} // namespace taw
