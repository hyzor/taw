#pragma once

// Assertions for programmer errors. Active in debug builds (no NDEBUG); compiled out otherwise.
// Recoverable failures use std::expected instead.

#include <source_location>
#include <string_view>

namespace kiln::detail {
[[noreturn]] void assert_failed(std::string_view expression, std::string_view message,
                                std::source_location location) noexcept;
}

#if defined(NDEBUG)
#define KILN_ASSERT(expr, ...) static_cast<void>(0)
#else
#define KILN_ASSERT(expr, ...)                                                                              \
    ((expr) ? static_cast<void>(0)                                                                          \
            : ::kiln::detail::assert_failed(#expr, std::string_view{__VA_ARGS__}, std::source_location::current()))
#endif
