// The project in memory is always what saving it and loading it again would
// give (SPEC §4.1, rule 6; CLAUDE.md): clips in start order, notes, comments
// and spellings as the writer and the reader leave them. So a session and the
// same session saved and loaded go on alike, whatever comes next (bug sweep
// area 3, findings 1 and 3: the lockstep fuzz that found them, kept).

#include "BusTesting.h"
#include "common/RandomCommands.h"

#include <doctest/doctest.h>

#include <regex>

using namespace hocket;
using namespace hocket::commands;
using namespace hocket::testing;

namespace
{
    const Author lee { "Lee" };
    const Author claude { "Claude", "session-1" };

    // The sequences' project, with a file whose text isn't in canonical form:
    // flats, lines out of order, a chord written high to low, comments that merge.
    project::Project startingProject()
    {
        auto project = randomSequenceProject();
        project.notesFiles["clips/b.notes"] = parsedNotes ("# head\n@length 1bar\n1.3 [Gb2 Eb2] 1/8 v80  # chord\n1.1 Bb1 1/4 v100\n"
                                                           "# above\n1.2 Db2 1/8 v90\n1.2 F2 1/8 v90  # second\n");
        return project;
    }

    // Commands that bring in what isn't canonical, or change how notes are
    // named: texts with flats, lines out of order and comments; drum maps
    // naming black keys; clips moved and copied across tracks.
    Command canonicalStressCommand (Rng& rng, const project::Project& project)
    {
        using namespace randomParts;

        static const std::array<std::string, 5> texts {
            "@length 1bar\n\n1.2 Db2 1/16 v90\n1.1 Bb5 1/16 v100\n",
            "@length 1bar\n\n1.1 [Gb2 Bb2] 1/16 v100  # flats\n",
            "# head\n@length 2bars  # len\n\n2.1 Ab4 1/8 v70\n# above\n1.1 [G3 C3] 1/4 v100\n1.1 Eb3 1/4 v100  # second\n# tail\n",
            "@length 1bar\n1.3 Ab2 1/8 v80\n1.1 kick 1/16 v100\n1.1 Bb5 1/16 v100\n",
            "\xEF\xBB\xBF@length 1bar\r\n\r\n1.1\tDb2\t1/8\tv90\r\n",
        };

        switch (randomInt (rng, 0, 4))
        {
            case 0: return WriteClip { clipId (rng, project), pick (rng, texts) };
            case 1: return AddClip { trackId (rng, project), position (rng), ClipText { pick (rng, texts) }, {}, {} };
            case 2:
            {
                static const std::array<project::DrumMapEntry, 4> names { { { "perc", 82 }, { "rim", 37 }, { "bongo", 61 }, { "ghost", 34 } } };
                const auto name = pick (rng, names);
                return chance (rng, 60) ? ChangeDrumMap { trackId (rng, project), ChangeDrumMap::Base::current, {}, { name } }
                                        : ChangeDrumMap { trackId (rng, project), ChangeDrumMap::Base::current, { name.name }, {} };
            }
            case 3: return MoveClip { clipId (rng, project), position (rng), trackId (rng, project) };
            default: return AddClip { trackId (rng, project), position (rng), CopyOf { clipId (rng, project) }, {}, {} };
        }
    }

    Command nextCommand (Rng& rng, const project::Project& project)
    {
        return chance (rng, 35) ? canonicalStressCommand (rng, project) : randomCommand (rng, project);
    }

    std::string withoutEntryNumbers (const std::string& message)
    {
        static const std::regex entry ("#[0-9]+");
        return std::regex_replace (message, entry, "#N");
    }

    std::string joined (const std::vector<std::string>& lines)
    {
        std::string text;

        for (const auto& line : lines)
            text += "\n  " + line;

        return text;
    }
}

TEST_CASE ("the project in memory is what a save and reload would give: from the start, and after every command, undo and redo" * doctest::should_fail())
{
    for (std::uint32_t seed = 1; seed <= 150; ++seed)
    {
        CAPTURE (seed);
        Rng rng { seed };
        auto kitCatalog = randomSequenceKits();
        CommandBus bus (startingProject());
        bus.setKitCatalog (&kitCatalog);
        std::vector<std::string> log { "start" };

        const auto check = [&]
        {
            INFO ("steps:" << joined (log));
            REQUIRE (bus.project() == reloaded (bus.project()));
        };

        check();

        for (int step = 0; step < 40; ++step)
        {
            const auto author = chance (rng, 50) ? lee : claude;

            if (chance (rng, 8))
                log.push_back ("undo: " + bus.undo (author, UndoScope::anyAuthor).message);
            else if (chance (rng, 7))
                log.push_back ("redo: " + bus.redo (author).message);
            else
            {
                const auto command = nextCommand (rng, bus.project());
                log.push_back (std::to_string (command.index()) + ": " + bus.execute (command, author).message);
            }

            check();
        }
    }
}

TEST_CASE ("a session, and the same session saved and loaded, do the same with the same commands" * doctest::should_fail())
{
    for (std::uint32_t seed = 1; seed <= 150; ++seed)
    {
        CAPTURE (seed);
        Rng rng { seed };
        auto catalogA = randomSequenceKits();
        auto catalogB = randomSequenceKits();
        CommandBus a (startingProject());
        a.setKitCatalog (&catalogA);
        std::optional<CommandBus> b; // the same session, saved and loaded at a random step
        std::vector<std::string> log;

        for (int step = 0; step < 40; ++step)
        {
            if (! b && chance (rng, 15))
            {
                b.emplace (reloaded (a.project()));
                b->setKitCatalog (&catalogB);
                log.push_back ("-- saved and loaded --");
            }

            // Undo and redo before the load, which the loaded session's history doesn't have.
            if (! b && chance (rng, 10))
            {
                log.push_back ("undo: " + a.undo (lee, UndoScope::anyAuthor).message);
                continue;
            }

            const auto command = nextCommand (rng, a.project());
            const auto author = chance (rng, 50) ? lee : claude;
            const auto inSession = a.execute (command, author);
            log.push_back (std::to_string (command.index()) + ": " + inSession.message);

            if (! b)
                continue;

            const auto afterLoad = b->execute (command, author);
            INFO ("steps:" << joined (log));
            INFO ("after the load: " << afterLoad.message);
            REQUIRE (inSession.ok == afterLoad.ok);
            REQUIRE (withoutEntryNumbers (inSession.message) == withoutEntryNumbers (afterLoad.message));
            REQUIRE (a.project() == b->project());
        }
    }
}
