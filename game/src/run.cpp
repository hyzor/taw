#include "run.hpp"

#include <kiln/core/utf8.hpp>

#include <cmath>
#include <cstddef>
#include <format>

namespace taw {

void Run::pushed() noexcept
{
    if (state_ == RunState::Ready) {
        state_ = RunState::Running;
    }
}

void Run::tick(double dt) noexcept
{
    if (state_ == RunState::Running) {
        seconds_ += dt;
    }
}

void Run::fell() noexcept
{
    if (state_ != RunState::Finished) {
        ++falls_;
        missed_checkpoint_ = false;
    }
}

bool Run::finish(std::size_t checkpoints) noexcept
{
    // Reaching the goal before the first push (a level whose start is on the goal) doesn't count.
    if (state_ != RunState::Running) {
        return false;
    }
    if (checkpoints_taken_ < checkpoints) {
        missed_checkpoint_ = true;
        return false;
    }
    state_ = RunState::Finished;
    return true;
}

bool Run::reach_checkpoint(std::uint32_t index, bool may_skip) noexcept
{
    if (state_ == RunState::Finished || index < checkpoints_taken_) {
        return false;
    }
    if (index > checkpoints_taken_ && !may_skip) {
        missed_checkpoint_ = true;
        return false;
    }
    checkpoints_taken_ = index + 1;
    missed_checkpoint_ = false;
    return true;
}

glm::vec3 respawn_point(const glm::vec3& start, std::span<const CourseLine> checkpoints, const Run& run) noexcept
{
    const std::optional<std::uint32_t> checkpoint = run.checkpoint();
    return checkpoint.has_value() && *checkpoint < checkpoints.size() ? checkpoints[*checkpoint].position : start;
}

std::string_view format_run_title(std::span<char> buffer, std::string_view level_name, const Run& run,
                                  const InputHints& keys)
{
    // A long level name is cut short so the run's status always fits in a title-sized buffer.
    const std::string_view name = kiln::utf8::prefix(level_name, kMaxTitleNameLength);
    const std::string_view falls_word = run.falls() == 1 ? "fall" : "falls";
    const auto size = static_cast<std::ptrdiff_t>(buffer.size());
    std::format_to_n_result<char*> result{};
    switch (run.state()) {
    case RunState::Ready:
        result = std::format_to_n(buffer.data(), size, "Taw · {} · {} to start", name, keys.roll);
        break;
    case RunState::Running:
        // Tenths, rounded down, so the shown time never runs ahead of the clock.
        result = std::format_to_n(buffer.data(), size, "Taw · {} · {:.1f} s · {} {}", name,
                                  std::floor(run.seconds() * 10.0) / 10.0, run.falls(), falls_word);
        break;
    case RunState::Finished:
        result = std::format_to_n(buffer.data(), size, "Taw · {} · finished in {:.2f} s · {} {} · {} to restart",
                                  name, run.seconds(), run.falls(), falls_word, keys.restart);
        break;
    }
    // Cut short only if the buffer is smaller than a title needs: never in the middle of a character.
    const std::string_view written{buffer.data(), static_cast<std::size_t>(result.out - buffer.data())};
    return result.size > size ? kiln::utf8::drop_split_character(written) : written;
}

} // namespace taw
