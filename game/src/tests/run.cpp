// Self tests: a run's states and what the HUD says about it.

#include "tests/support.hpp"

#include "hud.hpp"
#include "medals.hpp"
#include "run.hpp"

#include <kiln/core/log.hpp>


#include <array>
#include <cmath>
#include <cstdint>
#include <format>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace taw::tests {
namespace {

// The run: the clock starts on the first push and stops at the goal, falls count until then, R restarts; the title bar
// text. (The finish line's crossing is test_checkpoints()': the same swept line.)
void test_run(Checker& c)
{
    kiln::log::info("Taw self test: run, goal, title");
    constexpr double kDt = 1.0 / 240.0;
    Run run;
    run.tick(kDt);
    c.check(run.state() == RunState::Ready && run.seconds() == 0.0 && !run.finish(),
            "before the first push the clock stands still and the goal doesn't count");
    run.pushed();
    for (int i = 0; i < 240; ++i) {
        run.tick(kDt);
    }
    run.fell();
    run.fell();
    c.check(run.state() == RunState::Running && std::abs(run.seconds() - 1.0) < 1e-9 && run.falls() == 2,
            "the first push starts the clock; falls are counted");
    const bool first = run.finish();
    const bool second = run.finish();
    run.tick(kDt);
    run.fell();
    c.check(first && !second && run.state() == RunState::Finished && std::abs(run.seconds() - 1.0) < 1e-9 &&
                run.falls() == 2,
            "reaching the goal stops the clock once; falls after it don't count");
    std::array<char, 128> buffer{};
    const std::string finished{format_run_title(buffer, "First steps", run)};
    run.restart();
    const std::string ready{format_run_title(buffer, "First steps", run)};
    c.check(run.state() == RunState::Ready && run.seconds() == 0.0 && run.falls() == 0, "restart resets everything");

    run.pushed();
    for (int i = 0; i < 2999; ++i) { // 12.496 s: shown rounded down
        run.tick(kDt);
    }
    run.fell();
    const std::string running{format_run_title(buffer, "First steps", run)};
    c.check(ready == "Taw · First steps · WASD to start" && running == "Taw · First steps · 12.4 s · 1 fall" &&
                finished == "Taw · First steps · finished in 1.00 s · 2 falls · R to restart",
            std::format("the title shows the run ('{}', '{}', '{}')", ready, running, finished));
    std::array<char, 10> small{};
    std::array<char, 5> tiny{}; // "Taw " and the first of the two bytes of '·'
    const InputHints pad_keys{.roll = "left stick", .restart = "Triangle", .next = "Cross", .menu = "Options"};
    Run pad_run;
    const std::string pad_ready{format_run_title(buffer, "First steps", pad_run, pad_keys)};
    pad_run.pushed();
    pad_run.finish();
    c.check(pad_ready == "Taw · First steps · left stick to start" &&
                format_run_title(buffer, "First steps", pad_run, pad_keys) ==
                    "Taw · First steps · finished in 0.00 s · 0 falls · Triangle to restart",
            "with a controller in use, the title names its controls");
    c.check(format_run_title(small, "First steps", run) == "Taw · Fir" && format_run_title(tiny, "x", run) == "Taw ",
            "a title too long for its buffer is cut short, never in the middle of a UTF-8 character");
    // A long level name is cut short (never splitting a character), so the run's status still fits in 128 bytes.
    const std::string long_name(200, 'x');
    const std::string accented = std::string(kMaxTitleNameLength - 1, 'x') + "é"; // 'é' is bytes 48 and 49
    const std::string long_title{format_run_title(buffer, long_name, run)};
    const std::string accented_title{format_run_title(buffer, accented, run)};
    c.check(long_title == "Taw · " + std::string(kMaxTitleNameLength, 'x') + " · 12.4 s · 1 fall" &&
                accented_title == "Taw · " + std::string(kMaxTitleNameLength - 1, 'x') + " · 12.4 s · 1 fall",
            "a long level name is shortened so the time and falls still show");

}

void test_hud_format(Checker& c)
{
    kiln::log::info("Taw self test: HUD text formatting");
    constexpr double kDt = 1.0 / 240.0;
    Run run;
    std::array<char, 96> buffer{};
    c.check(format_hud_time(buffer, run) == "0.0", "ready: zero clock");
    run.pushed();
    for (int i = 0; i < 2999; ++i) { // 12.496 s: tenths rounded down
        run.tick(kDt);
    }
    c.check(format_hud_time(buffer, run) == "12.4", "running: tenths rounded down");
    run.finish();
    c.check(format_hud_time(buffer, run) == "12.50", "finished: hundredths");
    run.restart();
    c.check(format_hud_time(buffer, run) == "0.0", "restart clears the clock");
    std::array<char, 2> tiny{};
    c.check(format_hud_time(tiny, run) == "0." && format_hud_time(std::span<char>{}, run).empty(),
            "a short buffer truncates, an empty one writes nothing");
    // The record line: one tick faster shows apart from the best even where the hundredths look the same.
    const double best = 41.0 + (55.0 * kDt); // 41.229 s
    c.check(format_record_gain(buffer, best - kDt, best) == "New record! -0.004 s" &&
                format_record_gain(buffer, best - 1.25, best) == "New record! -1.250 s" &&
                format_record_gain(buffer, best, best) == "New record!" &&
                format_record_gain(buffer, best, std::nullopt) == "New record!",
            "the record line shows the time gained to the millisecond, and nothing gained at the same time");

    // Splits (PLAN 10.8b): both times rounded to the hundredth first, so a split matches the card's time and best.
    c.check(split_hundredths(best - 1.23, best) == -123 && split_hundredths(best + 0.45, best) == 45 &&
                split_hundredths(best, best) == 0,
            "a split is the difference in hundredths, negative when ahead");
    // 41 s + 6 ticks shows "41.02", though its product with 100 rounds to 4103: the split must follow the shown time.
    const double tie = 41.0 + (6.0 * kDt);
    c.check(split_hundredths(41.234, 41.226) == 0 && split_hundredths(41.236, 41.234) == 1 &&
                split_hundredths(tie, 41.02) == 0 && split_hundredths(best - kDt, best) == -1,
            "a split compares the times as shown: 41.23 vs 41.23 is even, a tie at 41.025 rounds as its '41.02'");
    c.check(!split_hundredths(41.0, 1.2345678901234567e19).has_value() &&
                !split_hundredths(std::numeric_limits<double>::infinity(), 41.0).has_value() &&
                split_hundredths(9.0e15, 0.0) == 900000000000000000,
            "a time too long to show in hundredths has no split (a saved best near 1e19 s parses), a long one does");
    c.check(format_split(buffer, -123) == "-1.23 s" && format_split(buffer, 45) == "+0.45 s" &&
                format_split(buffer, 0) == "0.00 s" && format_split(buffer, -5) == "-0.05 s" &&
                format_split(buffer, 6123) == "+61.23 s",
            "a split reads -1.23 s ahead, +0.45 s behind, 0.00 s even");
    c.check(format_split(tiny, 45) == "+0" && format_split(std::span<char>{}, 45).empty() &&
                format_split(std::span<char>{tiny.data(), 1}, 0) == "0",
            "a short buffer truncates a split, an empty one writes nothing");
    c.check(format_split(buffer, std::numeric_limits<std::int64_t>::min()) == "-92233720368547758.08 s",
            "the most negative split formats without overflow");
    const glm::vec4 ahead = split_color(-1);
    const glm::vec4 behind = split_color(1);
    const glm::vec4 even = split_color(0);
    c.check(ahead.g > ahead.r && behind.r > behind.g && even != ahead && even != behind &&
                std::abs(even.r - even.g) < 0.05f,
            "a split is green ahead, red behind and neutral grey even");

    // The finish card's entrance (PLAN 11.2): nothing at first, the card in place before the medal lands, then still.
    const FinishMotion start = finish_motion(0.0);
    const FinishMotion landed = finish_motion(0.5);
    const FinishMotion settled = finish_motion(kFinishMotionSeconds);
    const FinishMotion later = finish_motion(60.0);
    c.check(start.card_opacity == 0.0f && start.card_drop > 0.0f && start.medal_opacity == 0.0f &&
                landed.card_opacity == 1.0f && landed.card_drop == 0.0f && landed.medal_opacity == 1.0f &&
                landed.medal_lift == 0.0f && landed.medal_scale == 1.0f && finish_motion(0.6).medal_lift > 0.0f,
            "the finish card rises in, then its medal lands and bounces once");
    c.check(settled.card_opacity == 1.0f && settled.card_drop == 0.0f && settled.medal_opacity == 1.0f &&
                settled.medal_lift == 0.0f && settled.medal_scale == 1.0f && later.card_opacity == 1.0f &&
                later.card_drop == 0.0f && later.medal_lift == 0.0f && later.medal_scale == 1.0f &&
                kFinishMotionSeconds < 1.0,
            "the finish card has settled within a second");

    // Medals (PLAN 10.5): at or under a time as shown earns it; the creator's must be beaten, and isn't announced.
    const MedalTimes times{.gold = 9.0, .silver = 10.0, .bronze = 16.5, .creator = 8.458};
    c.check(medal_for(9.0, times) == Medal::Gold && medal_for(9.0 + kDt, times) == Medal::Gold &&
                medal_for(9.0 + (2.0 * kDt), times) == Medal::Silver && medal_for(10.0, times) == Medal::Silver &&
                medal_for(10.01, times) == Medal::Bronze && medal_for(16.5, times) == Medal::Bronze &&
                medal_for(16.51, times) == Medal::None,
            "a time that reads at or under a medal's earns it");
    c.check(medal_for(2030.0 * kDt, times) == Medal::Gold && medal_for(2029.0 * kDt, times) == Medal::Creator &&
                medal_for(8.458, times) == Medal::Gold,
            "the creator's own run earns gold; one tick faster earns the creator's medal");
    const auto after_none = next_medal(Medal::None, times);
    const auto after_silver = next_medal(Medal::Silver, times);
    c.check(after_none && after_none->medal == Medal::Bronze && after_none->seconds == 16.5 && after_silver &&
                after_silver->medal == Medal::Gold && !next_medal(Medal::Gold, times) &&
                !next_medal(Medal::Creator, times),
            "the next medal is named up to gold, never the hidden one");
}

} // namespace

void run_tests(Checker& c)
{
    test_run(c);
    test_hud_format(c);
}

} // namespace taw::tests
