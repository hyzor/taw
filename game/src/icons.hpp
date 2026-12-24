#pragma once

// The UI's icons (game/assets/icons, copied to <build>/icons): their files, in the order kiln::Ui draws them by, and
// which one shows a medal.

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

inline constexpr std::array<std::string_view, 12> kIconFiles{
    // Whole medals: tall, for the finish card.
    "medal_bronze.png", "medal_silver.png", "medal_gold.png", "medal_creator.png",
    // The discs alone: readable at a text row's height.
    "disc_bronze.png", "disc_silver.png", "disc_gold.png", "disc_creator.png",
    "timer.png",           // a stopwatch, beside the running clock
    "flag_checkpoint.png", // red, beside a checkpoint's split
    "flag_finish.png",     // checkered, beside the finish's
    "arrow_back.png",      // the menu's way back
};

// The share of its square a whole medal's icon fills across (its height fills it, but for the margin).
inline constexpr float kMedalIconAspect = 0.58f;

inline constexpr std::uint32_t kTimerIcon = 8;
inline constexpr std::uint32_t kCheckpointFlagIcon = 9;
inline constexpr std::uint32_t kFinishFlagIcon = 10;
inline constexpr std::uint32_t kBackIcon = 11;
static_assert(kIconFiles[kTimerIcon] == "timer.png" && kIconFiles[kCheckpointFlagIcon] == "flag_checkpoint.png" &&
              kIconFiles[kFinishFlagIcon] == "flag_finish.png" && kIconFiles[kBackIcon] == "arrow_back.png");

// Kiln::Ui icon indices. None for no medal.
[[nodiscard]] std::optional<std::uint32_t> medal_icon(Medal medal) noexcept;
[[nodiscard]] std::optional<std::uint32_t> medal_disc_icon(Medal medal) noexcept;

// Every kIconFiles entry from `directory`, in order.
[[nodiscard]] std::expected<std::vector<kiln::LoadedImage>, std::string>
load_icons(const std::filesystem::path& directory);

// Each shipped course's picture for the menu (game/assets/courses, copied to <build>/courses; tools/course_pictures.cmake
// takes them), in kCourses' order: kiln::Ui picture indices.
[[nodiscard]] std::expected<std::vector<kiln::LoadedImage>, std::string>
load_course_pictures(const std::filesystem::path& directory);

} // namespace taw
