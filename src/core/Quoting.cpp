#include "core/Quoting.h"

namespace hocket
{
std::string excerpt (std::string_view text)
{
    return std::string (text);
}

std::string quotedInput (std::string_view text, char quote)
{
    return quote + std::string (text) + quote;
}
}
