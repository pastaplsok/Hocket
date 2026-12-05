// Bug sweep area 3 (2026-12-04): the format and the command bus. Each finding
// as a test, from the throwaway tests that confirmed it; the lockstep fuzz is
// CanonicalModelTests.cpp.

#include "BusTesting.h"
#include "common/TestKits.h"
#include "core/notes/NotesPatch.h"
#include "core/project/Rules.h"

#include <doctest/doctest.h>

#include <algorithm>

using namespace hocket;
using namespace hocket::commands;
using namespace hocket::testing;

namespace
{
    const Author lee { "Lee" };
    const Author claude { "Claude", "session-1" };

    // trk-d, a drums track with the standard map and one clip, clp-d, in clips/d.notes.
    project::Project drumsProject (std::string_view clipText)
    {
        project::Project project;
        project::Track drums { "trk-d", "Drums", project::TrackType::drums, {}, {} };
        drums.drumMap = notes::standardDrumMap();
        project.notesFiles["clips/d.notes"] = parsedNotes (clipText, {}, &drums.drumMap);
        drums.clips.push_back ({ "clp-d", "clips/d.notes", 0 });
        project.tracks.push_back (std::move (drums));
        return project;
    }

    std::string fileText (const CommandBus& bus, const std::string& file)
    {
        return *project::clipFileText (bus.project(), file);
    }

    bool hasText (const std::string& text, std::string_view part)
    {
        return text.find (part) != std::string::npos;
    }

    ChangeDrumMap naming (std::string name, int note)
    {
        return { "trk-d", ChangeDrumMap::Base::current, {}, { { std::move (name), note } } };
    }

    ChangeDrumMap removing (std::string name)
    {
        return { "trk-d", ChangeDrumMap::Base::current, { std::move (name) }, {} };
    }

    std::optional<std::string> fromFiles (const std::map<std::string, std::string>& files, const std::string& path)
    {
        const auto found = files.find (path);
        return found == files.end() ? std::nullopt : std::optional<std::string> (found->second);
    }
}

//==============================================================================
// Finding 1: the session kept flat spellings under drum names, which the files can't hold.

TEST_CASE ("sweep 3, finding 1: a note a drum map comes to name takes the reader's spelling, and undo brings the flat back" * doctest::should_fail())
{
    CommandBus bus (drumsProject ("@length 1bar\n\n1.1 Bb5 1/16 v100\n"));
    const auto start = bus.project();

    REQUIRE (bus.execute (naming ("perc", 82), lee).ok);
    CHECK (bus.project() == reloaded (bus.project()));

    REQUIRE (bus.execute (removing ("perc"), lee).ok);
    CHECK (bus.project() == reloaded (bus.project()));
    CHECK (hasText (fileText (bus, "clips/d.notes"), "A#5")); // SPEC §5.2: written sharp once the map stops naming it

    REQUIRE (bus.undo (lee, UndoScope::anyAuthor).ok);
    CHECK (hasText (fileText (bus, "clips/d.notes"), "perc"));
    REQUIRE (bus.undo (lee, UndoScope::anyAuthor).ok);
    CHECK (bus.project() == start);
    CHECK (hasText (fileText (bus, "clips/d.notes"), "Bb5"));
}

TEST_CASE ("sweep 3, finding 1: a kit's names respell the notes they name, and undo brings the flats back" * doctest::should_fail())
{
    kits::KitCatalog catalog;
    catalog.add (testKit ("kitx", { { "kick", 36 }, { "perc", 82 } }));
    CommandBus bus (drumsProject ("@length 1bar\n\n1.1 Bb5 1/16 v100\n"));
    bus.setKitCatalog (&catalog);
    const auto start = bus.project();

    REQUIRE (bus.execute (SetInstrument { "trk-d", Instrument { "hocket:drum-sampler", "kitx" } }, lee).ok);
    CHECK (hasText (fileText (bus, "clips/d.notes"), "perc"));
    CHECK (bus.project() == reloaded (bus.project()));

    REQUIRE (bus.undo (lee, UndoScope::anyAuthor).ok);
    CHECK (bus.project() == start);
}

TEST_CASE ("sweep 3, finding 1: a clip moved onto a drums track and back, or copied there, writes as a reload would" * doctest::should_fail())
{
    project::Project project;
    project::Track keys { "trk-k", "Keys", project::TrackType::midi, {}, {} };
    project::Track drums { "trk-d", "Drums", project::TrackType::drums, {}, {} };
    drums.drumMap = notes::standardDrumMap();
    project.notesFiles["clips/k.notes"] = parsedNotes ("@length 1bar\n\n1.1 Db2 1/16 v100\n");
    keys.clips.push_back ({ "clp-k", "clips/k.notes", 0 });
    project.tracks.push_back (keys);
    project.tracks.push_back (drums);

    CommandBus bus (project);
    const auto start = bus.project();

    REQUIRE (bus.execute (MoveClip { "clp-k", "1.1", "trk-d" }, lee).ok);
    CHECK (hasText (fileText (bus, "clips/k.notes"), "sidestick"));
    CHECK (bus.project() == reloaded (bus.project()));

    REQUIRE (bus.execute (MoveClip { "clp-k", "1.1", "trk-k" }, lee).ok);
    CHECK (hasText (fileText (bus, "clips/k.notes"), "C#2"));
    CHECK (bus.project() == reloaded (bus.project()));

    REQUIRE (bus.undo (lee, UndoScope::anyAuthor).ok);
    REQUIRE (bus.undo (lee, UndoScope::anyAuthor).ok);
    CHECK (bus.project() == start);
    CHECK (hasText (fileText (bus, "clips/k.notes"), "Db2"));

    // A copy on the drums track is the drums track's.
    REQUIRE (bus.execute (AddClip { "trk-d", "1.1", CopyOf { "clp-k" }, "clp-copy", {} }, lee).ok);
    CHECK (bus.project() == reloaded (bus.project()));
}

//==============================================================================
// Finding 3: a replacement counted differences only the model had.

TEST_CASE ("sweep 3, finding 3: clips stay in start order in memory, so a replacement touches only what it changes" * doctest::should_fail())
{
    project::Project project;
    project::Track a { "trk-a", "A", project::TrackType::midi, {}, {} };
    project.notesFiles["clips/x.notes"] = parsedNotes ("@length 1bar\n\n1.1 C2 1/4 v100\n");
    project.notesFiles["clips/y.notes"] = parsedNotes ("@length 1bar\n\n1.1 E2 1/4 v100\n");
    a.clips.push_back ({ "clp-x", "clips/x.notes", 0 });
    a.clips.push_back ({ "clp-y", "clips/y.notes", 2 * 3840 });
    project.tracks.push_back (a);

    CommandBus bus (project);
    REQUIRE (bus.execute (MoveClip { "clp-x", "5.1", {} }, lee).ok);
    CHECK (bus.project().tracks[0].clips[0].id == "clp-y");
    CHECK (bus.project() == reloaded (bus.project()));

    // project.json saved outside Hocket with only the tempo changed, as --watch takes it in.
    auto onDisk = reloaded (bus.project());
    onDisk.tempo = 130;
    ChangeLog log (bus);
    const auto result = bus.execute (ReplaceProject { onDisk, {} }, lee);
    REQUIRE (result.ok);
    CHECK (result.message == "#2 replaced the project. Changes: the tempo (120 BPM to 130 BPM)");
    CHECK (log.take() == std::vector<std::string> { "TempoChanged" });
}

TEST_CASE ("sweep 3, finding 3: notes and comments are kept as a reload would keep them, so a replacement rewrites only what changed" * doctest::should_fail())
{
    project::Project project;
    project::Track a { "trk-a", "A", project::TrackType::midi, {}, {} };
    project.notesFiles["clips/x.notes"] = parsedNotes ("@length 1bar\n\n1.1 C2 1/4 v100\n");
    a.clips.push_back ({ "clp-x", "clips/x.notes", 0 });
    project.tracks.push_back (a);
    CommandBus bus (project);

    // Lines out of order, a chord written high to low, and comments that merge.
    REQUIRE (bus.execute (WriteClip { "clp-x", "# head\n@length 2bars  # len\n\n2.1 Ab4 1/8 v70\n# above\n1.1 [G3 C3] 1/4 v100\n1.1 E3 1/4 v100  # second\n# tail\n" }, lee).ok);
    CHECK (bus.project() == reloaded (bus.project()));

    auto onDisk = reloaded (bus.project());
    onDisk.tempo = 130;
    const auto result = bus.execute (ReplaceProject { onDisk, {} }, lee);
    REQUIRE (result.ok);
    CHECK_FALSE (hasText (result.message, "rewrote"));
}

TEST_CASE ("sweep 3, finding 3: a project read from its files is what a save and reload would give" * doctest::should_fail())
{
    // Clips listed out of order, notes and comments not in canonical form.
    const std::string json = R"({
  "format": "hocket-project",
  "formatVersion": 0,
  "tempo": 120,
  "timeSignature": "4/4",
  "tracks": [
    {
      "id": "trk-a",
      "name": "A",
      "type": "midi",
      "volume": "0dB",
      "pan": "C",
      "mute": false,
      "solo": false,
      "devices": [],
      "clips": [
        { "id": "clp-late", "file": "clips/late.notes", "start": "5.1" },
        { "id": "clp-early", "file": "clips/early.notes", "start": "1.1" }
      ]
    }
  ]
}
)";

    const std::map<std::string, std::string> files { { "clips/late.notes", "@length 1bar\n1.3 E2 1/4 v90\n1.1 [G2 C2] 1/4 v100  # chord\n" },
                                                     { "clips/early.notes", "1.1 C2 1/4 v100\n" } };
    const auto read = project::parse (json, [&files] (const std::string& path) { return fromFiles (files, path); });
    REQUIRE (read.project);
    CHECK (read.project->tracks[0].clips[0].id == "clp-early");
    CHECK (*read.project == reloaded (*read.project));

    // And the bus starts from one.
    project::Project unsorted = *read.project;
    std::ranges::reverse (unsorted.tracks[0].clips);
    CommandBus bus (unsorted);
    CHECK (bus.project() == *read.project);
}

//==============================================================================
// Finding 2: several commands as one entry whose changes cancel out.

TEST_CASE ("sweep 3, finding 2: commands sent as one whose changes cancel out add no entry, and leave nothing unsaved" * doctest::should_fail())
{
    kits::KitCatalog catalog;
    catalog.add (testKit ("kitx", { { "kick", 36 }, { "perc", 82 } }));
    auto project = drumsProject ("@length 1bar\n\n1.1 kick 1/16 v100\n");
    project.tracks.front().devices.push_back ({ "dev-d-kit", project::DeviceType::drumSampler, "kitx" });

    for (const auto& map : { removing ("perc"), ChangeDrumMap { "trk-d", ChangeDrumMap::Base::standard, {}, {} } })
    {
        const std::vector<Command> cancelling { SetInstrument { "trk-d", Instrument { "hocket:drum-sampler", "kitx" } }, map };

        // With an undo to redo, which it leaves alone.
        {
            CommandBus bus (project);
            bus.setKitCatalog (&catalog);
            REQUIRE (bus.execute (SetTempo { 130, {} }, lee).ok);
            REQUIRE (bus.undo (lee, UndoScope::anyAuthor).ok);
            const auto before = bus.project();
            const auto revisionBefore = bus.revision();

            const auto result = bus.executeAsOne (cancelling, claude);
            INFO (result.message);
            REQUIRE (result.ok);
            CHECK (hasText (result.message, "no history entry"));
            CHECK (bus.project() == before);
            CHECK (bus.revision() == revisionBefore);
            CHECK (bus.history().empty());
            CHECK_FALSE (bus.hasUnsavedChanges());
            CHECK (bus.redo (lee).ok);
        }

        // During another author's open transaction, which it doesn't split.
        {
            CommandBus bus (project);
            bus.setKitCatalog (&catalog);
            REQUIRE (bus.beginTransaction (lee, "lee's work").ok);
            REQUIRE (bus.execute (SetMix { "trk-d", "-3dB", {}, {}, {}, {} }, lee).ok);

            REQUIRE (bus.executeAsOne (cancelling, claude).ok);
            CHECK (bus.openTransaction()->part == 1);
            CHECK (bus.history().empty());
        }
    }
}

//==============================================================================
// Finding 4: the loop region past bar 999 after a time signature change.

TEST_CASE ("sweep 3, finding 4: a time signature change keeps the loop region within the longest song, and says so" * doctest::should_fail())
{
    // Bar 999 of 2/4 ends where 500.3 of 4/4 is.
    SUBCASE ("cut to end at bar 999's end")
    {
        CommandBus bus (project::Project {});
        FakeTransport transport;
        bus.setTransport (&transport);
        REQUIRE (bus.execute (SetLoopRegion { "490.1", "510.1" }, lee).ok);
        transport.take();

        const auto result = bus.execute (SetTimeSignature { "2/4" }, lee);
        INFO (result.message);
        REQUIRE (result.ok);
        CHECK (*bus.transportSettings().loopRegion == TickRange { 489 * 3840, 999 * 1920 });
        CHECK (hasText (result.message, "loop region"));
        CHECK (transport.take() == std::vector<std::string> { "loop changed" });
    }

    SUBCASE ("cleared when it starts past it")
    {
        CommandBus bus (project::Project {});
        FakeTransport transport;
        bus.setTransport (&transport);
        REQUIRE (bus.execute (SetLoopRegion { "999.1", "1000.1" }, lee).ok);

        const auto result = bus.execute (SetTimeSignature { "2/4" }, lee);
        INFO (result.message);
        REQUIRE (result.ok);
        CHECK_FALSE (bus.transportSettings().loopRegion);
        CHECK (hasText (result.message, "loop region"));
    }

    SUBCASE ("an undo that changes the time signature too")
    {
        project::Project project;
        project.meter = { 2, 4 };
        CommandBus bus (project);
        FakeTransport transport;
        bus.setTransport (&transport);
        REQUIRE (bus.execute (SetTimeSignature { "4/4" }, lee).ok);
        REQUIRE (bus.execute (SetLoopRegion { "490.1", "510.1" }, lee).ok);

        const auto result = bus.undo (lee, UndoScope::anyAuthor);
        INFO (result.message);
        REQUIRE (result.ok);
        CHECK (bus.transportSettings().loopRegion->end == 999 * 1920);
        CHECK (hasText (result.message, "loop region"));
    }
}

//==============================================================================
// Finding 5: a clip file named for a Windows device.

TEST_CASE ("sweep 3, finding 5: a clip file can't be named for a Windows device, in the bus or the reader" * doctest::should_fail())
{
    for (const auto* file : { "clips/aux.notes", "clips/con.notes", "clips/nul.notes", "clips/prn.notes", "clips/com1.notes", "clips/lpt9.notes" })
    {
        const std::string name = file;
        CAPTURE (name);
        const auto problem = project::clipFileProblem (name);
        REQUIRE (problem);
        CHECK (hasText (*problem, "device"));
    }

    CHECK_FALSE (project::clipFileProblem ("clips/aux-2.notes"));
    CHECK_FALSE (project::clipFileProblem ("clips/console.notes"));

    project::Project project;
    project.tracks.push_back ({ "trk-a", "A", project::TrackType::midi, {}, {} });
    CommandBus bus (project);
    const auto added = bus.execute (AddClip { "trk-a", "1.1", EmptyClip { 1 }, "clp-a", "clips/aux.notes" }, lee);
    CHECK_FALSE (added.ok);
    CHECK (hasText (added.message, "device"));

    REQUIRE (bus.execute (AddClip { "trk-a", "1.1", EmptyClip { 1 }, "clp-a", {} }, lee).ok);
    REQUIRE (bus.execute (AddClip { "trk-a", "2.1", LinkedTo { "clp-a" }, "clp-b", {} }, lee).ok);
    CHECK_FALSE (bus.execute (MakeClipUnique { "clp-b", "clips/com1.notes" }, lee).ok);

    // A project.json that names one.
    auto files = project::write (bus.project());
    auto json = files.at ("project.json");
    json.replace (json.find ("clips/a.notes"), 13, "clips/con.notes");
    files["clips/con.notes"] = files.at ("clips/a.notes");
    const auto read = project::parse (json, [&files] (const std::string& path) { return fromFiles (files, path); });
    CHECK_FALSE (read.project);
}

//==============================================================================
// Finding 6: a .notes file that isn't UTF-8.

TEST_CASE ("sweep 3, finding 6: a .notes file that isn't valid UTF-8 is refused, saying where and how to fix it" * doctest::should_fail())
{
    // café, as Windows' ANSI code page writes it.
    const auto parsed = notes::parse ("@length 1bar\n# caf\xE9\n\n1.1 C2 1/4 v100\n");
    REQUIRE_FALSE (parsed.clip);
    REQUIRE (parsed.errors.size() == 1);
    CHECK (parsed.errors[0].line == 2);
    CHECK (parsed.errors[0].column == 5);
    CHECK (hasText (parsed.errors[0].message, "UTF-8"));
    CHECK (hasText (parsed.errors[0].message, "save"));

    // A file saved as UTF-16.
    const auto utf16 = notes::parse (std::string ("\xFF\xFE@\0l\0", 6));
    REQUIRE_FALSE (utf16.clip);
    CHECK (hasText (utf16.errors.front().message, "UTF-16"));

    // A note line, through write_clip.
    project::Project project;
    project::Track a { "trk-a", "A", project::TrackType::midi, {}, {} };
    project.notesFiles["clips/a.notes"] = parsedNotes ("@length 1bar\n");
    a.clips.push_back ({ "clp-a", "clips/a.notes", 0 });
    project.tracks.push_back (a);
    CommandBus bus (project);
    const auto written = bus.execute (WriteClip { "clp-a", "@length 1bar\n\n1.1 C2 1/4 v100  # \xC0\xAF\n" }, lee);
    CHECK_FALSE (written.ok);
    CHECK (hasText (written.message, "clips/a.notes:3:"));
}

TEST_CASE ("sweep 3, finding 6: a UTF-8 byte order mark is taken at the start of a file, and refused anywhere else" * doctest::should_fail())
{
    // At the start, as an editor may save it: skipped (SPEC §5.4).
    const auto atStart = notes::parse ("\xEF\xBB\xBF@length 1bar\n\n1.1 C2 1/4 v100\n");
    REQUIRE (atStart.clip);
    CHECK (notes::write (*atStart.clip) == "@length 1bar\n\n1.1      C2    1/4   v100\n");

    // Anywhere else, two files run together say: invisible, and it would stay in the file.
    const auto inside = notes::parse ("@length 1bar\n\n1.1 C2 1/4 v100\n\xEF\xBB\xBF# from another file\n");
    REQUIRE_FALSE (inside.clip);
    CHECK (inside.errors.front().line == 4);
    CHECK (hasText (inside.errors.front().message, "byte order mark"));

    // project.json with one at the start reads.
    const std::map<std::string, std::string> files;
    const auto read = project::parse ("\xEF\xBB\xBF{ \"format\": \"hocket-project\", \"formatVersion\": 0, \"tempo\": 120, \"timeSignature\": \"4/4\", \"tracks\": [] }",
                                      [&files] (const std::string& path) { return fromFiles (files, path); });
    CHECK (read.project);

    // patch_clip's new and old, with one at the start, as a copy from a file may have.
    const auto clip = parsedNotes ("@length 1bar\n\n1.1 C3 1/4 v100\n");
    const notes::PatchEdit edit { "\xEF\xBB\xBF" "1.1 C3 1/4 v100", "\xEF\xBB\xBF" "1.2 D3 1/4 v100" };
    const auto patched = notes::patch (clip, std::span (&edit, 1), {}, nullptr);
    CHECK_MESSAGE (patched.clip, patched.error);
}

//==============================================================================
// Finding 7: patch_clip's full-line comments.

TEST_CASE ("sweep 3, finding 7: a full-line comment in patch_clip's old must be the one above the stored line" * doctest::should_fail())
{
    const auto clip = parsedNotes ("@length 1bar\n\n# keep me\n1.1 C3 1/4 v100\n1.2 D3 1/4 v100\n");

    // Not the stored line's: refused, saying which comment is there.
    {
        const notes::PatchEdit edit { "# something else\n1.1 C3 1/4 v100", std::nullopt };
        const auto patched = notes::patch (clip, std::span (&edit, 1), {}, nullptr);
        CHECK_FALSE (patched.clip);
        CHECK (hasText (patched.error, "keep me"));
    }

    // Above a line that has none: refused.
    {
        const notes::PatchEdit edit { "# keep me\n1.2 D3 1/4 v100", std::nullopt };
        const auto patched = notes::patch (clip, std::span (&edit, 1), {}, nullptr);
        CHECK_FALSE (patched.clip);
    }

    // The stored line's: the note goes, and the comment with its line's last note.
    {
        const notes::PatchEdit edit { "# keep me\n1.1 C3 1/4 v100", std::nullopt };
        const auto patched = notes::patch (clip, std::span (&edit, 1), {}, nullptr);
        REQUIRE_MESSAGE (patched.clip, patched.error);
        CHECK (notes::write (*patched.clip) == "@length 1bar\n\n1.2      D3    1/4   v100\n");
    }

    // After old's last note, it's above no line: refused, saying why.
    {
        const notes::PatchEdit edit { "1.2 D3 1/4 v100\n# what's this for?", std::nullopt };
        const auto patched = notes::patch (clip, std::span (&edit, 1), {}, nullptr);
        CHECK_FALSE (patched.clip);
        CHECK (hasText (patched.error, "what's this for?"));
    }
}

TEST_CASE ("sweep 3, finding 7: a full-line comment in patch_clip's new goes above its line, or at the clip's end after the last")
{
    const auto clip = parsedNotes ("@length 1bar\n\n1.1 C3 1/4 v100\n");
    const notes::PatchEdit edit { std::nullopt, "# the answer\n1.3 G3 1/4 v100\n# the end" };
    const auto patched = notes::patch (clip, std::span (&edit, 1), {}, nullptr);
    REQUIRE_MESSAGE (patched.clip, patched.error);
    CHECK (notes::write (*patched.clip) == "@length 1bar\n\n1.1      C3    1/4   v100\n# the answer\n1.3      G3    1/4   v100\n# the end\n");
}

//==============================================================================
// Smaller findings.

TEST_CASE ("sweep 3: names have no control characters or Unicode line separators" * doctest::should_fail())
{
    for (const auto* name : { "Bass\xC2\x85" "2", "Bass\xC2\x9F", "Bass\xE2\x80\xA8" "2", "Bass\xE2\x80\xA9" "2" })
    {
        const std::string text = name;
        CAPTURE (text);
        CHECK (project::trackNameProblem (text));
    }

    CHECK (hasText (project::trackNameProblem ("Bass\xE2\x80\xA8" "2").value_or (""), "line break"));
    CHECK_FALSE (project::trackNameProblem ("Bass \xE2\x80\x94 low")); // an em dash is fine

    CommandBus bus (project::Project {});
    CHECK_FALSE (bus.beginTransaction (lee, "wrote\xE2\x80\xA8the bridge").ok);
}

TEST_CASE ("sweep 3: a kit that's installed but couldn't be loaded can be assigned, and the result says why it's silent" * doctest::should_fail())
{
    auto broken = testKit ("broken", { { "kick", 36 } });
    broken.loaded.failed = "'kick.wav' (piece 'kick') couldn't be decoded";
    kits::KitCatalog catalog;
    catalog.add (broken);

    CommandBus bus (drumsProject ("@length 1bar\n"));
    bus.setKitCatalog (&catalog);

    const auto set = bus.execute (SetInstrument { "trk-d", Instrument { "hocket:drum-sampler", "broken" } }, lee);
    INFO (set.message);
    REQUIRE (set.ok);
    CHECK (hasText (set.message, "couldn't be loaded"));
    CHECK (hasText (set.message, "couldn't be decoded"));

    const auto added = bus.execute (AddTrack { "drums", "More drums", {}, {}, Instrument { "hocket:drum-sampler", "broken" } }, lee);
    INFO (added.message);
    REQUIRE (added.ok);
    CHECK (hasText (added.message, "couldn't be decoded"));
}
