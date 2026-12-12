#include "kiln/core/log.hpp"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <iterator>
#include <string>

namespace kiln::log {
namespace {

// Debug and profile builds include debug-level output such as frame statistics.
#if !defined(NDEBUG) || defined(KILN_PROFILE)
constexpr Level kDefaultLevel = Level::Debug;
#else
constexpr Level kDefaultLevel = Level::Info;
#endif

std::atomic<Level> g_level{kDefaultLevel};
const auto kStartTime = std::chrono::steady_clock::now();

constexpr std::string_view tag(Level level) noexcept
{
    switch (level) {
    case Level::Trace: return "trace";
    case Level::Debug: return "debug";
    case Level::Info:  return "info ";
    case Level::Warn:  return "warn ";
    case Level::Error: return "error";
    case Level::Off:   break;
    }
    return "?    ";
}

} // namespace

void set_level(Level level) noexcept
{
    g_level.store(level, std::memory_order_relaxed);
}

Level level() noexcept
{
    return g_level.load(std::memory_order_relaxed);
}

void detail::vwrite(Level level, std::string_view fmt, std::format_args args) noexcept
{
    // Reused per thread: after the first few messages, no further allocations.
    thread_local std::string line;

    std::FILE* out = level >= Level::Warn ? stderr : stdout;
    try {
        line.clear();
        const std::chrono::duration<double> elapsed = std::chrono::steady_clock::now() - kStartTime;
        std::format_to(std::back_inserter(line), "[{:10.4f}] {} ", elapsed.count(), tag(level));
        std::vformat_to(std::back_inserter(line), fmt, args);
        line.push_back('\n');
    } catch (...) {
        // No string operations here: they could throw again out of this noexcept function. Write the
        // fallback literal directly (also what clang-tidy's bugprone-exception-escape flagged on Windows).
        constexpr std::string_view kFallback = "[log] formatting failed\n";
        std::fwrite(kFallback.data(), 1, kFallback.size(), out);
        if (level >= Level::Warn) {
            std::fflush(out);
        }
        return;
    }

    std::fwrite(line.data(), 1, line.size(), out);
    if (level >= Level::Warn) {
        std::fflush(out);
    }
}

} // namespace kiln::log
