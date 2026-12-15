// hocket-stress's client against a real API server, running as hocket-headless
// runs it (FakeHocket).

#include "api/Protocol.h"
#include "common/FakeHocket.h"
#include "common/TemporaryFolder.h"
#include "core/Paths.h"
#include "core/project/Project.h"
#include "stress/StressClient.h"

#include <doctest/doctest.h>
#include <nlohmann/json.hpp>

#include <map>

using namespace hocket;
using Json = nlohmann::json;
using namespace std::chrono_literals;

namespace
{
    // Clear of hocket-headless's ports and the other API tests'.
    constexpr int testPort = 46340;

    project::Project demoProject()
    {
        auto loaded = project::load (pathFromUtf8 (HOCKET_EXAMPLES_DIR "/m0-demo"));
        REQUIRE (loaded.project);
        return std::move (*loaded.project);
    }

    bool contains (const std::string& text, std::string_view part)
    {
        return text.find (part) != std::string::npos;
    }

    notes::Clip parsed (std::string_view text)
    {
        auto result = notes::parse (text);
        REQUIRE (result.clip);
        return std::move (*result.clip);
    }

    // A tool's text blocks, joined with blank lines.
    std::string callText (api::Client& client, const std::string& tool, const Json& arguments)
    {
        const auto response = client.request ("tools/call", { { "name", tool }, { "arguments", arguments } }, 5s);
        REQUIRE (response.status == api::Client::Status::answered);
        REQUIRE_MESSAGE (response.message.contains ("result"), response.message.dump());
        std::string joined;

        for (const auto& block : response.message.at ("result").at ("content"))
            joined += (joined.empty() ? "" : "\n\n") + block.at ("text").get<std::string>();

        return joined;
    }

    const std::string demoClip = "@length 1bar\n\n1.1      C2    1/4   v100\n1.3      G2    1/4   v90\n";
}

TEST_CASE ("a steady rewrite changes only its comment, so the music stays the same")
{
    const auto original = parsed (demoClip);
    const auto first = stress::rewriteText (original, 0, 200, false);
    const auto second = stress::rewriteText (original, 1, 200, false);

    CHECK (first == "# hocket-stress: rewrite 1 of 200\n" + demoClip);
    CHECK (second != first);
    CHECK (parsed (second).notes == original.notes);
}

TEST_CASE ("a varied rewrite moves every other one's notes an octave, down where up won't fit")
{
    const auto original = parsed ("@length 1bar\n\n1.1 C2 1/4 v100\n1.2 G9 1/4 v100\n");

    CHECK (parsed (stress::rewriteText (original, 0, 4, true)).notes == original.notes);

    const auto moved = parsed (stress::rewriteText (original, 1, 4, true)).notes;
    REQUIRE (moved.size() == 2);
    CHECK (moved[0].pitch == original.notes[0].pitch + 12);
    CHECK (moved[1].pitch == original.notes[1].pitch - 12);
}

TEST_CASE ("hocket-stress rewrites a clip in a running Hocket on schedule, then puts it back")
{
    testing::TemporaryFolder folder { testing::unicodeName };
    const auto tokenFile = folder.path / pathFromUtf8 ("api.json");
    testing::FakeHocket hocket (tokenFile, testPort, demoProject());

    api::Client client;
    REQUIRE (stress::connect (client, tokenFile, "stress test", "stress-session") == "");
    CHECK (hocket.logged ("stress test connected (session stress-session)"));

    const auto original = callText (client, "read_clip", { { "clip_id", "clp-bass" } });

    stress::Options options;
    options.count = 20;
    options.perSecond = 100.0;
    const auto report = stress::run (client, options);

    CHECK (report.error == "");
    CHECK (report.sent == 20);
    CHECK (report.applied == 20);
    CHECK (report.failures.empty());
    CHECK (report.replySeconds.size() == 20);
    CHECK (report.restored);

    // Paced: 19 intervals of 10 ms between the first send and the last.
    CHECK (report.seconds >= 0.19);
    CHECK (report.seconds < 1.0);

    // 20 rewrites and the restore, all by the stress test, and the clip as it was.
    const auto history = callText (client, "history", { { "limit", 100 } });
    CHECK (contains (history, "all 21 entries"));
    CHECK (contains (history, "#21 you: wrote clip clp-bass"));
    CHECK (callText (client, "read_clip", { { "clip_id", "clp-bass" } }) == original);

    const auto text = stress::summary (report, options);
    CHECK (contains (text, "Rewrote clp-bass 20 times in "));
    CHECK (contains (text, "All 20 were applied, each a history entry."));
    CHECK (contains (text, "The clip is back as it was"));
}

TEST_CASE ("hocket-stress says what's wrong when it can't start")
{
    testing::TemporaryFolder folder { testing::unicodeName };
    const auto tokenFile = folder.path / pathFromUtf8 ("api.json");
    api::Client client;

    SUBCASE ("Hocket isn't running")
    {
        CHECK (contains (stress::connect (client, tokenFile, "stress test", "s"), "Hocket isn't running"));
    }

    SUBCASE ("there's no such clip")
    {
        testing::FakeHocket hocket (tokenFile, testPort, demoProject());
        REQUIRE (stress::connect (client, tokenFile, "stress test", "s") == "");

        stress::Options options;
        options.clipId = "clp-nope";
        const auto report = stress::run (client, options);
        CHECK (report.sent == 0);
        CHECK (contains (report.error, "couldn't read clip clp-nope: "));
        CHECK (contains (stress::summary (report, options), "couldn't read clip clp-nope"));
    }
}

TEST_CASE ("hocket-stress's summary names the rewrites that weren't applied")
{
    stress::Options options;
    stress::Report report;
    report.sent = 3;
    report.applied = 2;
    report.failures = { "rewrite 2: no answer within 5000 ms" };
    report.replySeconds = { 0.001, 0.002, 5.0 };
    report.seconds = 5.2;
    report.mostBehind = 4.9;

    const auto text = stress::summary (report, options);
    CHECK (contains (text, "2 of 3 were applied. The first that weren't:\n  rewrite 2: no answer within 5000 ms\n"));
    CHECK (contains (text, "Some rewrites went out late"));
    CHECK (contains (text, "The clip couldn't be put back as it was."));
}

//==============================================================================
// Bug sweep area 4, finding 8 (smaller): hocket-stress read every clip in 4/4.

TEST_CASE ("area 4 #9: hocket-stress reads the clip in the song's time signature")
{
    // Beat 5 of a bar is only there in a signature with more than 4 beats.
    const std::map<std::string, std::string> files { { "clips/bass.notes", "@length 1bar\n\n1.5      C2    1/8   v100\n" } };
    auto loaded = project::parse (
        R"({ "format": "hocket-project", "formatVersion": 0, "tempo": 120, "timeSignature": "6/8", "tracks": [ { "id": "trk-bass", "name": "Bass",)"
        R"( "type": "midi", "volume": "0dB", "pan": "C", "mute": false, "solo": false, "devices": [], "clips": [ { "id": "clp-bass",)"
        R"( "file": "clips/bass.notes", "start": "1.1" } ] } ] })",
        [&files] (const std::string& path) -> std::optional<std::string>
        {
            const auto found = files.find (path);
            return found == files.end() ? std::nullopt : std::optional<std::string> (found->second);
        });
    REQUIRE (loaded.project);

    testing::TemporaryFolder folder { testing::unicodeName };
    const auto tokenFile = folder.path / pathFromUtf8 ("api.json");
    testing::FakeHocket hocket (tokenFile, testPort, std::move (*loaded.project));

    api::Client client;
    REQUIRE (stress::connect (client, tokenFile, "stress test", "stress-session") == "");
    const auto original = callText (client, "read_clip", { { "clip_id", "clp-bass" } });

    stress::Options options;
    options.count = 4;
    options.perSecond = 100.0;
    options.vary = true;
    const auto report = stress::run (client, options);

    CHECK (report.error == "");
    CHECK (report.applied == 4);
    CHECK (report.restored);
    CHECK (callText (client, "read_clip", { { "clip_id", "clp-bass" } }) == original);
}

//==============================================================================
// Step 11, part 1: drum clips, whose notes are named by their track's drum map.

namespace
{
    project::Project drumProject()
    {
        auto loaded = project::load (pathFromUtf8 (HOCKET_FIXTURES_DIR "/drum-project"));
        REQUIRE (loaded.project);
        return std::move (*loaded.project);
    }

    // read_clip's second block: the clip's text, exactly as stored.
    std::string clipText (api::Client& client, const std::string& clipId)
    {
        const auto response = client.request ("tools/call", { { "name", "read_clip" }, { "arguments", { { "clip_id", clipId } } } }, 5s);
        REQUIRE (response.status == api::Client::Status::answered);
        const auto& content = response.message.at ("result").at ("content");
        REQUIRE (content.size() == 2);
        return content.at (1).at ("text").get<std::string>();
    }

    // Runs hocket-stress's rewrites of clipId against the Hocket the client is
    // connected to, recording each text it sends as Hocket stored it.
    struct DrumRun
    {
        stress::Report report;
        std::string before;
        std::string after;
    };

    DrumRun rewriteDrums (api::Client& client, const std::string& clipId, bool vary)
    {
        DrumRun result;
        result.before = clipText (client, clipId);

        stress::Options options;
        options.clipId = clipId;
        options.count = 4;
        options.perSecond = 100.0;
        options.vary = vary;
        result.report = stress::run (client, options);
        result.after = clipText (client, clipId);
        return result;
    }
}

TEST_CASE ("step 11: hocket-stress rewrites a drum clip, whose notes are named by its track's drum map, and puts it back")
{
    testing::TemporaryFolder folder { testing::unicodeName };
    const auto tokenFile = folder.path / pathFromUtf8 ("api.json");
    testing::FakeHocket hocket (tokenFile, testPort, drumProject());

    api::Client client;
    REQUIRE (stress::connect (client, tokenFile, "stress test", "stress-session") == "");

    for (const auto vary : { false, true })
    {
        CAPTURE (vary);
        const auto run = rewriteDrums (client, "clp-beat", vary);
        CHECK (run.report.error == "");
        CHECK (run.report.failures.empty());
        CHECK (run.report.applied == 4);
        CHECK (run.report.restored);
        CHECK (run.after == run.before);
    }

    // Each steady rewrite was the clip's own text with a comment at the top; the
    // varied ones' odd rewrites had every note an octave up, written by name
    // where the map names the note: kick (36) as tom-mid-high (48).
    const auto history = callText (client, "history", { { "limit", 100 } });
    CHECK (contains (history, "all 10 entries"));
}

TEST_CASE ("step 11: a drum clip's rewrites keep its names, and the varied ones move them an octave through the map")
{
    const auto& map = notes::standardDrumMap();
    const auto beat = "# two-step\n@length 1bar\n\n1.1      [kick hat-closed]  1/16  v110\n1.4.3    snare 1/16  v28  # ghost\n1.4.4    A#5   1/16  v90\n";
    const auto original = notes::parse (beat, {}, &map);
    REQUIRE (original.clip);

    CHECK (stress::rewriteText (*original.clip, 0, 4, false, {}, &map) == "# hocket-stress: rewrite 1 of 4\n" + std::string (beat));
    CHECK (stress::rewriteText (*original.clip, 2, 4, true, {}, &map) == "# hocket-stress: rewrite 3 of 4\n" + std::string (beat));

    // kick 36 -> 48 tom-mid-high, hat-closed 42 -> 54 tambourine, snare 38 -> 50
    // tom-high; A#5 (82) has no name, and neither has A#6 (94).
    const auto varied = stress::rewriteText (*original.clip, 1, 4, true, {}, &map);
    CHECK (varied.starts_with ("# hocket-stress: rewrite 2 of 4\n# two-step\n@length 1bar\n"));

    for (const auto* written : { "[tom-mid-high tambourine]", "tom-high", "A#6" })
    {
        CAPTURE (std::string (written));
        CHECK (contains (varied, written));
    }

    const auto moved = notes::parse (varied, {}, &map);
    REQUIRE (moved.clip);
    REQUIRE (moved.clip->notes.size() == original.clip->notes.size());

    for (std::size_t i = 0; i < moved.clip->notes.size(); ++i)
        CHECK (moved.clip->notes[i].pitch == original.clip->notes[i].pitch + 12);
}

TEST_CASE ("step 11: hocket-stress reads a drum map the way the overview writes it")
{
    const auto& standard = notes::standardDrumMap();

    const auto names = [] (const notes::DrumMap& map)
    {
        std::string text;

        for (const auto& [note, name] : map.byNote())
            text += (text.empty() ? "" : ", ") + name + "=" + std::to_string (note);

        return text;
    };

    SUBCASE ("the standard map")
    {
        const auto map = stress::drumMapFromText ("standard");
        REQUIRE (map);
        CHECK (*map == standard);
    }

    SUBCASE ("the standard map with changes: a name on a note, one moved, one removed")
    {
        // rim takes sidestick's note; kick moves to kick2's, which leaves 36 unnamed; cabasa goes.
        const auto map = stress::drumMapFromText ("standard, rim=37, kick=35, -cabasa");
        REQUIRE (map);
        CHECK (map->size() == standard.size() - 2);
        CHECK (map->noteOf ("rim") == 37);
        CHECK (map->noteOf ("kick") == 35);
        CHECK (map->nameOf (36) == nullptr);
        CHECK (! map->noteOf ("sidestick"));
        CHECK (! map->noteOf ("kick2"));
        CHECK (! map->noteOf ("cabasa"));
        CHECK (map->noteOf ("snare") == 38);
    }

    SUBCASE ("an empty map, and one listed whole")
    {
        const auto empty = stress::drumMapFromText ("empty");
        REQUIRE (empty);
        CHECK (empty->empty());

        const auto listed = stress::drumMapFromText ("empty, kick=36, snare=38, hats=42");
        REQUIRE (listed);
        CHECK (names (*listed) == "kick=36, snare=38, hats=42");
    }

    SUBCASE ("text that isn't a drum map")
    {
        for (const auto* text : { "", "standard,", "kick=36", "standard, kick", "standard, kick=128", "standard, Kick=36", "standard, empty" })
        {
            CAPTURE (std::string (text));
            CHECK (! stress::drumMapFromText (text));
        }
    }
}

TEST_CASE ("step 11: hocket-stress reads each drum map the overview shows, and a drum clip named by it")
{
    testing::TemporaryFolder folder { testing::unicodeName };
    const auto tokenFile = folder.path / pathFromUtf8 ("api.json");
    testing::FakeHocket hocket (tokenFile, testPort, drumProject());

    api::Client client;
    REQUIRE (stress::connect (client, tokenFile, "stress test", "stress-session") == "");

    // Each changes how the beat is written: hat-closed as hats, then everything
    // but kick and snare as note names. Written as the overview writes them,
    // its changes in note order.
    for (const auto* drumMap : { "standard, rim=37, hats=42, -cabasa", "empty, kick=36, snare=38" })
    {
        CAPTURE (std::string (drumMap));
        const auto set = callText (client, "set_track", { { "track_id", "trk-drums" }, { "drum_map", drumMap } });
        REQUIRE_MESSAGE (contains (callText (client, "get_project_overview", Json::object()), std::string ("drum map: ") + drumMap + "\n"), set);

        const auto run = rewriteDrums (client, "clp-beat", true);
        CHECK (run.report.error == "");
        CHECK (run.report.applied == 4);
        CHECK (run.report.restored);
        CHECK (run.after == run.before);
    }
}

//==============================================================================
// Step 11, part 2: --structure, a clip moved and its track muted, in turn.

namespace
{
    // The overview's track list: every track's mix, devices and map, and every clip's place.
    std::string trackList (api::Client& client)
    {
        const auto overview = callText (client, "get_project_overview", Json::object());
        const auto start = overview.find ("Tracks, in display order:");
        REQUIRE (start != std::string::npos);
        return overview.substr (start, overview.find ("\n\n", start) - start);
    }

    // The history's entries, newest first, without the line before them.
    std::vector<std::string> entries (api::Client& client)
    {
        const auto history = callText (client, "history", { { "limit", 100 } });
        std::vector<std::string> lines;

        for (std::size_t start = 0; start < history.size();)
        {
            const auto end = std::min (history.find ('\n', start), history.size());

            if (history[start] == '#')
                lines.push_back (history.substr (start, end - start));

            start = end + 1;
        }

        return lines;
    }

    stress::Options structure (int count, std::string to = {}, std::string toTrack = {})
    {
        stress::Options options;
        options.clipId = "clp-fill";
        options.structure = true;
        options.count = count;
        options.perSecond = 100.0;
        options.to = std::move (to);
        options.toTrack = std::move (toTrack);
        return options;
    }
}

TEST_CASE ("step 11: --structure moves the clip to the song's end and back, muting and unmuting its track in turn")
{
    testing::TemporaryFolder folder { testing::unicodeName };
    const auto tokenFile = folder.path / pathFromUtf8 ("api.json");
    testing::FakeHocket hocket (tokenFile, testPort, drumProject());

    api::Client client;
    REQUIRE (stress::connect (client, tokenFile, "stress test", "stress-session") == "");
    const auto before = trackList (client);

    // The bass ends the song at 5.1; clp-fill is at 3.1 on trk-drums.
    const auto options = structure (8);
    const auto report = stress::run (client, options);

    CHECK (report.error == "");
    CHECK (report.sent == 8);
    CHECK (report.applied == 8);
    CHECK (report.failures.empty());
    CHECK (report.replySeconds.size() == 8);
    CHECK (report.putBack == 0);
    CHECK (report.restored);
    CHECK (report.seconds >= 0.07);

    CHECK (trackList (client) == before);
    CHECK (entries (client)
           == std::vector<std::string> { "#8 you: unmuted trk-drums", "#7 you: moved clp-fill to 3.1", "#6 you: muted trk-drums", "#5 you: moved clp-fill to 5.1",
                                         "#4 you: unmuted trk-drums", "#3 you: moved clp-fill to 3.1", "#2 you: muted trk-drums", "#1 you: moved clp-fill to 5.1" });

    const auto text = stress::summary (report, options);
    CHECK (contains (text, "Moved clp-fill to 5.1 and back, and muted and unmuted its track, 8 commands in "));
    CHECK (contains (text, "All 8 were applied, each a history entry."));
    // At 100 a second, whether each went out on time depends on Windows' coarse sleeps.
    CHECK ((contains (text, "Every command went out on schedule") || contains (text, "Some commands went out late")));
    CHECK (contains (text, "The clip and its track are as they were.\n"));
}

TEST_CASE ("step 11: --structure moves the clip to --to on --to-track, and puts back what a count that isn't a multiple of 4 leaves")
{
    testing::TemporaryFolder folder { testing::unicodeName };
    const auto tokenFile = folder.path / pathFromUtf8 ("api.json");
    testing::FakeHocket hocket (tokenFile, testPort, drumProject());

    api::Client client;
    REQUIRE (stress::connect (client, tokenFile, "stress test", "stress-session") == "");
    const auto before = trackList (client);

    // The sixth command leaves the clip on the bass track at 7.1, and the drums muted.
    const auto options = structure (6, "7.1", "trk-bass");
    const auto report = stress::run (client, options);

    CHECK (report.error == "");
    CHECK (report.applied == 6);
    CHECK (report.putBack == 2);
    CHECK (report.restored);
    CHECK (trackList (client) == before);

    const auto history = entries (client);
    REQUIRE (history.size() == 8);
    CHECK (history[0].starts_with ("#8 you: unmuted trk-drums"));
    CHECK (history[1] == "#7 you: moved clp-fill to 3.1 on trk-drums");
    CHECK (history[3] == "#5 you: moved clp-fill to 7.1 on trk-bass");

    const auto text = stress::summary (report, options);
    CHECK (contains (text, "Moved clp-fill to 7.1 on trk-bass and back, and muted and unmuted its track, 6 commands in "));
    CHECK (contains (text, "The clip and its track are as they were (2 more history entries).\n"));
}

TEST_CASE ("step 11: --structure on a muted track unmutes it and mutes it again, so every command changes something")
{
    testing::TemporaryFolder folder { testing::unicodeName };
    const auto tokenFile = folder.path / pathFromUtf8 ("api.json");
    testing::FakeHocket hocket (tokenFile, testPort, drumProject());

    api::Client client;
    REQUIRE (stress::connect (client, tokenFile, "stress test", "stress-session") == "");
    callText (client, "set_track", { { "track_id", "trk-drums" }, { "mute", true } });
    const auto before = trackList (client);
    REQUIRE (contains (before, "(drums; volume 0dB, pan C, muted)"));

    const auto options = structure (3);
    const auto report = stress::run (client, options);

    CHECK (report.applied == 3);
    CHECK (report.putBack == 1);
    CHECK (report.restored);
    CHECK (trackList (client) == before);

    const auto history = entries (client);
    REQUIRE (history.size() >= 2);
    CHECK (history[0] == "#5 you: muted trk-drums");
    CHECK (history[2] == "#3 you: unmuted trk-drums");
}

TEST_CASE ("step 11: --structure reports a refused command and goes on")
{
    testing::TemporaryFolder folder { testing::unicodeName };
    const auto tokenFile = folder.path / pathFromUtf8 ("api.json");
    testing::FakeHocket hocket (tokenFile, testPort, drumProject());

    api::Client client;
    REQUIRE (stress::connect (client, tokenFile, "stress test", "stress-session") == "");
    const auto before = trackList (client);

    // clp-beat-2 is at 2.1, so clp-fill can't go there; moving it back then changes nothing.
    const auto options = structure (4, "2.1");
    const auto report = stress::run (client, options);

    CHECK (report.error == "");
    CHECK (report.sent == 4);
    CHECK (report.applied == 2);
    REQUIRE (report.failures.size() == 2);
    CHECK (report.failures[0].starts_with ("command 1, move_clip: "));
    CHECK_MESSAGE (contains (report.failures[0], "overlapping clip 'clp-beat-2'"), report.failures[0]);
    CHECK (report.failures[1].starts_with ("command 3, move_clip: "));
    CHECK (report.restored);
    CHECK (trackList (client) == before);

    const auto text = stress::summary (report, options);
    CHECK (contains (text, "2 of 4 were applied. The first that weren't:\n  command 1, move_clip: "));
}

TEST_CASE ("step 11: --structure says what's wrong when it can't start")
{
    testing::TemporaryFolder folder { testing::unicodeName };
    const auto tokenFile = folder.path / pathFromUtf8 ("api.json");
    testing::FakeHocket hocket (tokenFile, testPort, drumProject());

    api::Client client;
    REQUIRE (stress::connect (client, tokenFile, "stress test", "stress-session") == "");

    auto options = structure (4);
    options.clipId = "clp-nope";
    const auto report = stress::run (client, options);
    CHECK (report.sent == 0);
    CHECK (contains (report.error, "couldn't read clip clp-nope: "));
}
