#pragma once

// Reading JSON with Hocket's limits (readJson), as every JSON file and
// message Hocket reads is read; and reading a JSON file strictly, as
// project.json and a kit's kit.json are read (SPEC §4.4, §8.4): every key
// required, unknown and duplicate keys refused, and each error at its place
// in the file, written for an LLM reader with an example of what's valid.

#include "core/project/JsonText.h"
#include "core/project/Project.h"

#include <nlohmann/json.hpp>

#include <cstddef>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace hocket::project
{
    // How deep JSON Hocket reads may nest: objects and arrays inside one
    // another, the outermost at depth 1 (SPEC §4.1). Everything Hocket reads
    // is far shallower (a project.json is 5 deep, an MCP tool call 6), and
    // nlohmann copies and writes nested values by recursion, so a value
    // thousands deep would overflow the stack.
    inline constexpr int maxJsonDepth = 64;

    // JSON read with Hocket's limits (readJson).
    struct JsonRead
    {
        enum class Problem
        {
            none,
            syntax,          // not valid JSON
            tooDeep,         // nested deeper than maxJsonDepth
            numberOutOfRange, // a number past what a double holds, like 1e999
            tooManyValues     // more values than the limit the reader was given
        };

        std::optional<nlohmann::json> value; // set when there's no problem
        Problem problem = Problem::none;
        std::size_t offset = 0; // where the problem is, in bytes
        std::string detail;     // what it is, for a message that names the text: "a number too big to read, 1e999"
    };

    // Parses JSON text no deeper than maxJsonDepth, whose numbers a double
    // holds, and with at most maxValues values (objects, arrays, strings,
    // numbers, true, false and null; object keys aside). Never throws. Every
    // JSON file and message Hocket reads comes through here: project.json,
    // kit.json, the files in .hocket, the API's messages, and the bridge's.
    JsonRead readJson (std::string_view text, std::size_t maxValues = std::numeric_limits<std::size_t>::max());

    // The text of a member of the outermost object, if it's a string or a
    // number, found without parsing the rest: for a request's ID in a
    // message that can't be read as a whole (too big, too deep, or not JSON
    // after it). Empty if there's none.
    std::optional<std::string_view> memberText (std::string_view text, std::string_view key);

    struct KeySpec
    {
        std::string_view name;
        std::string_view example; // a valid value, written as JSON
    };

    // A key that belongs on another kind of object, and what to say about it.
    struct MisplacedKey
    {
        std::string_view name;
        std::string_view message;
    };

    // The example given for a key; empty if keys has no such key.
    std::string_view exampleFor (std::span<const KeySpec> keys, std::string_view name);

    // { "id": "trk-bass", ... }, from each key's example.
    std::string exampleObject (std::span<const KeySpec> keys);

    // "'text'" and "\"text\"", for messages.
    // A value from the file, in quotes, cut short when it's long (core/Quoting.h).
    std::string singleQuoted (std::string_view text);
    std::string jsonQuoted (std::string_view text);

    // One file's text and the errors found in it, each at its line and column.
    class StrictJson
    {
    public:
        using Json = nlohmann::json;

        // fileName is what errors name: "project.json", "kit.json".
        StrictJson (std::string_view text, std::string fileName);

        // The parsed text, or nullopt after reporting why it isn't valid JSON.
        // Positions are kept, for errors.
        std::optional<Json> parse();

        void errorAtOffset (std::size_t offset, std::string message);
        void errorAt (const Json& value, std::string message);

        // Where a value starts in the text: a string's opening quote.
        std::size_t offsetOf (const Json& value) const;
        int lineOf (const Json& value) const;

        // Reports a value that isn't an object, with an example of one.
        bool requireObject (const Json& value, const std::string& where, std::span<const KeySpec> keys);

        // Duplicate, unknown and missing keys: every key in `keys` is required.
        // A misplaced key gets its own message instead of "unknown key".
        void checkKeys (const Json& object, const std::string& where, std::span<const KeySpec> keys,
                        std::span<const MisplacedKey> misplaced = {});

        static const Json* member (const Json& object, std::string_view key);

        // A member of the type asked for, or nullopt (or nullptr) after
        // reporting what it should be. A missing key is left to checkKeys.
        std::optional<std::string> readString (const Json& object, std::string_view key, const std::string& where,
                                               std::span<const KeySpec> keys);
        const Json* readArray (const Json& object, std::string_view key, const std::string& where, std::span<const KeySpec> keys);
        std::optional<bool> readBool (const Json& object, std::string_view key, const std::string& where);

        // "format" must be `format`, and "formatVersion" exactly `version`:
        // a newer one says it was written by a newer Hocket. `what` names the
        // file's kind for messages: "project", "kit manifest".
        void checkFormat (const Json& root, const std::string& where, std::span<const KeySpec> keys, std::string_view format, int version,
                          std::string_view what);

    protected:
        std::string_view text;
        LineIndex lines;
        std::string fileName;
        std::vector<Diagnostic> errors;
    };
}
