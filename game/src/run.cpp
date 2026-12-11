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

std::string_view format_run_title(std::span<char> buffer, std::string_view level_name, const Run& run)
{
    const std::string_view falls_word = run.falls() == 1 ? "fall" : "falls";
    const auto size = static_cast<std::ptrdiff_t>(buffer.size());
    std::format_to_n_result<char*> result{};
    switch (run.state()) {
    case RunState::Ready:
        result = std::format_to_n(buffer.data(), size, "Taw · {} · arrow keys to start", level_name);
        break;
    case RunState::Running:
        // Tenths, rounded down, so the shown time never runs ahead of the clock.
        result = std::format_to_n(buffer.data(), size, "Taw · {} · {:.1f} s · {} {}", level_name,
                                  std::floor(run.seconds() * 10.0) / 10.0, run.falls(), falls_word);
        break;
    case RunState::Finished:
        result = std::format_to_n(buffer.data(), size, "Taw · {} · finished in {:.2f} s · {} {} · R to restart",
                                  level_name, run.seconds(), run.falls(), falls_word);
        break;
    }
    auto length = static_cast<std::size_t>(result.out - buffer.data());
    if (result.size > size) {
        // Cut short: drop a UTF-8 character the cut split (a lead byte announces its length; continuation bytes are
        // 10xxxxxx), so the title stays valid UTF-8.
        std::size_t start = length;
        while (start > 0 && (static_cast<unsigned char>(buffer[start - 1]) & 0xC0U) == 0x80U) {
            --start;
        }
        if (start > 0) {
            const auto lead = static_cast<unsigned char>(buffer[start - 1]);
            const std::size_t needed = lead < 0x80U ? 1 : lead >= 0xF0U ? 4 : lead >= 0xE0U ? 3 : 2;
            if (start - 1 + needed > length) {
                length = start - 1;
            }
        }
    }
    return {buffer.data(), length};
}

} // namespace taw
