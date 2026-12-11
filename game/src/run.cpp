#include "run.hpp"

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
    }
}

bool Run::finish() noexcept
{
    // Reaching the goal before the first push (a level whose start is on the goal) doesn't count.
    if (state_ != RunState::Running) {
        return false;
    }
    state_ = RunState::Finished;
    return true;
}

namespace {

// `text` without a UTF-8 character that was cut off at its end (a lead byte announces its sequence's length;
// continuation bytes are 10xxxxxx).
std::string_view drop_split_character(std::string_view text) noexcept
{
    std::size_t start = text.size();
    while (start > 0 && (static_cast<unsigned char>(text[start - 1]) & 0xC0U) == 0x80U) {
        --start;
    }
    if (start == 0) {
        return text;
    }
    const auto lead = static_cast<unsigned char>(text[start - 1]);
    const std::size_t needed = lead < 0x80U ? 1 : lead >= 0xF0U ? 4 : lead >= 0xE0U ? 3 : 2;
    return start - 1 + needed > text.size() ? text.substr(0, start - 1) : text;
}

// The longest prefix of `text` of at most `max` bytes that doesn't split a UTF-8 character.
std::string_view utf8_prefix(std::string_view text, std::size_t max) noexcept
{
    return text.size() <= max ? text : drop_split_character(text.substr(0, max));
}

} // namespace

std::string_view format_run_title(std::span<char> buffer, std::string_view level_name, const Run& run)
{
    // A long level name is cut short so the run's status always fits in a title-sized buffer.
    const std::string_view name = utf8_prefix(level_name, kMaxTitleNameLength);
    const std::string_view falls_word = run.falls() == 1 ? "fall" : "falls";
    const auto size = static_cast<std::ptrdiff_t>(buffer.size());
    std::format_to_n_result<char*> result{};
    switch (run.state()) {
    case RunState::Ready:
        result = std::format_to_n(buffer.data(), size, "Taw · {} · arrow keys to start", name);
        break;
    case RunState::Running:
        // Tenths, rounded down, so the shown time never runs ahead of the clock.
        result = std::format_to_n(buffer.data(), size, "Taw · {} · {:.1f} s · {} {}", name,
                                  std::floor(run.seconds() * 10.0) / 10.0, run.falls(), falls_word);
        break;
    case RunState::Finished:
        result = std::format_to_n(buffer.data(), size, "Taw · {} · finished in {:.2f} s · {} {} · R to restart",
                                  name, run.seconds(), run.falls(), falls_word);
        break;
    }
    // Cut short only if the buffer is smaller than a title needs: never in the middle of a character.
    const std::string_view written{buffer.data(), static_cast<std::size_t>(result.out - buffer.data())};
    return result.size > size ? drop_split_character(written) : written;
}

} // namespace taw
