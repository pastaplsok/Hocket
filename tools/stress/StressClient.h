#pragma once

// hocket-stress: Milestone 0's stress test over the API (SPEC §10.0). It
// rewrites one clip in the running Hocket again and again at a steady rate,
// far faster than a model would, and reports how Hocket kept up.
//
// By default only a comment line changes, so the music should stay exactly
// the same: listening during the run, any click or gap is a glitch. Each
// rewrite still goes all the way through Hocket: validation, a history entry,
// and a rebuilt Tracktion sequence and playback graph. With vary, every other
// rewrite also moves the notes up an octave, so notes really come and go.
//
// It reads and writes the clip in the song's time signature, and on a drums
// track with the track's drum map, both read from get_project_overview.
//
// When it's done, it writes the clip's original text back.
//
// With structure, it changes the song's structure instead (Milestone 1, step
// 11): it moves the clip and mutes its track, in turn. The clip goes to `to`
// (by default the song's end, free on every track), on `toTrack` if given;
// its track is muted (unmuted if it was muted); the clip goes back; the
// track's mute goes back. Moving to the song's end makes the song longer and
// moving back shorter, so while the whole song loops, playback wraps whenever
// the playhead is in the part that goes. At the end, whatever the last
// commands left is put back.

#include "api/Client.h"
#include "core/notes/Notes.h"

#include <chrono>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace hocket::stress
{
    struct Options
    {
        std::string clipId = "clp-bass";
        int count = 200;
        double perSecond = 20.0;
        bool vary = false;
        bool structure = false;     // move the clip and mute its track, rather than rewrite it
        std::string to;             // where structure moves the clip; empty for the song's end
        std::string toTrack;        // the track structure moves it to; empty for its own
        std::chrono::milliseconds replyTimeout = std::chrono::seconds (5);
    };

    // Connects to the Hocket the token file names and says hello. Returns an
    // error, or an empty string.
    std::string connect (api::Client& client, const std::filesystem::path& tokenFile, const std::string& name, const std::string& session);

    // The text of rewrite `index` (from 0) of `count`, made from the clip's own:
    // a comment line at the top says which one it is, so each differs from the
    // one before. With vary, odd ones also have every note an octave up (or
    // down, where up won't fit). Written in the song's time signature, and on
    // a drums track with its drum map, so the notes it names keep their names
    // (and a note moved an octave takes that note's name, if it has one).
    std::string rewriteText (const notes::Clip& original, int index, int count, bool vary, notes::Meter meter = {},
                             const notes::DrumMap* drumMap = nullptr);

    // A drum map as get_project_overview shows it, and set_track's drum_map
    // takes it: "standard", the standard map's changes after it ("standard,
    // rim=37, -cabasa"), or "empty" and the whole map ("empty, kick=36,
    // snare=38"). nullopt if the text isn't one.
    std::optional<notes::DrumMap> drumMapFromText (std::string_view text);

    struct Report
    {
        std::string error;                 // what stopped the run early, if anything
        int sent = 0;
        int applied = 0;                   // each added a history entry
        std::vector<std::string> failures; // the first few rewrites or commands that didn't, and why
        std::vector<double> replySeconds;  // how long each answer took
        double seconds = 0.0;              // from the first send to the last answer
        double mostBehind = 0.0;           // the furthest a send started behind schedule, in seconds
        bool restored = false;             // the clip's original text is back; with structure, its place and its track's mute
        int putBack = 0;                   // with structure, the commands that put them back
        std::string moves;                 // with structure, where it moved the clip: "to 5.1", "to 7.1 on trk-bass"
        bool startedMuted = false;         // with structure, the clip's track was muted to start with
    };

    // Reads the clip, sends the rewrites on schedule, then writes the original
    // text back; or, with structure, sends the moves and mutes, then puts back
    // what they left. Call it once connect() has succeeded.
    Report run (api::Client& client, const Options& options);

    // A few lines for a person: rates, answer times, failures, and whether the clip is restored.
    std::string summary (const Report& report, const Options& options);
}
