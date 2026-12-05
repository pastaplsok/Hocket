// Bug sweep area 3 (2026-12-04): the format and the command bus. Each finding
// as a test, from the throwaway tests that confirmed it; the lockstep fuzz is
// CanonicalModelTests.cpp. Then PR #3's review's findings, and its throwaway
// tests that answered the questions it was asked.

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

TEST_CASE ("sweep 3, finding 1: a note a drum map comes to name takes the reader's spelling, and undo brings the flat back")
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

TEST_CASE ("sweep 3, finding 1: a kit's names respell the notes they name, and undo brings the flats back")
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

TEST_CASE ("sweep 3, finding 1: a clip moved onto a drums track and back, or copied there, writes as a reload would")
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

TEST_CASE ("sweep 3, finding 3: clips stay in start order in memory, so a replacement touches only what it changes")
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

TEST_CASE ("sweep 3, finding 3: notes and comments are kept as a reload would keep them, so a replacement rewrites only what changed")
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

TEST_CASE ("sweep 3, finding 3: a project read from its files is what a save and reload would give")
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

TEST_CASE ("sweep 3, finding 2: commands sent as one whose changes cancel out add no entry, and leave nothing unsaved")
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

TEST_CASE ("sweep 3, finding 4: a time signature change keeps the loop region within the longest song, and says so")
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

TEST_CASE ("sweep 3, finding 5: a clip file can't be named for a Windows device, in the bus or the reader")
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

TEST_CASE ("sweep 3, finding 6: a .notes file that isn't valid UTF-8 is refused, saying where and how to fix it")
{
    // café, as Windows' ANSI code page writes it.
    const auto parsed = notes::parse ("@length 1bar\n# caf\xE9\n\n1.1 C2 1/4 v100\n");
    REQUIRE_FALSE (parsed.clip);
    REQUIRE (parsed.errors.size() == 1);
    CHECK (parsed.errors[0].line == 2);
    CHECK (parsed.errors[0].column == 6);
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

TEST_CASE ("sweep 3, finding 6: a UTF-8 byte order mark is taken at the start of a file, and refused anywhere else")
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

TEST_CASE ("sweep 3, finding 7: a full-line comment in patch_clip's old must be the one above the stored line")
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

TEST_CASE ("sweep 3: names have no control characters or Unicode line separators")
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

TEST_CASE ("sweep 3: a kit that's installed but couldn't be loaded can be assigned, and the result says why it's silent")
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

//==============================================================================
// PR #3's review (2026-12-04): its findings, each failing until its fix, and
// the throwaway tests that answered its three questions, kept.

namespace
{
    // trk-k, a midi track with clp-k at 1.1, and trk-d, a drums track with
    // only a kick named, with clp-d at 1.1.
    project::Project keysAndDrums (std::string_view keysText, std::string_view drumsText)
    {
        project::Project project;
        project::Track keys { "trk-k", "Keys", project::TrackType::midi, {}, {} };
        project::Track drums { "trk-d", "Drums", project::TrackType::drums, {}, {} };
        drums.drumMap.add ("kick", 36);
        project.notesFiles["clips/k.notes"] = parsedNotes (keysText);
        project.notesFiles["clips/d.notes"] = parsedNotes (drumsText, {}, &drums.drumMap);
        keys.clips.push_back ({ "clp-k", "clips/k.notes", 0 });
        drums.clips.push_back ({ "clp-d", "clips/d.notes", 0 });
        project.tracks.push_back (std::move (keys));
        project.tracks.push_back (std::move (drums));
        return project;
    }

    std::size_t countOf (const std::string& text, std::string_view part)
    {
        std::size_t count = 0;

        for (auto at = text.find (part); at != std::string::npos; at = text.find (part, at + part.size()))
            ++count;

        return count;
    }

    // set_track's kit and a drum map that takes the kit's new name away again.
    std::vector<Command> kitAndBack()
    {
        return { SetInstrument { "trk-d", Instrument { "hocket:drum-sampler", "kitx" } }, removing ("perc") };
    }

    kits::KitCatalog kitxCatalog()
    {
        kits::KitCatalog catalog;
        catalog.add (testKit ("kitx", { { "kick", 36 }, { "perc", 82 } }));
        return catalog;
    }

    // drumsProject, with the drum sampler playing kitx.
    project::Project drumsWithKitx (std::string_view clipText)
    {
        auto project = drumsProject (clipText);
        project.tracks.front().devices.push_back ({ "dev-d-kit", project::DeviceType::drumSampler, "kitx" });
        return project;
    }

    struct Patched
    {
        std::string error;   // empty when it worked
        std::string text;    // the clip as written after it, or before it on an error
        std::string summary; // what each edit did
    };

    Patched patchText (std::string_view stored, std::vector<notes::PatchEdit> edits)
    {
        const auto clip = notes::canonical (parsedNotes (stored));
        const auto result = notes::patch (clip, edits, {}, nullptr);

        if (! result.clip)
            return { result.error, notes::write (clip), {} };

        return { {}, notes::write (notes::canonical (*result.clip)), result.summary };
    }

    notes::PatchEdit oldOnly (std::string old)
    {
        return { std::move (old), std::nullopt };
    }

    notes::PatchEdit oldAndNew (std::string old, std::string fresh)
    {
        return { std::move (old), std::move (fresh) };
    }
}

//==============================================================================
// Review 1: a transaction whose changes cancel out added an entry that changed nothing.

TEST_CASE ("review 1: a transaction whose changes cancel out adds no entry when it's committed, and leaves nothing unsaved")
{
    CommandBus bus (drumsProject ("@length 1bar\n\n1.1 kick 1/16 v100\n"));
    REQUIRE (bus.beginTransaction (claude, "tried a quieter drum track").ok);
    REQUIRE (bus.execute (SetMix { "trk-d", "-6dB", {}, {}, {}, {} }, claude).ok);
    REQUIRE (bus.execute (SetMix { "trk-d", "0dB", {}, {}, {}, {} }, claude).ok);

    const auto committed = bus.commitTransaction (claude);
    INFO (committed.message);
    REQUIRE (committed.ok);
    CHECK (hasText (committed.message, "nothing changed"));
    CHECK (bus.history().empty());
    CHECK_FALSE (bus.hasUnsavedChanges());
    CHECK_FALSE (bus.openTransaction());

    // After a save while it held changes, the project on disk is the changed
    // one, so ending where it started is unsaved.
    FakeStorage storage;
    bus.setStorage (&storage);
    REQUIRE (bus.beginTransaction (claude, "tried it again").ok);
    REQUIRE (bus.execute (SetMix { "trk-d", "-6dB", {}, {}, {}, {} }, claude).ok);
    REQUIRE (bus.save ({}, lee).ok);
    REQUIRE (bus.execute (SetMix { "trk-d", "0dB", {}, {}, {}, {} }, claude).ok);
    REQUIRE (bus.commitTransaction (claude).ok);
    CHECK (bus.history().empty());
    CHECK (bus.hasUnsavedChanges());
}

TEST_CASE ("review 1: a transaction part whose changes cancel out adds no entry when another author's command splits it")
{
    CommandBus bus (drumsProject ("@length 1bar\n\n1.1 kick 1/16 v100\n"));
    REQUIRE (bus.beginTransaction (claude, "tried a quieter drum track").ok);
    REQUIRE (bus.execute (SetMix { "trk-d", "-6dB", {}, {}, {}, {} }, claude).ok);
    REQUIRE (bus.execute (SetMix { "trk-d", "0dB", {}, {}, {}, {} }, claude).ok);
    REQUIRE (bus.execute (SetTempo { 130, {} }, lee).ok);

    CHECK (bus.history() == std::vector<HistoryEntry> { { 1, lee, "set the tempo to 130" } });
    REQUIRE (bus.openTransaction());
    CHECK (bus.openTransaction()->part == 1);

    // It carries on as if nothing had split it.
    REQUIRE (bus.execute (SetMix { "trk-d", "-3dB", {}, {}, {}, {} }, claude).ok);
    const auto committed = bus.commitTransaction (claude);
    CHECK (committed.message == "#2 tried a quieter drum track");

    // An undo by another author closes the part the same way.
    REQUIRE (bus.beginTransaction (claude, "tried a louder one").ok);
    REQUIRE (bus.execute (SetMix { "trk-d", "+3dB", {}, {}, {}, {} }, claude).ok);
    REQUIRE (bus.execute (SetMix { "trk-d", "-3dB", {}, {}, {}, {} }, claude).ok);
    const auto undone = bus.undo (lee, UndoScope::anyAuthor);
    INFO (undone.message);
    CHECK (hasText (undone.message, "#2"));
    CHECK (bus.history().size() == 1);
}

TEST_CASE ("review 1: an interrupted transaction whose changes cancel out adds no entry")
{
    CommandBus bus (drumsProject ("@length 1bar\n\n1.1 kick 1/16 v100\n"));
    REQUIRE (bus.beginTransaction (claude, "tried a quieter drum track").ok);
    REQUIRE (bus.execute (SetMix { "trk-d", "-6dB", {}, {}, {}, {} }, claude).ok);
    REQUIRE (bus.execute (SetMix { "trk-d", "0dB", {}, {}, {}, {} }, claude).ok);

    const auto interrupted = bus.interruptTransaction (claude);
    INFO (interrupted.message);
    REQUIRE (interrupted.ok);
    CHECK (hasText (interrupted.message, "nothing changed"));
    CHECK (bus.history().empty());
    CHECK_FALSE (bus.hasUnsavedChanges());
}

//==============================================================================
// Review 2: a respelling the result didn't name, and remarks said twice.

TEST_CASE ("review 2: a drum map or a kit coming to name notes names what it respells, and in which clip")
{
    const auto drums = "@length 1bar\n\n1.1 kick 1/16 v100\n1.2 Bb5 1/16 v100\n1.3 Db2 1/16 v90\n";

    SUBCASE ("a name set")
    {
        CommandBus bus (keysAndDrums ("@length 1bar\n", drums));
        const auto named = bus.execute (ChangeDrumMap { "trk-d", ChangeDrumMap::Base::current, {}, { { "perc", 82 } } }, lee);
        INFO (named.message);
        REQUIRE (named.ok);
        CHECK (hasText (named.message, "clp-d"));
        CHECK (hasText (named.message, "1.2 Bb5"));
        CHECK (hasText (named.message, "A#5"));
        CHECK_FALSE (hasText (named.message, "Db2")); // not named, so not respelt
    }

    SUBCASE ("a kit's names")
    {
        kits::KitCatalog catalog;
        catalog.add (testKit ("kity", { { "kick", 36 }, { "rim", 37 }, { "perc", 82 } }));
        CommandBus bus (keysAndDrums ("@length 1bar\n", drums));
        bus.setKitCatalog (&catalog);
        const auto set = bus.execute (SetInstrument { "trk-d", Instrument { "hocket:drum-sampler", "kity" } }, lee);
        INFO (set.message);
        REQUIRE (set.ok);
        CHECK (hasText (set.message, "1.2 Bb5"));
        CHECK (hasText (set.message, "A#5"));
        CHECK (hasText (set.message, "1.3 Db2"));
        CHECK (hasText (set.message, "C#2"));
    }
}

TEST_CASE ("review 2: a clip moved or copied onto a drums track names what its map respells")
{
    auto project = keysAndDrums ("@length 1bar\n\n1.1 Db2 1/16 v100\n1.2 Bb5 1/16 v100\n", "@length 1bar\n");
    project.tracks[1].drumMap = notes::standardDrumMap(); // names 37, sidestick, but not 82

    SUBCASE ("moved")
    {
        CommandBus bus (project);
        const auto moved = bus.execute (MoveClip { "clp-k", "2.1", "trk-d" }, lee);
        INFO (moved.message);
        REQUIRE (moved.ok);
        CHECK (hasText (moved.message, "clp-k"));
        CHECK (hasText (moved.message, "1.1 Db2"));
        CHECK (hasText (moved.message, "C#2"));
        CHECK_FALSE (hasText (moved.message, "Bb5"));
    }

    SUBCASE ("copied")
    {
        CommandBus bus (project);
        const auto copied = bus.execute (AddClip { "trk-d", "2.1", CopyOf { "clp-k" }, "clp-copy", {} }, lee);
        INFO (copied.message);
        REQUIRE (copied.ok);
        CHECK (hasText (copied.message, "1.1 Db2"));
        CHECK (hasText (copied.message, "C#2"));
    }
}

TEST_CASE ("review 2: commands as one say a remark once, and name a respelling that's their only change")
{
    auto catalog = kitxCatalog();
    CommandBus bus (drumsWithKitx ("@length 1bar\n\n1.1 kick 1/16 v100\n1.2 Bb5 1/16 v100\n"));
    bus.setKitCatalog (&catalog);

    const auto result = bus.executeAsOne (kitAndBack(), lee);
    INFO (result.message);
    REQUIRE (result.ok);
    CHECK (bus.history().size() == 1); // the flat is spelt sharp now (SPEC §5.2), so something changed
    CHECK (hasText (result.message, "1.2 Bb5"));
    CHECK (hasText (result.message, "A#5"));
    CHECK (countOf (result.message, "written with the new names now") <= 1);
}

//==============================================================================
// Review 3: patch_clip took comments away without saying so.

TEST_CASE ("review 3: patch_clip's result names each comment an edit takes away")
{
    const auto stored = "@length 1bar\n\n# keep me\n1.1 C3 1/4 v100\n1.2 D3 1/4 v100  # trailing\n# tail\n";

    // Old without the comment, and with it: either way it goes with the line's last note.
    for (const auto* old : { "1.1 C3 1/4 v100", "# keep me\n1.1 C3 1/4 v100" })
    {
        CAPTURE (std::string (old));
        const auto result = patchText (stored, { oldOnly (old) });
        REQUIRE (result.error.empty());
        CHECK (result.text == "@length 1bar\n\n1.2      D3    1/4   v100  # trailing\n# tail\n");
        CHECK (hasText (result.summary, "'# keep me'"));
    }

    const auto trailing = patchText (stored, { oldOnly ("1.2 D3 1/4 v100") });
    REQUIRE (trailing.error.empty());
    CHECK (hasText (trailing.summary, "'# trailing'"));
    CHECK_FALSE (hasText (trailing.summary, "tail")); // the clip's last comment isn't a line's

    // A line that keeps a note keeps its comment, and nothing's named.
    const auto chord = patchText ("@length 1bar\n\n# intro\n1.1 [C3 E3] 1/4 v100\n", { oldOnly ("1.1 C3 1/4 v100") });
    REQUIRE (chord.error.empty());
    CHECK_FALSE (hasText (chord.summary, "intro"));
}

TEST_CASE ("review 3: a line's comments go to a note the same edit adds at its position, unless old gave them, when new decides")
{
    const auto stored = "@length 1bar\n\n# keep me\n1.1 C3 1/4 v100  # root\n1.2 D3 1/4 v100\n";

    SUBCASE ("old without them: they stay, on the new line, and the result says so")
    {
        const auto result = patchText (stored, { oldAndNew ("1.1 C3 1/4 v100", "1.1 C#3 1/4 v100") });
        REQUIRE (result.error.empty());
        CHECK (result.text == "@length 1bar\n\n# keep me\n1.1      C#3   1/4   v100  # root\n1.2      D3    1/4   v100\n");
        CHECK (hasText (result.summary, "'# keep me'"));
        CHECK (hasText (result.summary, "'# root'"));
    }

    SUBCASE ("at the same position with another length, among new's own comments: new's trailing one replaces the line's")
    {
        const auto result = patchText (stored, { oldAndNew ("1.1 C3 1/4 v100", "# new\n1.1 E3 1/8 v90  # third") });
        REQUIRE (result.error.empty());
        CHECK (result.text == "@length 1bar\n\n# keep me\n# new\n1.1      E3    1/8   v90  # third\n1.2      D3    1/4   v100\n");
        CHECK (hasText (result.summary, "keeping the comment '# keep me' above 1.1 C3"));
        CHECK (hasText (result.summary, "replacing the comment '# root' at the end of 1.1 C3"));

        // The same text again replaces nothing, so isn't named.
        const auto same = patchText (stored, { oldAndNew ("1.1 C3 1/4 v100", "1.1 C#3 1/4 v100  #root") });
        REQUIRE (same.error.empty());
        CHECK (same.text == "@length 1bar\n\n# keep me\n1.1      C#3   1/4   v100  #root\n1.2      D3    1/4   v100\n");
        CHECK_FALSE (hasText (same.summary, "root"));
    }

    SUBCASE ("old gave the full-line one: new decides it, and the trailing one, not given, stays")
    {
        const auto result = patchText (stored, { oldAndNew ("# keep me\n1.1 C3 1/4 v100", "1.1 C#3 1/4 v100") });
        REQUIRE (result.error.empty());
        CHECK (result.text == "@length 1bar\n\n1.1      C#3   1/4   v100  # root\n1.2      D3    1/4   v100\n");
        CHECK (hasText (result.summary, "'# keep me'"));

        const auto replaced = patchText (stored, { oldAndNew ("# keep me\n1.1 C3 1/4 v100  # root", "# changed\n1.1 C#3 1/4 v100") });
        REQUIRE (replaced.error.empty());
        CHECK (replaced.text == "@length 1bar\n\n# changed\n1.1      C#3   1/4   v100\n1.2      D3    1/4   v100\n");
    }

    SUBCASE ("new adds nothing there: they go, and the result says so")
    {
        const auto result = patchText (stored, { oldAndNew ("1.1 C3 1/4 v100", "1.3 C#3 1/4 v100") });
        REQUIRE (result.error.empty());
        CHECK (result.text == "@length 1bar\n\n1.2      D3    1/4   v100\n1.3      C#3   1/4   v100\n");
        CHECK (hasText (result.summary, "'# keep me'"));
    }

    SUBCASE ("a later edit's note at the position doesn't take them")
    {
        const auto result = patchText (stored, { oldOnly ("1.1 C3 1/4 v100"), notes::PatchEdit { std::nullopt, "1.1 C#3 1/4 v100" } });
        REQUIRE (result.error.empty());
        CHECK (result.text == "@length 1bar\n\n1.1      C#3   1/4   v100\n1.2      D3    1/4   v100\n");
    }
}

//==============================================================================
// Review 4: comments in old compared one way at a line's end, another above it.

TEST_CASE ("review 4: a comment in old is compared the same way wherever it sits")
{
    const auto stored = "@length 1bar\n\n# keep me\n1.1 C3 1/4 v100  # root\n1.2 D3 1/4 v100\n";

    // Spaces at its ends don't matter, above a line or at its end.
    for (const auto* old : { "#keep me\n1.1 C3 1/4 v100", "#   keep me  \n1.1 C3 1/4 v100", "1.1 C3 1/4 v100  #root", "1.1 C3 1/4 v100  #  root  " })
    {
        CAPTURE (std::string (old));
        CHECK (patchText (stored, { oldOnly (old) }).error.empty());
    }

    // Other text doesn't match, wherever it is.
    CHECK_FALSE (patchText (stored, { oldOnly ("# keep\n1.1 C3 1/4 v100") }).error.empty());
    CHECK_FALSE (patchText (stored, { oldOnly ("1.1 C3 1/4 v100  # roo") }).error.empty());

    // An empty comment is no comment, at a line's end as above it.
    CHECK (patchText (stored, { oldOnly ("#\n1.2 D3 1/4 v100") }).error.empty());
    CHECK (patchText (stored, { oldOnly ("1.2 D3 1/4 v100  #") }).error.empty());
}

//==============================================================================
// Review 5: a mismatch error showed the line as the edit had left it.

TEST_CASE ("review 5: a mismatch error shows the stored line as it was before the edit")
{
    // Two lines the writer merges, each with a comment: the stored line has both above it.
    const auto stored = "@length 1bar\n\n# a\n1.1 C3 1/4 v100\n# b\n1.1 E3 1/4 v100\n";

    const auto comment = patchText (stored, { oldOnly ("1.1 C3 1/4 v100\n# b\n1.1 E3 1/4 v100") });
    INFO (comment.error);
    CHECK (hasText (comment.error, "Its line is:\n# a\n# b\n1.1      [C3 E3]  1/4   v100"));

    const auto length = patchText (stored, { oldOnly ("1.1 C3 1/4 v100\n1.1 E3 1/8 v100") });
    INFO (length.error);
    CHECK (hasText (length.error, "Its line is:\n# a\n# b\n1.1      [C3 E3]  1/4   v100"));
}

//==============================================================================
// Review 6: the loop region's "was" in bars it was never set in.

TEST_CASE ("review 6: a loop region cut by a time signature is said as it was set, naming that signature")
{
    SUBCASE ("cut")
    {
        CommandBus bus (project::Project {});
        FakeTransport transport;
        bus.setTransport (&transport);
        REQUIRE (bus.execute (SetLoopRegion { "490.1", "510.1" }, lee).ok);
        const auto result = bus.execute (SetTimeSignature { "2/4" }, lee);
        INFO (result.message);
        CHECK (hasText (result.message, "979.1 to 1000.1 in 2/4"));
        CHECK (hasText (result.message, "was 490.1 to 510.1 in 4/4"));
    }

    SUBCASE ("cleared")
    {
        CommandBus bus (project::Project {});
        FakeTransport transport;
        bus.setTransport (&transport);
        REQUIRE (bus.execute (SetLoopRegion { "999.1", "1000.1" }, lee).ok);
        const auto result = bus.execute (SetTimeSignature { "2/4" }, lee);
        INFO (result.message);
        CHECK (hasText (result.message, "999.1 to 1000.1 in 4/4"));
    }

    SUBCASE ("set in 6/8, cut by an undo to 3/8")
    {
        project::Project project;
        project.meter = { 3, 8 };
        CommandBus bus (project);
        FakeTransport transport;
        bus.setTransport (&transport);
        REQUIRE (bus.execute (SetTimeSignature { "6/8" }, lee).ok);
        REQUIRE (bus.execute (SetLoopRegion { "490.1", "510.1" }, lee).ok);
        const auto result = bus.undo (lee, UndoScope::anyAuthor);
        INFO (result.message);
        CHECK (hasText (result.message, "was 490.1 to 510.1 in 6/8"));
    }
}

//==============================================================================
// The review's three questions, as its throwaway tests answered them.

TEST_CASE ("review, question 1: a file linked into a midi and a drums track keeps flats the map doesn't name, alike on both")
{
    for (const bool drumsFirst : { false, true })
    {
        CAPTURE (drumsFirst);
        auto project = keysAndDrums ("@length 1bar\n\n1.1 Db2 1/4 v100\n1.2 Bb5 1/8 v90\n1.3 C#3 1/8 v90\n", "@length 1bar\n");
        project.tracks[1].clips = { { "clp-d", "clips/k.notes", 4 * 3840 } };
        project.notesFiles.erase ("clips/d.notes");

        if (drumsFirst)
            std::ranges::reverse (project.tracks);

        CommandBus bus (project);
        CHECK (bus.project() == reloaded (bus.project()));
        const auto text = fileText (bus, "clips/k.notes");
        CHECK (hasText (text, "Db2"));
        CHECK (hasText (text, "Bb5"));
        CHECK (hasText (text, "C#3"));

        // Read through either clip, alike.
        const auto& p = bus.project();
        CHECK (notes::write (p.notesFiles.at ("clips/k.notes"), p.meter, project::drumMapOf (*project::findTrack (p, "trk-d"))) == text);

        // The drums track can't come to name the flat while the midi track shares the file.
        const auto before = bus.project();
        CHECK_FALSE (bus.execute (ChangeDrumMap { "trk-d", ChangeDrumMap::Base::current, {}, { { "rim", 37 } } }, lee).ok);
        CHECK (bus.project() == before);

        // Once the midi clip is gone it can, which respells it; undo brings the flat back.
        REQUIRE (bus.execute (RemoveClip { "clp-k" }, lee).ok);
        REQUIRE (bus.execute (ChangeDrumMap { "trk-d", ChangeDrumMap::Base::current, {}, { { "rim", 37 } } }, lee).ok);
        CHECK (bus.project() == reloaded (bus.project()));
        CHECK_FALSE (bus.execute (AddClip { "trk-k", "1.1", LinkedTo { "clp-d" }, {}, {} }, lee).ok);
        REQUIRE (bus.undo (lee, UndoScope::anyAuthor).ok);
        REQUIRE (bus.undo (lee, UndoScope::anyAuthor).ok);
        CHECK (bus.project() == before);
    }
}

TEST_CASE ("review, question 2: full-line comments in patch_clip's old, above a merged line, a chord's note, or between notes")
{
    // Two lines merged into one chord keep both comments above it.
    const auto merged = "@length 1bar\n\n# a\n1.1 C3 1/4 v100\n# b\n1.1 E3 1/4 v100\n1.2 G3 1/4 v100\n";
    CHECK (patchText (merged, { oldOnly ("# a\n# b\n1.1 C3 1/4 v100") }).text == "@length 1bar\n\n# a\n# b\n1.1      E3    1/4   v100\n1.2      G3    1/4   v100\n");
    CHECK (patchText (merged, { oldOnly ("# a\n# b\n1.1 E3 1/4 v100") }).error.empty());
    CHECK (patchText (merged, { oldOnly ("# a\n# b\n1.1 [C3 E3] 1/4 v100") }).text == "@length 1bar\n\n1.2      G3    1/4   v100\n");
    CHECK_FALSE (patchText (merged, { oldOnly ("# b\n1.1 E3 1/4 v100") }).error.empty());
    CHECK_FALSE (patchText (merged, { oldOnly ("# a\n1.1 C3 1/4 v100") }).error.empty());
    CHECK (patchText (merged, { oldAndNew ("# a\n# b\n1.1 [C3 E3] 1/4 v100", "# a\n# b\n1.1 [C3 E3] 1/4 v90") }).text
           == "@length 1bar\n\n# a\n# b\n1.1      [C3 E3]  1/4   v90\n1.2      G3    1/4   v100\n");

    // A comment above a chord matches any of its notes, in either order of old's lines.
    const auto chord = "@length 1bar\n\n# intro\n1.1 [C3 E3 G3] 1/4 v100\n1.2 A3 1/4 v100\n";
    CHECK (patchText (chord, { oldOnly ("# intro\n1.1 E3 1/4 v100") }).text == "@length 1bar\n\n# intro\n1.1      [C3 G3]  1/4   v100\n1.2      A3    1/4   v100\n");
    CHECK (patchText (chord, { oldOnly ("1.1 C3 1/4 v100\n# intro\n1.1 E3 1/4 v100") }).error.empty());
    CHECK (patchText (chord, { oldOnly ("1.1 E3 1/4 v100\n# intro\n1.1 C3 1/4 v100") }).error.empty());
    CHECK_FALSE (patchText (chord, { oldOnly ("# wrong\n1.1 E3 1/4 v100") }).error.empty());
    CHECK_FALSE (patchText (chord, { oldOnly ("# intro\n1.2 A3 1/4 v100") }).error.empty());

    // Between two notes both in old: it must be above the second's stored line.
    const auto between = "@length 1bar\n\n1.1 C3 1/4 v100\n# keep me\n1.2 D3 1/4 v100\n1.3 E3 1/4 v100\n";
    CHECK (patchText (between, { oldOnly ("1.1 C3 1/4 v100\n# keep me\n1.2 D3 1/4 v100") }).text == "@length 1bar\n\n1.3      E3    1/4   v100\n");
    CHECK_FALSE (patchText (between, { oldOnly ("1.1 C3 1/4 v100\n# wrong\n1.2 D3 1/4 v100") }).error.empty());
    CHECK_FALSE (patchText (between, { oldOnly ("1.2 D3 1/4 v100\n# keep me\n1.1 C3 1/4 v100") }).error.empty());
    CHECK_FALSE (patchText (between, { oldOnly ("# keep me\n1.1 C3 1/4 v100\n1.2 D3 1/4 v100") }).error.empty());
    CHECK (patchText (between, { oldOnly ("1.1 C3 1/4 v100"), oldOnly ("# keep me\n1.2 D3 1/4 v100") }).error.empty());

    // After old's last note, even the clip's own last comment: refused.
    const auto tail = "@length 1bar\n\n1.1 C3 1/4 v100\n# tail\n";
    CHECK_FALSE (patchText (tail, { oldOnly ("1.1 C3 1/4 v100\n# tail") }).error.empty());
}

TEST_CASE ("review, question 3: commands as one that cancel out, in transactions and around gestures")
{
    auto catalog = kitxCatalog();
    const auto project = drumsWithKitx ("@length 1bar\n\n1.1 kick 1/16 v100\n");

    SUBCASE ("in the caller's own transaction: it's left as it was")
    {
        CommandBus bus (project);
        bus.setKitCatalog (&catalog);
        const auto start = bus.project();
        REQUIRE (bus.beginTransaction (lee, "lee's work").ok);
        REQUIRE (bus.execute (SetMix { "trk-d", "-3dB", {}, {}, {}, {} }, lee).ok);
        const auto revision = bus.revision();
        const auto inside = bus.project();

        REQUIRE (bus.executeAsOne (kitAndBack(), lee).ok);
        CHECK (bus.project() == inside);
        CHECK (bus.revision() == revision);
        CHECK (bus.openTransaction()->part == 1);
        CHECK (bus.commitTransaction (lee).message == "#1 lee's work");
        REQUIRE (bus.undo (lee, UndoScope::anyAuthor).ok);
        CHECK (bus.project() == start);
    }

    SUBCASE ("in the caller's own transaction before it has changes")
    {
        CommandBus bus (project);
        bus.setKitCatalog (&catalog);
        REQUIRE (bus.beginTransaction (lee, "lee's work").ok);
        REQUIRE (bus.executeAsOne (kitAndBack(), lee).ok);
        CHECK_FALSE (bus.openTransaction()->hasEdits);
        REQUIRE (bus.commitTransaction (lee).ok);
        CHECK (bus.history().empty());
        CHECK_FALSE (bus.hasUnsavedChanges());
    }

    SUBCASE ("another author's transaction isn't split, and carries on")
    {
        CommandBus bus (project);
        bus.setKitCatalog (&catalog);
        REQUIRE (bus.beginTransaction (lee, "lee's work").ok);
        REQUIRE (bus.execute (SetMix { "trk-d", "-3dB", {}, {}, {}, {} }, lee).ok);
        REQUIRE (bus.executeAsOne (kitAndBack(), claude).ok);
        REQUIRE (bus.execute (SetMix { "trk-d", "-6dB", {}, {}, {}, {} }, lee).ok);
        REQUIRE (bus.commitTransaction (lee).ok);
        CHECK (bus.history() == std::vector<HistoryEntry> { { 1, lee, "lee's work" } });
    }

    SUBCASE ("a gesture's next step still merges into its entry, its own author's or another's")
    {
        for (const auto& gestureAuthor : { lee, claude })
        {
            CommandBus bus (project);
            bus.setKitCatalog (&catalog);
            const auto start = bus.project();
            REQUIRE (bus.execute (SetMix { "trk-d", "-3dB", {}, {}, {}, "g1" }, gestureAuthor).ok);
            const auto revision = bus.revision();
            REQUIRE (bus.executeAsOne (kitAndBack(), lee).ok);
            CHECK (bus.revision() == revision);
            CHECK (bus.execute (SetMix { "trk-d", "-6dB", {}, {}, {}, "g1" }, gestureAuthor).message == "#1 set trk-d's volume to -6dB");
            CHECK (bus.history().size() == 1);
            REQUIRE (bus.undo (lee, UndoScope::anyAuthor).ok);
            CHECK (bus.project() == start);
        }
    }

    SUBCASE ("a gesture back where it started leaves nothing, with a cancel-out between")
    {
        CommandBus bus (project);
        bus.setKitCatalog (&catalog);
        REQUIRE (bus.execute (SetMix { "trk-d", "-3dB", {}, {}, {}, "g1" }, lee).ok);
        REQUIRE (bus.executeAsOne (kitAndBack(), lee).ok);
        CHECK (hasText (bus.execute (SetMix { "trk-d", "0dB", {}, {}, {}, "g1" }, lee).message, "where this gesture started"));
        CHECK (bus.history().empty());
        CHECK_FALSE (bus.hasUnsavedChanges());
    }

    SUBCASE ("gesture steps sent as one that cancel out")
    {
        CommandBus bus (project);
        REQUIRE (bus.execute (SetMix { "trk-d", "-3dB", {}, {}, {}, "g1" }, lee).ok);
        const auto back = bus.executeAsOne ({ SetMix { "trk-d", "-6dB", {}, {}, {}, "g1" }, SetMix { "trk-d", "-3dB", {}, {}, {}, "g1" } }, lee);
        CHECK (hasText (back.message, "no history entry"));
        CHECK (bus.history().size() == 1);
    }

    SUBCASE ("a time signature and back leave the loop region; with another change, it's cut, and said")
    {
        CommandBus bus (project::Project {});
        FakeTransport transport;
        bus.setTransport (&transport);
        REQUIRE (bus.execute (SetLoopRegion { "490.1", "510.1" }, lee).ok);
        const auto region = bus.transportSettings().loopRegion;
        REQUIRE (bus.executeAsOne ({ SetTimeSignature { "2/4" }, SetTimeSignature { "4/4" } }, lee).ok);
        CHECK (bus.transportSettings().loopRegion == region);
        CHECK (bus.history().empty());

        const auto cut = bus.executeAsOne ({ SetTimeSignature { "2/4" }, SetTempo { 130, {} } }, lee);
        CHECK (hasText (cut.message, "loop region"));
        CHECK (bus.transportSettings().loopRegion->end == 999 * 1920);
    }
}
