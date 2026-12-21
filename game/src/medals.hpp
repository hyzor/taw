#pragma once

// Medals (PLAN 10.5): each course's gold, silver and bronze times, and the creator's time, whose hidden medal nothing
// mentions until it is earned. Times live in the level file (`[medals]`); a medal is worked out from a time whenever it
// is shown, never saved, so changed times apply to old bests too.

#include <cstdint>
#include <optional>
#include <string_view>

namespace taw {

enum class Medal : std::uint8_t { None, Bronze, Silver, Gold, Creator }; // in rising order

// Seconds, creator < gold < silver < bronze (parse_level() checks).
struct MedalTimes {
    double gold = 0.0;
    double silver = 0.0;
    double bronze = 0.0;
    double creator = 0.0;
};

struct MedalGoal {
    Medal medal = Medal::None;
    double seconds = 0.0;
};

// The medal `seconds` earns. Bronze to gold compare the time as shown, in hundredths: a run that reads "9.00 s" earns a
// 9.0 s gold. The creator's time must be beaten, to the tick.
[[nodiscard]] Medal medal_for(double seconds, const MedalTimes& times) noexcept;

// The medal above `medal` and its time; none from gold on (the creator's medal is never announced).
[[nodiscard]] std::optional<MedalGoal> next_medal(Medal medal, const MedalTimes& times) noexcept;

// "Gold", "Silver", "Bronze", "Creator"; empty for none.
[[nodiscard]] std::string_view medal_name(Medal medal) noexcept;

} // namespace taw
