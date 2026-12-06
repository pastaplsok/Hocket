#include "core/project/StrictJson.h"
#include "core/Quoting.h"

#include "core/Suggestions.h"
#include "core/Utf8.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <set>

namespace hocket::project
{
std::string_view exampleFor (std::span<const KeySpec> keys, std::string_view name)
{
    for (const auto& key : keys)
        if (key.name == name)
            return key.example;

    return {};
}

std::string exampleObject (std::span<const KeySpec> keys)
{
    std::string text = "{ ";

    for (const auto& key : keys)
        text += (text.size() > 2 ? ", " : "") + jsonQuoted (key.name) + ": " + std::string (key.example);

    return text + " }";
}

std::string singleQuoted (std::string_view text)
{
    return quotedInput (text);
}

std::string jsonQuoted (std::string_view text)
{
    return quotedInput (text, '"');
}

//==============================================================================
namespace
{
    bool isSpace (char c)
    {
        return c == ' ' || c == '\t' || c == '\r' || c == '\n';
    }

    bool isNumberCharacter (char c)
    {
        return (c >= '0' && c <= '9') || c == '-' || c == '+' || c == '.' || c == 'e' || c == 'E';
    }

    // Past the string whose opening quote is at `at`: after its closing quote,
    // or the text's end if it has none.
    std::size_t skipString (std::string_view text, std::size_t at)
    {
        for (auto i = at + 1; i < text.size(); ++i)
        {
            if (text[i] == '\\')
                ++i;
            else if (text[i] == '"')
                return i + 1;
        }

        return text.size();
    }

    // Whether a number token is past what a double holds, as nlohmann would
    // find it: only one with an exponent, or more than 300 digits, can be.
    bool overflows (std::string_view number)
    {
        if (number.find_first_of ("eE") == std::string_view::npos && number.size() <= 300)
            return false;

        const std::string token (number);
        char* end = nullptr;
        return std::isinf (std::strtod (token.c_str(), &end));
    }

    struct Scan
    {
        JsonRead::Problem problem = JsonRead::Problem::none;
        std::size_t offset = 0;
        std::string_view number; // the one too big
    };

    // JSON's tokens, as far as nesting, numbers and values go: strings
    // (escapes and all) are skipped whole, so brackets and digits in them
    // don't count. The first problem in the text, or none. Never recursive,
    // so any depth is safe.
    Scan scan (std::string_view text, std::size_t maxValues)
    {
        int depth = 0;
        std::size_t values = 0;

        // Counts one more value: true while there's room for it.
        const auto counted = [&values, maxValues] { return ++values <= maxValues; };

        for (std::size_t i = 0; i < text.size();)
        {
            const auto c = text[i];

            if (c == '"')
            {
                const auto start = i;
                i = skipString (text, i);

                // A key is followed by a colon, and isn't a value.
                auto next = i;

                while (next < text.size() && isSpace (text[next]))
                    ++next;

                if ((next >= text.size() || text[next] != ':') && ! counted())
                    return { JsonRead::Problem::tooManyValues, start, {} };
            }
            else if (c == '[' || c == '{')
            {
                if (++depth > maxJsonDepth)
                    return { JsonRead::Problem::tooDeep, i, {} };

                if (! counted())
                    return { JsonRead::Problem::tooManyValues, i, {} };

                ++i;
            }
            else if (c == ']' || c == '}')
            {
                --depth;
                ++i;
            }
            else if (c == '-' || (c >= '0' && c <= '9'))
            {
                const auto start = i;

                while (i < text.size() && isNumberCharacter (text[i]))
                    ++i;

                if (const auto number = text.substr (start, i - start); overflows (number))
                    return { JsonRead::Problem::numberOutOfRange, start, number };

                if (! counted())
                    return { JsonRead::Problem::tooManyValues, start, {} };
            }
            else if (c == 't' || c == 'f' || c == 'n')
            {
                // Outside strings, each of true, false and null has just one of these letters.
                if (! counted())
                    return { JsonRead::Problem::tooManyValues, i, {} };

                ++i;
            }
            else
            {
                ++i;
            }
        }

        return {};
    }
}

JsonRead readJson (std::string_view text, std::size_t maxValues)
{
    const auto found = scan (text, maxValues);

    if (found.problem == JsonRead::Problem::tooDeep)
        return { {}, found.problem, found.offset,
                 "is nested more than " + std::to_string (maxJsonDepth) + " deep here: objects and arrays inside one another "
                     + std::to_string (maxJsonDepth + 1) + " times, where nothing Hocket reads needs more than a few" };

    if (found.problem == JsonRead::Problem::tooManyValues)
        return { {}, found.problem, found.offset,
                 "has more than " + std::to_string (maxValues) + " values by here (objects, arrays, strings, numbers, true, false and null, "
                     "not counting keys), so it wasn't read: a tool call holds a few dozen" };

    if (found.problem == JsonRead::Problem::numberOutOfRange)
        return { {}, found.problem, found.offset,
                 "has a number too big to read here, " + excerpt (found.number) + ": a number can be at most about 1.8e308" };

    JsonRead read;

    try
    {
        // In place, so the values' positions come through intact.
        read.value.emplace (nlohmann::json::parse (text));
    }
    catch (const nlohmann::json::exception& e)
    {
        // e.what() is "[json.exception.parse_error.101] parse error at line 3, column 5: <detail>"
        std::string detail = e.what();

        if (const auto column = detail.find ("column "); column != std::string::npos)
            if (const auto colon = detail.find (": ", column); colon != std::string::npos)
                detail = detail.substr (colon + 2);

        const auto* parseError = dynamic_cast<const nlohmann::json::parse_error*> (&e);
        const auto byte = parseError != nullptr ? parseError->byte : 0;

        // nlohmann ends with what it last read, which can be a whole string: cut it short.
        if (const auto at = detail.find ("last read: '"); at != std::string::npos && detail.ends_with ('\''))
        {
            const auto from = at + std::string_view ("last read: ").size();
            detail = detail.substr (0, from) + quotedInput (std::string_view (detail).substr (from + 1, detail.size() - from - 2));
        }

        read.value.reset();
        read.problem = JsonRead::Problem::syntax;
        read.offset = std::min (byte > 0 ? byte - 1 : 0, text.size());
        read.detail = "isn't valid JSON: " + detail;
    }

    return read;
}

std::optional<std::string_view> memberText (std::string_view text, std::string_view key)
{
    std::size_t i = text.starts_with (utf8::byteOrderMark) ? utf8::byteOrderMark.size() : 0;

    const auto skipSpaces = [&text, &i]
    {
        while (i < text.size() && isSpace (text[i]))
            ++i;
    };

    skipSpaces();

    if (i >= text.size() || text[i] != '{')
        return {};

    ++i;

    while (true)
    {
        skipSpaces();

        if (i >= text.size() || text[i] != '"')
            return {};

        const auto keyStart = i;
        i = skipString (text, i);
        const auto raw = text.substr (keyStart + 1, i - keyStart - 2);

        // A key with escapes is decoded first: "id" is "id".
        bool matches = raw == key;

        if (! matches && raw.find ('\\') != std::string_view::npos)
            if (const auto decoded = nlohmann::json::parse (text.substr (keyStart, i - keyStart), nullptr, false); decoded.is_string())
                matches = decoded.get<std::string>() == key;

        skipSpaces();

        if (i >= text.size() || text[i] != ':')
            return {};

        ++i;
        skipSpaces();

        if (i >= text.size())
            return {};

        const auto valueStart = i;

        if (text[i] == '"')
        {
            i = skipString (text, i);
        }
        else if (text[i] == '{' || text[i] == '[')
        {
            if (matches)
                return {};

            // Past the nested value, counting brackets outside strings.
            for (int depth = 0; i < text.size();)
            {
                if (text[i] == '"')
                {
                    i = skipString (text, i);
                    continue;
                }

                if (text[i] == '{' || text[i] == '[')
                    ++depth;
                else if ((text[i] == '}' || text[i] == ']') && --depth == 0)
                {
                    ++i;
                    break;
                }

                ++i;
            }
        }
        else
        {
            while (i < text.size() && ! isSpace (text[i]) && text[i] != ',' && text[i] != '}')
                ++i;
        }

        if (matches)
            return text.substr (valueStart, i - valueStart);

        skipSpaces();

        if (i >= text.size() || text[i] != ',')
            return {};

        ++i;
    }
}

//==============================================================================
StrictJson::StrictJson (std::string_view jsonText, std::string name)
    : text (jsonText), lines (jsonText), fileName (std::move (name))
{
}

std::optional<StrictJson::Json> StrictJson::parse()
{
    auto read = readJson (text);

    if (read.value)
        return std::move (read.value);

    auto message = fileName + " " + read.detail;

    if (read.problem == JsonRead::Problem::syntax)
    {
        const auto offset = read.offset;
        const auto at = offset < text.size() ? text[offset] : '\0';
        auto before = offset;

        while (before > 0 && std::string_view (" \t\r\n").find (text[before - 1]) != std::string_view::npos)
            --before;

        if ((at == '}' || at == ']') && before > 0 && text[before - 1] == ',')
            message += " (JSON doesn't allow a comma before a closing bracket)";
        else if (at == '/' || (offset > 0 && text[offset - 1] == '/'))
            message += " (JSON doesn't allow comments)";
    }

    errorAtOffset (read.offset, std::move (message));
    return {};
}

void StrictJson::errorAtOffset (std::size_t offset, std::string message)
{
    const auto position = lines.positionOf (offset);
    errors.push_back ({ fileName, position.line, position.column, std::move (message) });
}

void StrictJson::errorAt (const Json& value, std::string message)
{
    errorAtOffset (offsetOf (value), std::move (message));
}

std::size_t StrictJson::offsetOf (const Json& value) const
{
    return value.is_string() ? stringStart (text, value.end_pos()) : value.start_pos();
}

int StrictJson::lineOf (const Json& value) const
{
    return lines.positionOf (offsetOf (value)).line;
}

bool StrictJson::requireObject (const Json& value, const std::string& where, std::span<const KeySpec> keys)
{
    if (value.is_object())
        return true;

    errorAt (value, where + " should be an object: " + exampleObject (keys));
    return false;
}

void StrictJson::checkKeys (const Json& object, const std::string& where, std::span<const KeySpec> keys, std::span<const MisplacedKey> misplaced)
{
    std::set<std::string> seen;

    for (const auto& [key, offset] : keysOfObject (text, object.start_pos()))
    {
        if (! seen.insert (key).second)
        {
            errorAtOffset (offset, where + ": " + jsonQuoted (key) + " appears twice; keep only one");
            continue;
        }

        if (! exampleFor (keys, key).empty())
            continue;

        if (const auto found = std::ranges::find (misplaced, key, &MisplacedKey::name); found != misplaced.end())
        {
            errorAtOffset (offset, where + ": " + std::string (found->message));
            continue;
        }

        std::string message = where + ": unknown key " + jsonQuoted (key);

        for (const auto& spec : keys)
            if (editDistance (key, spec.name) <= 2)
                message += " (did you mean " + jsonQuoted (spec.name) + "?)";

        message += "; the keys are ";

        for (std::size_t i = 0; i < keys.size(); ++i)
            message += (i > 0 ? ", " : "") + jsonQuoted (keys[i].name);

        errorAtOffset (offset, std::move (message));
    }

    for (const auto& spec : keys)
        if (! object.contains (spec.name))
            errorAt (object, where + ": missing " + jsonQuoted (spec.name) + "; add e.g. " + jsonQuoted (spec.name) + ": " + std::string (spec.example));
}

const StrictJson::Json* StrictJson::member (const Json& object, std::string_view key)
{
    const auto found = object.find (key);
    return found == object.end() ? nullptr : &*found;
}

std::optional<std::string> StrictJson::readString (const Json& object, std::string_view key, const std::string& where,
                                                   std::span<const KeySpec> keys)
{
    const auto* value = member (object, key);

    if (value == nullptr)
        return {}; // reported by checkKeys

    if (! value->is_string())
    {
        errorAt (*value, where + ": " + jsonQuoted (key) + " should be a string, e.g. " + std::string (exampleFor (keys, key)));
        return {};
    }

    return value->get<std::string>();
}

const StrictJson::Json* StrictJson::readArray (const Json& object, std::string_view key, const std::string& where, std::span<const KeySpec> keys)
{
    const auto* value = member (object, key);

    if (value == nullptr)
        return nullptr;

    if (! value->is_array())
    {
        errorAt (*value, where + ": " + jsonQuoted (key) + " should be an array, e.g. " + std::string (exampleFor (keys, key)));
        return nullptr;
    }

    return value;
}

std::optional<bool> StrictJson::readBool (const Json& object, std::string_view key, const std::string& where)
{
    const auto* value = member (object, key);

    if (value == nullptr)
        return {}; // reported by checkKeys

    if (! value->is_boolean())
    {
        errorAt (*value, where + ": " + jsonQuoted (key) + " should be true or false, without quotes");
        return {};
    }

    return value->get<bool>();
}

void StrictJson::checkFormat (const Json& root, const std::string& where, std::span<const KeySpec> keys, std::string_view format, int version,
                              std::string_view what)
{
    if (const auto written = readString (root, "format", where, keys); written && *written != format)
        errorAt (root.at ("format"), where + ": \"format\" must be " + jsonQuoted (format) + "; this doesn't look like a Hocket " + std::string (what)
                                         + " file");

    if (const auto* written = member (root, "formatVersion"))
    {
        if (! written->is_number_integer())
            errorAt (*written, where + ": \"formatVersion\" should be a whole number, e.g. " + std::to_string (version));
        else if (const auto number = written->get<std::int64_t>(); number > version)
            errorAt (*written, where + ": the " + std::string (what) + " is format version " + std::to_string (number)
                                   + ", but this build of Hocket reads only format version " + std::to_string (version)
                                   + "; it was written by a newer Hocket");
        else if (number < version)
            errorAt (*written, where + ": \"formatVersion\" must be " + std::to_string (version));
    }
}
}
