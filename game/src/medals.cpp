#include "medals.hpp"

#include "hud.hpp"

namespace taw {

Medal medal_for(double seconds, const MedalTimes& times) noexcept
{
    if (seconds < times.creator) {
        return Medal::Creator;
    }
    const auto reaches = [seconds](double limit) {
        const std::optional<std::int64_t> split = split_hundredths(seconds, limit);
        return split.has_value() && *split <= 0;
    };
    if (reaches(times.gold)) {
        return Medal::Gold;
    }
    if (reaches(times.silver)) {
        return Medal::Silver;
    }
    return reaches(times.bronze) ? Medal::Bronze : Medal::None;
}

std::optional<MedalGoal> next_medal(Medal medal, const MedalTimes& times) noexcept
{
    switch (medal) {
    case Medal::None:
        return MedalGoal{.medal = Medal::Bronze, .seconds = times.bronze};
    case Medal::Bronze:
        return MedalGoal{.medal = Medal::Silver, .seconds = times.silver};
    case Medal::Silver:
        return MedalGoal{.medal = Medal::Gold, .seconds = times.gold};
    case Medal::Gold:
    case Medal::Creator:
        break;
    }
    return std::nullopt;
}

std::string_view medal_name(Medal medal) noexcept
{
    switch (medal) {
    case Medal::None:
        break;
    case Medal::Bronze:
        return "Bronze";
    case Medal::Silver:
        return "Silver";
    case Medal::Gold:
        return "Gold";
    case Medal::Creator:
        return "Creator";
    }
    return {};
}

} // namespace taw
