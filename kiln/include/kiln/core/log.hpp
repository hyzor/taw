#pragma once

// Minimal leveled logging on top of std::format.
//
// Messages are formatted into a reused per-thread buffer and written with a single
// fwrite, so lines from different threads don't interleave and steady-state logging
// doesn't allocate.

#include <cstdint>
#include <format>
#include <string_view>

namespace kiln::log {

enum class Level : std::uint8_t { Trace, Debug, Info, Warn, Error, Off };

void set_level(Level level) noexcept;
[[nodiscard]] Level level() noexcept;

namespace detail {
void vwrite(Level level, std::string_view fmt, std::format_args args) noexcept;
}

// std::make_format_args needs lvalues, so write() deliberately doesn't forward its arguments.
template <class... Args>
// NOLINTNEXTLINE(cppcoreguidelines-missing-std-forward)
void write(Level lvl, std::format_string<Args...> fmt, Args&&... args) noexcept
{
    if (lvl < level()) {
        return;
    }
    detail::vwrite(lvl, fmt.get(), std::make_format_args(args...));
}

template <class... Args>
void trace(std::format_string<Args...> fmt, Args&&... args) noexcept
{
    write(Level::Trace, fmt, std::forward<Args>(args)...);
}

template <class... Args>
void debug(std::format_string<Args...> fmt, Args&&... args) noexcept
{
    write(Level::Debug, fmt, std::forward<Args>(args)...);
}

template <class... Args>
void info(std::format_string<Args...> fmt, Args&&... args) noexcept
{
    write(Level::Info, fmt, std::forward<Args>(args)...);
}

template <class... Args>
void warn(std::format_string<Args...> fmt, Args&&... args) noexcept
{
    write(Level::Warn, fmt, std::forward<Args>(args)...);
}

template <class... Args>
void error(std::format_string<Args...> fmt, Args&&... args) noexcept
{
    write(Level::Error, fmt, std::forward<Args>(args)...);
}

} // namespace kiln::log
