#pragma once

// Checking UTF-8 text (CLAUDE.md: every std::string holds UTF-8), for text
// that comes from outside: files a person edits, names a client gives.

#include <cstddef>
#include <optional>
#include <string_view>

namespace hocket::utf8
{
    struct Character
    {
        char32_t codePoint = 0;
        std::size_t length = 0; // in bytes, 1 to 4
    };

    // The character whose bytes start at text[at], or nullopt if they aren't
    // a valid UTF-8 character: a stray continuation byte, a sequence cut
    // short, an overlong form, a surrogate, or a code point past U+10FFFF.
    std::optional<Character> characterAt (std::string_view text, std::size_t at);

    // Where the first byte that isn't part of a valid character is, or
    // nullopt if all of the text is valid UTF-8.
    std::optional<std::size_t> firstInvalidByte (std::string_view text);

    inline bool isValid (std::string_view text) { return ! firstInvalidByte (text); }

    // The UTF-8 byte order mark, U+FEFF, which some editors put at the start of a file.
    inline constexpr std::string_view byteOrderMark = "\xEF\xBB\xBF";
}
