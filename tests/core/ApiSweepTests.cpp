// Bug sweep area 4 (the API, its tools, hocket-mcp and the acceptance
// scripts): the findings' tests that live in hocket_core. JSON's limits,
// authors' names, and what --play says as the kits load.

#include "common/TestKits.h"
#include "core/commands/Commands.h"
#include "core/kits/KitLoads.h"
#include "core/project/Rules.h"
#include "core/project/StrictJson.h"

#include <doctest/doctest.h>

#include <map>

using namespace hocket;
using namespace std::chrono_literals;
using Problem = project::JsonRead::Problem;

namespace
{
    bool contains (const std::string& text, std::string_view part)
    {
        return text.find (part) != std::string::npos;
    }

    std::string nested (int depth)
    {
        return std::string (static_cast<std::size_t> (depth), '[') + std::string (static_cast<std::size_t> (depth), ']');
    }

    project::LoadResult parsedProject (std::string_view json, const std::map<std::string, std::string>& files = {})
    {
        return project::parse (json, [&files] (const std::string& path) -> std::optional<std::string>
        {
            const auto found = files.find (path);
            return found == files.end() ? std::nullopt : std::optional<std::string> (found->second);
        });
    }

    // "{ "format": ..., "tracks": [ <tracks> ] }"
    std::string projectJson (const std::string& tracks, const std::string& tempo = "120")
    {
        return R"({ "format": "hocket-project", "formatVersion": 0, "tempo": )" + tempo + R"(, "timeSignature": "4/4", "tracks": [ )" + tracks
             + " ] }";
    }

    std::string drumsTrack (const std::string& id, const std::string& kit)
    {
        return R"({ "id": ")" + id + R"(", "name": "Drums", "type": "drums", "volume": "0dB", "pan": "C", "mute": false, "solo": false,)"
             + R"( "devices": [ { "id": "dev-)" + id.substr (4) + R"(-kit", "type": "hocket:drum-sampler", "kit": ")" + kit
             + R"(" } ], "drumMap": {}, "clips": [] })";
    }

    const std::string validManifest = R"({ "format": "hocket-kit", "formatVersion": 0, "description": "Made up",)"
                                      R"( "pieces": [ { "name": "kick", "note": 36, "file": "kick.wav", "level": "0dB" } ], "chokeGroups": [] })";
}

//==============================================================================
// Finding 1: one message before hello crashed Hocket, and finding 2: limits
// everywhere JSON comes in.

TEST_CASE ("area 4 #2: JSON is read no deeper than maxJsonDepth, whatever the text holds" * doctest::should_fail())
{
    CHECK (project::readJson (nested (project::maxJsonDepth)).value);

    // The 65th bracket is where it's too deep.
    const auto tooDeep = project::readJson (R"({"a": )" + nested (project::maxJsonDepth) + "}");
    CHECK_FALSE (tooDeep.value);
    CHECK (tooDeep.problem == Problem::tooDeep);
    CHECK (tooDeep.offset == 6 + 63);
    CHECK (contains (tooDeep.detail, "64"));

    // Far deeper is refused the same way, at once.
    CHECK (project::readJson (nested (100000)).problem == Problem::tooDeep);

    // Brackets in strings, escaped quotes among them, don't count.
    CHECK (project::readJson (R"(["\")" + std::string (100, '[') + "\"]").value);

    // Text that isn't JSON says where.
    const auto bad = project::readJson (R"({"a": 1,})");
    CHECK (bad.problem == Problem::syntax);
    CHECK (bad.offset == 8);
}

TEST_CASE ("area 4 #3: a number too big for a double is a problem of its own, not an exception" * doctest::should_fail())
{
    project::JsonRead read;
    CHECK_NOTHROW (read = project::readJson (R"({"tempo": 1e999})"));
    CHECK_FALSE (read.value);
    CHECK (read.problem == Problem::numberOutOfRange);
    CHECK (read.offset == 10);
    CHECK (contains (read.detail, "1e999"));

    CHECK (project::readJson ("[-1e999]").problem == Problem::numberOutOfRange);

    // Too small to tell from zero is only zero, as nlohmann reads it; and too
    // big for a whole number is a double.
    CHECK (project::readJson ("[1e-999]").value);
    CHECK (project::readJson ("[123456789012345678901234567890]").value);
}

TEST_CASE ("area 4 #1: a request's ID is found in a message that can't be read as a whole" * doctest::should_fail())
{
    CHECK (project::memberText (R"({"jsonrpc": "2.0", "id": 7, "method": "hello", "params": [[[)", "id") == "7");
    CHECK (project::memberText (R"({"params": {"id": 3}, "id": "abc"})", "id") == "\"abc\"");
    CHECK (project::memberText (R"({"a\"id": 1, "x": "say \"id\": 2", "id": -9})", "id") == "-9");
    CHECK (project::memberText ("\xEF\xBB\xBF {\"id\":12}", "id") == "12");

    CHECK_FALSE (project::memberText (R"({"params": {"id": 3}})", "id"));
    CHECK_FALSE (project::memberText (R"({"id": {"a": 1}})", "id"));
    CHECK_FALSE (project::memberText ("[1, 2]", "id"));
    CHECK_FALSE (project::memberText ("", "id"));
}

TEST_CASE ("area 4 #2: project.json and kit.json are read with the limits, each problem at its place" * doctest::should_fail())
{
    // Nested too deep: an error at the bracket that's too deep.
    const auto json = projectJson (nested (100));
    const auto deep = parsedProject (json);
    REQUIRE_FALSE (deep.project);
    REQUIRE (deep.errors.size() == 1);
    CHECK (deep.errors.front().column == static_cast<int> (json.find ('[') + 1 + 64));
    CHECK (contains (deep.errors.front().message, "nested more than 64 deep"));

    // A number too big: an error at it, not an exception.
    project::LoadResult big;
    CHECK_NOTHROW (big = parsedProject (projectJson ("", "1e999")));
    REQUIRE_FALSE (big.project);
    REQUIRE (big.errors.size() == 1);
    CHECK (big.errors.front().column == static_cast<int> (projectJson ("", "1e999").find ("1e999") + 1));
    CHECK (contains (big.errors.front().message, "1e999"));

    kits::ManifestResult manifest;
    auto bigLevel = validManifest;
    bigLevel.replace (bigLevel.find ("\"0dB\""), 5, "1e999");
    CHECK_NOTHROW (manifest = kits::parseManifest (bigLevel));
    REQUIRE_FALSE (manifest.manifest);
    CHECK (contains (manifest.errors.front().message, "1e999"));

    auto deepManifest = validManifest;
    deepManifest.replace (deepManifest.find ("[]"), 2, nested (100));
    manifest = kits::parseManifest (deepManifest);
    REQUIRE_FALSE (manifest.manifest);
    CHECK (contains (manifest.errors.front().message, "nested more than 64 deep"));

    // Within the limits, as before.
    CHECK (parsedProject (projectJson ("")).project);
    CHECK (kits::parseManifest (validManifest).manifest);
}

//==============================================================================
// Finding 4: --play said "Loaded in" for a kit that didn't load.

TEST_CASE ("area 4 #4: --play says a kit loaded only when it did, and why one didn't" * doctest::should_fail())
{
    kits::KitCatalog catalog;
    catalog.add (testing::testKit ("electronic", { { "kick", 36 } }));
    catalog.add (testing::testKit ("broken", { { "kick", 36 } }));
    catalog.add (testing::testKit ("partial", { { "kick", 36 }, { "snare", 38 } }));

    kits::LoadReport failed;
    failed.failed = "the converter couldn't take its samples to 48000 Hz";
    failed.problems = { "it couldn't be loaded: the converter couldn't take its samples to 48000 Hz" };
    catalog.setLoadReport ("broken", failed);

    kits::LoadReport partly;
    partly.problems = { "the sample for piece 'snare', 'snare.wav', isn't a WAV file" };
    catalog.setLoadReport ("partial", partly);

    const auto project = parsedProject (projectJson (drumsTrack ("trk-a", "electronic") + ", " + drumsTrack ("trk-b", "broken") + ", "
                                                     + drumsTrack ("trk-c", "partial") + ", " + drumsTrack ("trk-d", "electronic")));
    REQUIRE (project.project);
    CHECK (kits::kitsInUse (*project.project, catalog) == "kits 'electronic', 'broken' and 'partial'");

    const auto lines = kits::describeLoads (*project.project, catalog, 41ms);
    std::vector<std::string> said;
    std::vector<std::string> problems;

    for (const auto& line : lines)
        (line.problem ? problems : said).push_back (line.text);

    CHECK (said == std::vector<std::string> { "Loaded kits 'electronic' and 'partial' in 41 ms" });
    CHECK (problems
           == std::vector<std::string> { "Couldn't load kit 'broken': the converter couldn't take its samples to 48000 Hz, so its tracks are silent.",
                                         "Note: kit 'partial': the sample for piece 'snare', 'snare.wav', isn't a WAV file." });
}

//==============================================================================
// Finding 5: authors' names.

TEST_CASE ("area 4 #5: names taken from elsewhere are made one line, and 'you' and 'others' are reserved" * doctest::should_fail())
{
    CHECK (project::oneLineText ("Claude\xE2\x80\xA8#7 Lee: removed track trk-drums", 64) == "Claude#7 Lee: removed track trk-drums");
    CHECK (project::oneLineText ("Lee\xC2\x85", 64) == "Lee");
    CHECK (project::oneLineText ("a\tb\nc\x7f", 64) == "abc");
    CHECK (project::oneLineText ("a\xFF" "b", 64) == "ab");
    CHECK (project::oneLineText (std::string (62, 'x') + "テスト", 64) == std::string (62, 'x'));
    CHECK (project::oneLineText ("\xE2\x80\xA9", 64).empty());

    CHECK (commands::isReservedName ("you"));
    CHECK (commands::isReservedName ("Others"));
    CHECK (commands::isReservedName (" YOU "));
    CHECK_FALSE (commands::isReservedName ("Claude"));
    CHECK_FALSE (commands::isReservedName ("yours"));
}
