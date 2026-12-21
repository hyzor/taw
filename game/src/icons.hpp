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

inline constexpr std::array<std::string_view, 6> kIconFiles{
    "medal_bronze.png", "medal_silver.png", "medal_gold.png", // whole medals: tall, for the finish card
    "disc_bronze.png",  "disc_silver.png",  "disc_gold.png",  // the discs alone: readable at a text row's height
};

// The share of its square a whole medal's icon fills across (its height fills it, but for the margin).
inline constexpr float kMedalIconAspect = 0.58f;

// Kiln::Ui icon indices. None for no medal, and for the creator's, which has no icon yet (PLAN 11.2).
[[nodiscard]] std::optional<std::uint32_t> medal_icon(Medal medal) noexcept;
[[nodiscard]] std::optional<std::uint32_t> medal_disc_icon(Medal medal) noexcept;

// Every kIconFiles entry from `directory`, in order.
[[nodiscard]] std::expected<std::vector<kiln::LoadedImage>, std::string>
load_icons(const std::filesystem::path& directory);

} // namespace taw
