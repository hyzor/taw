#pragma once

// Cutting UTF-8 text to a byte budget without splitting a character (window titles, labels in fixed buffers).
// Assumes valid UTF-8 in; the result is then valid UTF-8 too.

#include <cstddef>
#include <string_view>

namespace kiln::utf8 {

// `text` without a character cut off at its end: a lead byte announces its sequence's length (0xxxxxxx: 1,
// 110xxxxx: 2, 1110xxxx: 3, 11110xxx: 4), continuation bytes are 10xxxxxx.
[[nodiscard]] constexpr std::string_view drop_split_character(std::string_view text) noexcept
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

// The longest prefix of `text` of at most `max_bytes` that doesn't split a character.
[[nodiscard]] constexpr std::string_view prefix(std::string_view text, std::size_t max_bytes) noexcept
{
    return text.size() <= max_bytes ? text : drop_split_character(text.substr(0, max_bytes));
}

// Checked at compile time: "é" is 2 bytes, "€" 3, "😀" 4.
static_assert(prefix("abc", 2) == "ab");
static_assert(prefix("a\xC3\xA9", 2) == "a" && prefix("a\xC3\xA9", 3) == "a\xC3\xA9");
static_assert(prefix("\xE2\x82\xAC", 2).empty() && prefix("x\xF0\x9F\x98\x80", 4) == "x");
static_assert(drop_split_character("ok") == "ok" && drop_split_character("ok\xC3") == "ok");

} // namespace kiln::utf8
