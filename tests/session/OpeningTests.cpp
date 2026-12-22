// A session's start, up to the live project (session::Instance, openProject,
// LiveProject). What each part of saving and recovery does is the storage
// tests' (RecoveryTests.cpp, InterruptedSaveTests.cpp); these check what the
// session makes of it: what's said and which way, why it stopped, that it can
// be asked again, and that nothing is lost. No engine and no device here.

#include "session/Instance.h"
#include "session/LiveProject.h"
#include "session/SessionTesting.h"

using namespace hocket;
using namespace hocket::session;
using namespace hocket::testing;
using storage::RecoveryChoice;

//==============================================================================
TEST_CASE ("instance: one Hocket at a time, from before anything on disk changes until it exits")
{
    const TemporaryFolder temporary (unicodeName);
    const auto tokenFile = temporary.path / pathFromUtf8 ("Hocket") / pathFromUtf8 ("api.json");
    const auto lock = utf8FromPath (api::instanceLockFile (tokenFile));

    {
        const auto first = Instance::take (tokenFile);
        REQUIRE (first.instance);
        CHECK (first.problem.empty());
        CHECK (first.instance->tokenFile() == tokenFile);

        // Starting: it holds the lock, and hasn't written the token file yet.
        const auto second = Instance::take (tokenFile);
        CHECK_FALSE (second.instance);
        CHECK (second.problem == "another Hocket is starting (it holds " + lock + "); stop it first");

        // Running: the token file names it.
        const api::ApiInfo info { 46253, "token", platform::currentProcessId(), platform::currentProgramName() };
        REQUIRE (api::writeTokenFile (tokenFile, info).empty());
        const auto third = Instance::take (tokenFile);
        CHECK_FALSE (third.instance);
        CHECK (third.problem == "another Hocket is already running (" + info.program + ", process " + std::to_string (info.processId)
                                    + ", API on port 46253); stop it first");
    }

    // A Hocket without the lock, from before there was one, counts too, and refusing lets the lock go.
    CHECK (Instance::take (tokenFile).problem.starts_with ("another Hocket is already running ("));
    CHECK (platform::FileLock::acquire (api::instanceLockFile (tokenFile)));

    // One a crash left doesn't.
    REQUIRE (api::writeTokenFile (tokenFile, { 46253, "token", platform::currentProcessId(), "another-program.exe" }).empty());
    CHECK (Instance::take (tokenFile).instance);

    CHECK (Instance::take (std::nullopt).problem == "can't find the folder for the API's token file (%LOCALAPPDATA% on Windows)");
}

//==============================================================================
TEST_CASE ("opening: a project that loads, with a note for each track whose kit can't play")
{
    SessionFolder saved;
    const auto before = filesIn (saved.folder);
    Said said;
    const auto opening = openProject (saved.folder, RecoveryChoice::none, saved.places, said.say());

    REQUIRE (opening.opened);
    CHECK_FALSE (opening.whyNot);
    CHECK (said.lines == Lines { SessionFolder::silent });
    CHECK (project::write (opening.opened->project) == project::write (loaded (saved.folder)));
    CHECK_FALSE (opening.opened->recovered);
    CHECK_FALSE (opening.opened->startsUnsaved);
    CHECK (filesIn (saved.folder) == before);
}

TEST_CASE ("opening: a recovery copy stops it until there's a choice, and then it's asked again, in the same session")
{
    SessionFolder saved;
    saved.leaveRecoveryCopy (saved.withTempo (99));
    const auto before = filesIn (saved.folder);
    Said said;

    const auto asked = openProject (saved.folder, RecoveryChoice::none, saved.places, said.say());
    CHECK (asked.opened == nullptr);
    CHECK (asked.whyNot == NotOpened::recoveryCopy);
    REQUIRE (said.lines.size() == 1);
    CHECK (said.lines[0].starts_with ("problem: This project has a recovery copy, written "));
    CHECK (contains (said.lines[0], "\nNothing was played. To go on, run --play again with one of these:\n"));
    CHECK (filesIn (saved.folder) == before);
    CHECK (saved.hasRecoveryCopy());

    SUBCASE ("recovered")
    {
        said.lines.clear();
        const auto opening = openProject (saved.folder, RecoveryChoice::recover, saved.places, said.say());
        REQUIRE (opening.opened);
        CHECK (said.lines == Lines { SessionFolder::silent });
        CHECK (opening.opened->project.tempo == loaded (saved.folder).tempo);
        REQUIRE (opening.opened->recovered);
        CHECK (opening.opened->recovered->tempo == 99);
        CHECK (opening.opened->recoveredAs.starts_with ("recovered the unsaved changes in the recovery copy written "));
        CHECK (saved.hasRecoveryCopy()); // until the session has saved it
    }

    SUBCASE ("filed with the kept saves")
    {
        said.lines.clear();
        const auto opening = openProject (saved.folder, RecoveryChoice::discard, saved.places, said.say());
        REQUIRE (opening.opened);
        REQUIRE (said.lines.size() == 2);
        CHECK (said.lines[0].starts_with ("said: Filed the recovery copy written "));
        CHECK (said.lines[1] == SessionFolder::silent);
        CHECK_FALSE (opening.opened->recovered);
        CHECK_FALSE (saved.hasRecoveryCopy());
        REQUIRE (opening.opened->folder.keptSaves().size() == 1);
        CHECK (opening.opened->folder.keptSaves()[0].info.discardedRecovery);
    }
}

TEST_CASE ("opening: a choice about a recovery copy that isn't there")
{
    SessionFolder saved;
    Said said;
    const auto opening = openProject (saved.folder, RecoveryChoice::recover, saved.places, said.say());

    CHECK (opening.opened == nullptr);
    CHECK (opening.whyNot == NotOpened::choiceNotCarried);
    REQUIRE (said.lines.size() == 1);
    CHECK (said.lines[0].starts_with ("problem: --recover: there's no recovery copy of this project"));
}

TEST_CASE ("opening: files that don't load, their problems first, then what there is to go back to")
{
    SessionFolder saved;
    const auto unsaved = saved.withTempo (99);
    writeFile (saved.file ("project.json"), "not a project\n");
    Said said;

    const auto opening = openProject (saved.folder, RecoveryChoice::none, saved.places, said.say());
    CHECK (opening.opened == nullptr);
    CHECK (opening.whyNot == NotOpened::doesNotLoad);
    REQUIRE (said.lines.size() == 2);
    CHECK (said.lines[0].starts_with ("problem: project.json:1:"));
    CHECK (said.lines[1].starts_with ("problem: The project's files don't load (their problems are above), so nothing was played."));

    // With a recovery copy, the session can start as that, unsaved.
    saved.leaveRecoveryCopy (unsaved);
    said.lines.clear();
    const auto recovered = openProject (saved.folder, RecoveryChoice::recover, saved.places, said.say());
    REQUIRE (recovered.opened);
    REQUIRE (said.lines.size() == 3);
    CHECK (said.lines[1].starts_with ("said: The project's files don't load, so the session starts as the recovery copy written "));
    CHECK (recovered.opened->project.tempo == 99);
    CHECK (recovered.opened->startsUnsaved);
    CHECK_FALSE (recovered.opened->recovered); // no entry to undo: there's no loadable project to go back to
}

TEST_CASE ("opening: a save that can't be finished stops it before the files are read; one's leftovers don't")
{
    SessionFolder saved;
    writeFile (saved.file (".hocket/saving.json"), "not a marker\n");
    writeFile (saved.file ("project.json"), "not a project\n");
    const auto before = filesIn (saved.folder);
    Said said;

    const auto stopped = openProject (saved.folder, RecoveryChoice::none, saved.places, said.say());
    CHECK (stopped.opened == nullptr);
    CHECK (stopped.whyNot == NotOpened::unfinishedSave);
    REQUIRE (said.lines.size() == 1);
    CHECK (said.lines[0].starts_with ("problem: A save was interrupted part-way, and can't be finished"));
    CHECK (filesIn (saved.folder) == before);

    SessionFolder other;
    writeFile (other.file ("clips/beat.notes.hocket-saving"), "@length 1bar\n");
    said.lines.clear();
    const auto opening = openProject (other.folder, RecoveryChoice::none, other.places, said.say());
    CHECK (opening.opened);
    REQUIRE (said.lines.size() == 2);
    CHECK (said.lines[0].starts_with ("said: A save was interrupted before it changed anything."));
    CHECK (filesIn (other.folder).at ("unused/clips/beat.notes.hocket-saving") == "@length 1bar\n");
}

TEST_CASE ("opening: nowhere for recovery copies")
{
    SessionFolder saved;
    saved.places.recoveryFolder.reset();
    Said said;
    const auto opening = openProject (saved.folder, RecoveryChoice::none, saved.places, said.say());

    CHECK (opening.whyNot == NotOpened::noRecoveryFolder);
    CHECK (said.lines == Lines { "problem: can't find the folder for recovery copies (%LOCALAPPDATA% on Windows)" });
}

//==============================================================================
TEST_CASE ("live project: with nothing unsaved, it ends with nothing said and no recovery copy")
{
    SessionFolder saved;
    Said said;
    const auto opening = openProject (saved.folder, RecoveryChoice::none, saved.places, said.say());
    REQUIRE (opening.opened);
    said.lines.clear();

    {
        const auto started = LiveProject::start (*opening.opened, lee, said.say());
        REQUIRE (started.project);
        CHECK_FALSE (started.project->bus().hasUnsavedChanges());
        CHECK (started.project->bus().history().empty());
        CHECK (started.project->bus().kits() == &started.project->kits());

        // Saves go to the folder.
        REQUIRE (started.project->bus().execute (SetTempo { 99 }, started.project->person()).ok);
        CHECK (started.project->bus().save ({}, started.project->person()).ok);
    }

    CHECK (said.lines.empty());
    CHECK_FALSE (saved.hasRecoveryCopy());
    CHECK (loaded (saved.folder).tempo == 99);
}

TEST_CASE ("live project: a change made and never saved is in the recovery copy when it ends, and it says where")
{
    SessionFolder saved;
    Said said;
    const auto opening = openProject (saved.folder, RecoveryChoice::none, saved.places, said.say());
    REQUIRE (opening.opened);
    said.lines.clear();

    {
        const auto started = LiveProject::start (*opening.opened, lee, said.say());
        REQUIRE (started.project);
        REQUIRE (started.project->bus().execute (SetTempo { 99 }, lee).ok);
    }

    REQUIRE (said.lines.size() == 1);
    CHECK (said.lines[0].starts_with ("said: Unsaved changes are kept in a recovery copy, '"));
    const auto copy = storage::RecoveryCopy (*saved.places.recoveryFolder, saved.folder).find();
    REQUIRE (copy);
    CHECK (loaded (copy->folder).tempo == 99);
}

TEST_CASE ("live project: recovered changes come in as the person's one entry, unsaved, which undo takes back")
{
    SessionFolder saved;
    const auto tempo = loaded (saved.folder).tempo;
    saved.leaveRecoveryCopy (saved.withTempo (99));
    Said said;
    const auto opening = openProject (saved.folder, RecoveryChoice::recover, saved.places, said.say());
    REQUIRE (opening.opened);
    said.lines.clear();

    {
        const auto started = LiveProject::start (*opening.opened, lee, said.say());
        REQUIRE (started.project);
        auto& bus = started.project->bus();
        CHECK (bus.project().tempo == 99);
        CHECK (bus.hasUnsavedChanges());
        REQUIRE (bus.history().size() == 1);
        CHECK (bus.history()[0].author == lee);
        CHECK (bus.history()[0].description.starts_with ("recovered the unsaved changes in the recovery copy written "));
        REQUIRE (said.lines.size() == 1);
        CHECK (said.lines[0].starts_with ("said: Recovered: #1 recovered the unsaved changes"));

        REQUIRE (bus.undo (lee, UndoScope::anyAuthor).ok);
        CHECK (bus.project().tempo == tempo);
    }

    // Undone and never saved: filed with the kept saves as it ends, so it isn't lost.
    REQUIRE (said.lines.size() == 2);
    CHECK (contains (said.lines[1], "is filed as save #1, a discarded recovery copy"));
    CHECK_FALSE (saved.hasRecoveryCopy());
}

TEST_CASE ("live project: recovered changes that can't come in start nothing, say nothing, and leave the recovery copy")
{
    SessionFolder saved;
    saved.leaveRecoveryCopy (saved.withTempo (99));
    Said said;
    const auto opening = openProject (saved.folder, RecoveryChoice::recover, saved.places, said.say());
    REQUIRE (opening.opened);
    said.lines.clear();
    opening.opened->recovered->tempo = -1; // breaks the project's rules, as no copy that read can

    const auto started = LiveProject::start (*opening.opened, lee, said.say());
    CHECK (started.project == nullptr);
    CHECK (started.problem.starts_with ("--recover: "));
    CHECK (said.lines.empty());
    CHECK (saved.hasRecoveryCopy());
}

TEST_CASE ("live project: started as the recovery copy of files that don't load, it's unsaved with no history")
{
    SessionFolder saved;
    saved.leaveRecoveryCopy (saved.withTempo (99));
    writeFile (saved.file ("project.json"), "not a project\n");
    Said said;
    const auto opening = openProject (saved.folder, RecoveryChoice::recover, saved.places, said.say());
    REQUIRE (opening.opened);

    const auto started = LiveProject::start (*opening.opened, lee, said.say());
    REQUIRE (started.project);
    CHECK (started.project->bus().hasUnsavedChanges());
    CHECK (started.project->bus().history().empty());

    // The first save keeps the files on disk as they were, then writes this version.
    REQUIRE (started.project->bus().save ({}, lee).ok);
    CHECK (loaded (saved.folder).tempo == 99);
    CHECK (contains (filesIn (saved.folder).at ("project.json"), "\"tempo\": 99"));
    CHECK (opening.opened->folder.keptSaves().size() == 1);
}
