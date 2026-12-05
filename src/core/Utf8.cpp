#include "core/Utf8.h"

namespace hocket::utf8
{
std::optional<Character> characterAt (std::string_view text, std::size_t at)
{
    if (at >= text.size())
        return {};

    const auto lead = static_cast<unsigned char> (text[at]);

    if (lead < 0x80)
        return Character { lead, 1 };

    // The sequence's length, and the smallest code point it may encode
    // (anything smaller has a shorter form, so this one is overlong).
    std::size_t length = 0;
    char32_t codePoint = 0;
    char32_t smallest = 0;

    if ((lead & 0xe0) == 0xc0)
    {
        length = 2;
        codePoint = lead & 0x1f;
        smallest = 0x80;
    }
    else if ((lead & 0xf0) == 0xe0)
    {
        length = 3;
        codePoint = lead & 0x0f;
        smallest = 0x800;
    }
    else if ((lead & 0xf8) == 0xf0)
    {
        length = 4;
        codePoint = lead & 0x07;
        smallest = 0x10000;
    }
    else
    {
        return {};
    }

    if (at + length > text.size())
        return {};

    for (std::size_t i = 1; i < length; ++i)
    {
        const auto next = static_cast<unsigned char> (text[at + i]);

        if ((next & 0xc0) != 0x80)
            return {};

        codePoint = (codePoint << 6) | (next & 0x3f);
    }

    if (codePoint < smallest || codePoint > 0x10ffff || (codePoint >= 0xd800 && codePoint <= 0xdfff))
        return {};

    return Character { codePoint, length };
}

std::optional<std::size_t> firstInvalidByte (std::string_view text)
{
    for (std::size_t i = 0; i < text.size();)
    {
        const auto character = characterAt (text, i);

        if (! character)
            return i;

        i += character->length;
    }

    return {};
}
}
