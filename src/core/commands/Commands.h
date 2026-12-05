#pragma once

// The commands clients send to the command bus (SPEC §3.1), who sends them,
// and what comes back.
//
// Values are written as project.json and .notes write them: positions like
// "9.1", volumes like "-6dB", so the bus validates them with the format's own
// parsers, and its errors are the format's.

#include "core/project/Rules.h"

#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace hocket::commands
{
    // Replaces a clip's notes with new .notes text (SPEC §6.2). The notes are
    // its file's, so clips linked to it change too. A new @length resizes them all.
    struct WriteClip
    {
        std::string clipId;
        std::string notes;
    };

    //==============================================================================
    // Gestures (SPEC §3.1): a fader or knob drag sends many commands, which
    // should be one undo step. Commands with a gesture field may carry an ID
    // the client picks for the drag. Changes in a row with the same ID, from
    // the same author, to the same setting, make one history entry, which
    // undoes to the value before the first; a gesture that ends where it
    // started leaves none. Undo, redo, another author's edit or a change to
    // another setting ends it. There's no start or end call, so a client that
    // disconnects mid-drag leaves nothing open.

    // The song's tempo, in quarter notes per minute (SPEC §4.4).
    struct SetTempo
    {
        double bpm = 120.0;
        std::string gesture; // optional: see Gestures, below
    };

    // "6/8". Every clip and note keeps its time (SPEC §4.4), so it's refused
    // unless every clip is a whole number of the new bars.
    struct SetTimeSignature
    {
        std::string timeSignature;
    };

    //==============================================================================
    // Where a track goes in the display order: before or after another track,
    // by ID, never by index (SPEC §4.1). Give one or neither.
    struct TrackPlace
    {
        std::string before;
        std::string after;
    };

    // A track's instrument (SPEC §4.4): "hocket:synth", or "hocket:drum-sampler"
    // with its kit, on drums tracks only.
    struct Instrument
    {
        std::string type;
        std::string kit;
    };

    struct AddTrack
    {
        std::string type;                     // "midi" or "drums"; a drums track gets the standard drum map
        std::string name;                     // "Drums"
        std::string id;                       // optional: Hocket makes one from the name
        TrackPlace place;                     // neither: at the end
        std::optional<Instrument> instrument; // none if not given
    };

    // With its clips. A file no other clip uses leaves the project.
    struct RemoveTrack
    {
        std::string trackId;
    };

    struct RenameTrack
    {
        std::string trackId;
        std::string name;
    };

    // Give one place: to move a track last, put it after the last track.
    struct MoveTrack
    {
        std::string trackId;
        TrackPlace place;
    };

    // Any of a track's volume ("-6dB"), pan ("L20"), mute and solo; at least one.
    struct SetMix
    {
        std::string trackId;
        std::optional<std::string> volume;
        std::optional<std::string> pan;
        std::optional<bool> mute;
        std::optional<bool> solo;
        std::string gesture; // optional: see Gestures, below
    };

    // A track's instrument: one, or none. Changing only a drum sampler's kit
    // keeps its device; in v1, setting a kit only names it (kits come in step 7).
    struct SetInstrument
    {
        std::string trackId;
        std::optional<Instrument> instrument;
    };

    // Replaces a drums track's drum map whole (SPEC §5.2). The notes don't
    // change, only the names its clips are written with.
    struct SetDrumMap
    {
        std::string trackId;
        std::vector<project::DrumMapEntry> entries; // a list, not a map, so a name given twice is reported
    };

    // Changes a drums track's drum map (SPEC §6.4): from the track's own map,
    // the standard one or an empty one, names are removed, then names set on
    // notes. A note has one name, so naming a note replaces the name it had,
    // and a name set on another note leaves the one it was on. Carried out as
    // a SetDrumMap, so it reads and undoes as one.
    struct ChangeDrumMap
    {
        enum class Base
        {
            current,
            standard,
            empty
        };

        std::string trackId;
        Base base = Base::current;
        std::vector<std::string> remove;
        std::vector<project::DrumMapEntry> set;
    };

    //==============================================================================
    // What a new clip holds: one of these.
    struct EmptyClip
    {
        int lengthInBars = 1;
    };

    struct ClipText
    {
        std::string notes; // .notes text, read with the track's drum map
    };

    // The same file as another clip: editing one edits both (SPEC §4.4).
    struct LinkedTo
    {
        std::string clipId;
    };

    // A file of its own, with a copy of another clip's notes (the GUI's duplicate).
    struct CopyOf
    {
        std::string clipId;
    };

    using ClipContent = std::variant<EmptyClip, ClipText, LinkedTo, CopyOf>;

    struct AddClip
    {
        std::string trackId;
        std::string start; // a song position, "9.1"
        ClipContent content;
        std::string id;   // optional: Hocket makes one from the track's, or a copy's or linked clip's from its clip's (SPEC §4.1)
        std::string file; // optional, "clips/verse-2.notes": named after the ID if not given; never for a linked clip
    };

    struct MoveClip
    {
        std::string clipId;
        std::string start;   // a song position, "9.1"
        std::string trackId; // optional: another track to move it to
    };

    // A file no other clip uses leaves the project.
    struct RemoveClip
    {
        std::string clipId;
    };

    // Gives a linked clip a file of its own, with a copy of its notes.
    struct MakeClipUnique
    {
        std::string clipId;
        std::string file; // optional: named after the clip's ID if not given
    };

    //==============================================================================
    // Replaces the whole project with another, valid one, as one history entry
    // that undo takes back: for a revert to a kept save, and for project.json
    // saved outside Hocket. It's carried out as the smallest changes that get
    // there, so a track it doesn't change carries on playing untouched.
    struct ReplaceProject
    {
        project::Project project;
        std::string description; // the history entry's; "replaced the project" if empty
    };

    // What replacing `from` with `to` changes, as ReplaceProject's result says
    // it: "Changes: the tempo (120 BPM to 130 BPM); added trk-keys; removed
    // trk-lead; changed trk-bass; rewrote the notes of 2 clip files".
    std::string replacementChanges (const project::Project& from, const project::Project& to);

    // Brings back a kept save (SPEC §4.5), by its number ("#4"), as one
    // history entry: the session's project becomes the save's, read and
    // checked like a project folder. Nothing on disk changes until the next save.
    struct Revert
    {
        int save = 0;
    };

    // What a save is asked to do (SPEC §4.5); saving isn't a history entry,
    // so it isn't a Command (CommandBus::save).
    struct Save
    {
        std::string name; // optional, one line: "before the bridge experiment"

        // A save never overwrites a file changed outside Hocket since Hocket
        // last read or wrote it: it writes nothing and names the file. With
        // overwrite, it saves anyway, once the version on disk is kept.
        bool overwrite = false;

        // With overwrite: a refusal's SaveResult::outsideToken, so that it
        // saves over only what that refusal named. If more has changed
        // outside Hocket since, it's refused again (the console's O, SPEC §4.5).
        std::string overwriteOnly;
    };

    //==============================================================================
    // Transport commands (SPEC §3.1). They don't change the project, so they
    // never enter the history, can't be undone, and don't split an open
    // transaction; their results say what the setting was before. Their
    // settings last the session (commands/Transport.h).

    // Plays the loop region, or the whole song: on a loop, or once with loop
    // off. It starts at the last seek's position when that's in what plays,
    // otherwise at the start.
    struct Play
    {
    };

    struct Stop
    {
    };

    // A song position, "9.1". Play starts there from now on; while playing,
    // the playhead also jumps there. Past the end of the song is refused,
    // unless it's in the loop region.
    struct Seek
    {
        std::string position;
    };

    // Play plays from start up to end instead of the whole song, for the rest
    // of the session. It may run past the song's last clip, but not past bar 999.
    struct SetLoopRegion
    {
        std::string start; // "5.1"
        std::string end;   // "9.1"
    };

    // Back to the whole song.
    struct ClearLoopRegion
    {
    };

    // On, play loops; off, it plays to the end of the song (or the loop
    // region) once, and stops.
    struct SetLooping
    {
        bool on = true;
    };

    using Command = std::variant<WriteClip, SetTempo, SetTimeSignature, AddTrack, RemoveTrack, RenameTrack, MoveTrack, SetMix, SetInstrument,
                                 SetDrumMap, ChangeDrumMap, AddClip, MoveClip, RemoveClip, MakeClipUnique, ReplaceProject, Revert, Play, Stop, Seek,
                                 SetLoopRegion, ClearLoopRegion, SetLooping>;

    // Play, Stop, Seek, SetLoopRegion, ClearLoopRegion or SetLooping.
    bool isTransportCommand (const Command&);

    // Who sends a command (SPEC §3.1). Two authors are the same when their names
    // and sessions match, so two Claude sessions are different authors, and a
    // client that reconnects with its session ID is still the author of its own
    // changes. The label only tells same-named authors apart in messages.
    struct Author
    {
        std::string name;    // "Lee", "Claude", "script:walking-bass"
        std::string session; // the client's session ID; empty for the person at the DAW
        std::string label;   // optional, chosen by the client, e.g. "drums"
        int number = 0;      // 2 or more when an earlier session showed with the same name and label (SPEC §3.1); 0 otherwise

        bool operator== (const Author& other) const { return name == other.name && session == other.session; }
    };

    // "Claude", or "Claude (drums)" with a label; with a session number,
    // "Claude (session 2)" or "Claude (drums, session 2)".
    std::string displayName (const Author& author);

    // The display name without its session number, for what outlives the
    // run of Hocket that numbered it: the author of a kept save.
    std::string nameForSaves (const Author& author);

    // What two names are compared by, wherever names are matched: history's
    // author filter, the reserved names, and numbering sessions that would
    // show the same (SPEC §3.1). Neither letters' case nor variation
    // selectors count. Names keep confusion out, not anyone with the token:
    // look-alike letters from other alphabets aren't matched.
    std::string nameKey (std::string_view name);

    // "you" and "others", as nameKey compares them: history's words for the
    // reader and for everyone else (SPEC §3.1, §6.4), so no author may be
    // called either.
    bool isReservedName (std::string_view name);

    // How a message to `reader` names `author`: "you" for the reader; otherwise
    // the display name, plus " in another session" when it alone would look
    // like the reader's own.
    std::string nameFor (const Author& author, const Author& reader);

    struct Result
    {
        bool ok = false;
        std::string message; // on success, what happened; on failure, what's wrong and how to fix it
    };
}
