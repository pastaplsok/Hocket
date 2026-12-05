#include "core/Quoting.h"

#include "core/Utf8.h"

#include <optional>

namespace hocket
{
namespace
{
    // Where the text is cut, in bytes, or nullopt if it's short enough to show whole.
    std::optional<std::size_t> cutAt (std::string_view text)
    {
        std::size_t characters = 0;
        std::size_t cut = text.size();

        for (std::size_t i = 0; i < text.size();)
        {
            if (characters == excerptCharacters)
                cut = i;

            if (++characters > maxQuotedCharacters)
                return cut;

            const auto character = utf8::characterAt (text, i);
            i += character ? character->length : 1;
        }

        return {};
    }

    std::string lengthText (std::string_view text)
    {
        return " (" + std::to_string (text.size()) + " bytes)";
    }

    constexpr std::string_view ellipsis = "\xE2\x80\xA6";
}

std::string excerpt (std::string_view text)
{
    if (const auto cut = cutAt (text))
        return std::string (text.substr (0, *cut)) + std::string (ellipsis) + lengthText (text);

    return std::string (text);
}

std::string quotedInput (std::string_view text, char quote)
{
    if (const auto cut = cutAt (text))
        return quote + std::string (text.substr (0, *cut)) + std::string (ellipsis) + quote + lengthText (text);

    return quote + std::string (text) + quote;
}
}
