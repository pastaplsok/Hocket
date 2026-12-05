#pragma once

// Quoting a value that came from outside (a tool call's argument, a token in
// a .notes file, a key in project.json) in an error message (SPEC §6.3). The
// value may be any length, up to a whole message, so a long one is cut:
// what's wrong with it is said by the message around it, and the start is
// enough to find it.

#include <cstddef>
#include <string>
#include <string_view>

namespace hocket
{
    // Values longer than this many characters are cut to their first
    // excerptCharacters.
    inline constexpr std::size_t maxQuotedCharacters = 60;
    inline constexpr std::size_t excerptCharacters = 40;

    // The text, or, when it's longer than maxQuotedCharacters characters, its
    // first excerptCharacters, "…" and its length: "[0,0,0,0,…] (16777148
    // bytes)". It never splits a character.
    std::string excerpt (std::string_view text);

    // The text in quotes, as excerpt cuts it: 'trk-bass', or
    // 'aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa…' (16777216 bytes).
    std::string quotedInput (std::string_view text, char quote = '\'');
}
