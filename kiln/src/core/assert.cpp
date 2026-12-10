#include "kiln/core/assert.hpp"

#include "kiln/core/log.hpp"

#include <cstdlib>

namespace kiln::detail {

void assert_failed(std::string_view expression, std::string_view message, std::source_location location) noexcept
{
    log::error("Assertion failed: {}{}{} ({}:{}, {})", expression, message.empty() ? "" : ": ", message,
               location.file_name(), location.line(), location.function_name());
    std::abort();
}

} // namespace kiln::detail
