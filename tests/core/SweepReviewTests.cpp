// The review of bug sweep area 4's PR (#4, 2026-12-05): its findings' tests
// that live in hocket_core. Names that hide nothing and compare as history's
// author filter does; values quoted in errors, cut short; and a limit on how
// many JSON values a message may hold. Each came in failing (should_fail)
// before its fix.

#include "BusTesting.h"
#include "core/Quoting.h"
#include "core/notes/DrumMap.h"
#include "core/notes/Notes.h"
#include "core/notes/NotesSyntax.h"
#include "core/project/Project.h"
#include "core/project/Rules.h"
#include "core/project/StrictJson.h"
#include "core/units/Units.h"

#include <doctest/doctest.h>

#include <chrono>

using namespace hocket;
using namespace hocket::commands;
using Problem = project::JsonRead::Problem;

namespace
{
    const Author lee { "Lee" };

    bool contains (const std::string& text, std::string_view part)
    {
        return text.find (part) != std::string::npos;
    }

    // Invisible characters, and ones that change the direction of the text around them.
    const std::vector<std::pair<std::string, std::string>> invisible {
        { "a zero-width space (U+200B)", "\xE2\x80\x8B" },
        { "a word joiner (U+2060)", "\xE2\x81\xA0" },
        { "a byte order mark (U+FEFF)", "\xEF\xBB\xBF" },
        { "a soft hyphen (U+00AD)", "\xC2\xAD" },
        { "a left-to-right mark (U+200E)", "\xE2\x80\x8E" },
        { "a right-to-left override (U+202E)", "\xE2\x80\xAE" },
        { "a right-to-left isolate (U+2067)", "\xE2\x81\xA7" },
        { "an Arabic letter mark (U+061C)", "\xD8\x9C" },
        { "a Hangul filler (U+3164)", "\xE3\x85\xA4" },
        { "a tag character (U+E0041)", "\xF3\xA0\x81\x81" },
    };

    const std::string zeroWidthNonJoiner = "\xE2\x80\x8C";
    const std::string zeroWidthJoiner = "\xE2\x80\x8D";
    const std::string womanTechnologist = "\xF0\x9F\x91\xA9" + zeroWidthJoiner + "\xF0\x9F\x92\xBB"; // an emoji made with the joiner
    const std::string persianWord = "\xD9\x85\xDB\x8C" + zeroWidthNonJoiner + "\xD8\xAE\xD9\x88\xD8\xA7\xD9\x87\xD9\x85"; // needs the non-joiner
    const std::string variationSelector16 = "\xEF\xB8\x8F";
}

//==============================================================================
// Findings 1, 3 and 4: names. One that hides nothing, compared as history's
// author filter compares, numbered once per label a session has used.

TEST_CASE ("review #1: an author's name or label hides nothing: no invisible characters, and no space at either end" * doctest::should_fail())
{
    for (const auto& [what, character] : invisible)
    {
        CAPTURE (what);
        CHECK_FALSE (project::isAuthorNameText ("Lee" + character, 64));
        CHECK_FALSE (project::isAuthorNameText (character + "Claude", 64));
        CHECK (project::authorNameText ("you" + character, 64) == "you");
    }

    // The joiners too: an author's name has no need of them.
    CHECK_FALSE (project::isAuthorNameText ("Lee" + zeroWidthJoiner, 64));
    CHECK_FALSE (project::isAuthorNameText ("Lee" + zeroWidthNonJoiner, 64));

    for (const auto* space : { " ", "\xC2\xA0", "\xE3\x80\x80" }) // a space, a no-break space, an ideographic space
    {
        CAPTURE (space);
        CHECK_FALSE (project::isAuthorNameText ("Lee" + std::string (space), 64));
        CHECK_FALSE (project::isAuthorNameText (std::string (space) + "Lee", 64));
        CHECK (project::authorNameText (std::string (space) + "Lee" + space, 64) == "Lee");
    }

    CHECK (project::isAuthorNameText ("Lee Smith", 64));
    CHECK (project::isAuthorNameText ("\xC3\x9Cn\xC3\xAF \xE3\x83\x86\xE3\x82\xB9\xE3\x83\x88", 64));
    CHECK (project::isAuthorNameText ("Claude \xF0\x9F\x8E\xB9", 64)); // an emoji without a joiner
    CHECK (project::authorNameText ("Lee\xE2\x80\x8B Smith\xE2\x80\xAE ", 64) == "Lee Smith");
}

TEST_CASE ("review #1: track, save and transaction names refuse invisible and direction-changing characters, and keep the joiners" * doctest::should_fail())
{
    for (const auto& [what, character] : invisible)
    {
        CAPTURE (what);
        const auto problem = project::trackNameProblem ("Bass" + character);
        REQUIRE (problem);
        CHECK (contains (*problem, "invisible"));
        CHECK_FALSE (project::isNameText (character + "Keys", 64));
    }

    CHECK_FALSE (project::trackNameProblem (womanTechnologist + " Keys"));
    CHECK_FALSE (project::trackNameProblem (persianWord));
    CHECK (project::isNameText ("before the " + womanTechnologist + " bridge", 64));

    CommandBus bus (project::Project {});
    const auto added = bus.execute (AddTrack { "midi", "Bass\xE2\x80\x8B", {}, {}, {} }, lee);
    CHECK_FALSE (added.ok);
    CHECK (contains (added.message, "invisible"));
    CHECK (bus.execute (AddTrack { "midi", womanTechnologist + " Keys", {}, {}, {} }, lee).ok);
    CHECK_FALSE (bus.execute (RenameTrack { bus.project().tracks.front().id, "Keys\xE2\x80\xAE" }, lee).ok);

    const auto began = bus.beginTransaction (lee, "wrote\xE2\x80\x8B bridge");
    CHECK_FALSE (began.ok);
    CHECK (contains (began.message, "invisible"));

    // Refused for its name before anything else.
    const auto saved = bus.save ({ "before\xE2\x81\xA7 the bridge" }, lee);
    CHECK_FALSE (saved.ok);
    CHECK (contains (saved.message, "invisible"));
}

TEST_CASE ("review #1: a project.json whose track name hides a character doesn't load, saying where" * doctest::should_fail())
{
    const auto json = R"({ "format": "hocket-project", "formatVersion": 0, "tempo": 120, "timeSignature": "4/4", "tracks": [ )"
                      R"({ "id": "trk-bass", "name": "Bass)" "\xE2\x80\x8B" R"(", "type": "midi", "volume": "0dB", "pan": "C", "mute": false, )"
                      R"("solo": false, "devices": [], "clips": [] } ] })";
    const auto loaded = project::parse (json, [] (const std::string&) { return std::optional<std::string>(); });

    CHECK_FALSE (loaded.project);
    REQUIRE_FALSE (loaded.errors.empty());
    CHECK (contains (project::formatDiagnostic (loaded.errors.front()), "invisible"));
}

TEST_CASE ("review #3: names are compared as history's author filter compares them, whatever their case or variation selectors"
           * doctest::should_fail())
{
    CHECK (nameKey ("LEE") == nameKey ("Lee"));
    CHECK (nameKey ("Claude (My-Song)") == nameKey ("claude (my-song)"));
    CHECK (nameKey ("Lee" + variationSelector16) == nameKey ("Lee"));
    CHECK (isReservedName ("YOU"));
    CHECK (isReservedName ("you" + variationSelector16));
    CHECK (isReservedName ("Others"));
    CHECK_FALSE (isReservedName ("yours"));
}

TEST_CASE ("review #4: a session's number is part of its display name, but not of the name its saves are kept under" * doctest::should_fail())
{
    const Author second { "Claude", "s2", "my-song", 2 };
    const Author unlabelled { "Claude", "s3", "", 3 };

    CHECK (displayName (second) == "Claude (my-song, session 2)");
    CHECK (displayName (unlabelled) == "Claude (session 3)");
    CHECK (displayName (Author { "Claude", "s1", "my-song" }) == "Claude (my-song)");
    CHECK (nameForSaves (second) == "Claude (my-song)");
    CHECK (nameForSaves (unlabelled) == "Claude");
}

//==============================================================================
// Finding 8: a message of millions of tiny values took a second and a
// gigabyte to read; finding 9: errors quoted bad values whole.

TEST_CASE ("review #7: JSON with more values than the reader allows is refused before it's parsed" * doctest::should_fail())
{
    CHECK (project::readJson (R"({"a": 1, "b": [true, false, null], "c": "x"})", 7).value);
    const auto over = project::readJson (R"({"a": 1, "b": [true, false, null], "c": "x"})", 6);
    CHECK_FALSE (over.value);
    CHECK (over.problem == Problem::tooManyValues);
    CHECK (contains (over.detail, "more than 6 values"));

    // Keys aren't values; a string holding brackets is one value.
    CHECK (project::readJson (R"({"[[[": "]]] {{{", "k": "v"})", 3).value);

    // 16 MiB of empty objects, refused without building any of them.
    std::string many = "[";
    while (many.size() < 16 * 1024 * 1024)
        many += "{},";
    many.back() = ']';

    const auto start = std::chrono::steady_clock::now();
    const auto refused = project::readJson (many, 100'000);
    const auto took = std::chrono::steady_clock::now() - start;

    CHECK (refused.problem == Problem::tooManyValues);
    CHECK (took < std::chrono::milliseconds (300));
}

TEST_CASE ("review #8: an error quotes a long bad value cut to a few dozen characters, with its length" * doctest::should_fail())
{
    const std::string huge (1'000'000, 'x');
    const auto isShort = [] (const std::string& message) { return message.size() < 400; };

    CHECK (quotedInput ("trk-bass") == "'trk-bass'");
    CHECK (quotedInput (huge) == "'" + std::string (40, 'x') + "\xE2\x80\xA6' (1000000 bytes)");
    CHECK (excerpt (std::string (59, 'y')) == std::string (59, 'y'));

    // Never part of a character: 30 two-byte letters and then many more.
    const auto accented = excerpt (std::string (200, 'a') + std::string ("\xC3\xA9") + huge);
    CHECK (accented.starts_with (std::string (40, 'a')));

    std::string letters;
    for (int i = 0; i < 100; ++i)
        letters += "\xC3\xA9";
    CHECK (excerpt (letters) == letters.substr (0, 80) + "\xE2\x80\xA6 (200 bytes)");

    // In each place a value from outside is quoted.
    CHECK (isShort (*project::idProblem ("trk-" + huge, project::IdKind::track)));
    CHECK (isShort (*project::idProblem (huge, project::IdKind::clip)));
    CHECK (isShort (project::unknownTrackMessage (project::Project {}, "trk-" + huge)));
    CHECK (isShort (project::unknownClipMessage (project::Project {}, "clp-" + huge, "read_clip")));
    CHECK (isShort (project::parseTrackType (huge).error));
    CHECK (isShort (*project::kitNameProblem (huge)));
    CHECK (isShort (*project::clipFileProblem ("clips/" + huge)));
    CHECK (isShort (*notes::drumNameProblem (huge)));
    CHECK (isShort (notes::parsePitch (huge).error));
    CHECK (isShort (notes::parsePosition ("1." + huge, {}).error));
    CHECK (isShort (notes::parseLength (huge).error));
    CHECK (isShort (notes::parseVelocity ("v" + huge).error));
    CHECK (isShort (units::parse ("-3" + huge, units::volume()).error));
    CHECK (isShort (units::parsePan (huge).error));

    const auto parsedClip = notes::parse ("@length 1bar\n\n1.1 " + huge + " 1/4 v100\n");
    REQUIRE_FALSE (parsedClip.errors.empty());
    CHECK (isShort (parsedClip.errors.front().message));

    const auto number = project::readJson ("[1" + std::string (1'000'000, '0') + "]");
    CHECK (isShort (number.detail));

    // nlohmann's own message quotes what it last read: here, a whole string.
    const auto badString = project::readJson ("{\"a\": \"" + huge + "\x01\"}");
    CHECK (badString.problem == Problem::syntax);
    CHECK (isShort (badString.detail));

    const auto unknownKey = project::parse (R"({ "format": "hocket-project", "formatVersion": 0, "tempo": 120, "timeSignature": "4/4", "tracks": [], ")"
                                                + huge + R"(": 1 })",
                                            [] (const std::string&) { return std::optional<std::string>(); });
    REQUIRE_FALSE (unknownKey.errors.empty());
    CHECK (isShort (project::formatDiagnostic (unknownKey.errors.front())));
}
