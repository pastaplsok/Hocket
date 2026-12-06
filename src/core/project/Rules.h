#pragma once

// The rules a valid project keeps (SPEC §4.1, §4.4, §5.2), shared by the
// project reader and the command bus, so that the two can't drift apart and
// every project the bus makes reads back.
//
// Each check returns what's wrong, written for an LLM reader, or nullopt when
// nothing is. Callers put where it is in front: "track 'trk-bass': " in the
// reader, the command in the bus.

#include "core/notes/NotesSyntax.h"
#include "core/project/Project.h"

#include <cstddef>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace hocket::project
{
    inline constexpr std::size_t maxIdLength = 64;         // bytes, the prefix included (SPEC §4.1)
    inline constexpr std::size_t maxTrackNameLength = 100; // bytes
    inline constexpr std::size_t maxKitNameLength = 64;    // bytes
    inline constexpr double minTempo = 20.0;               // quarter notes per minute
    inline constexpr double maxTempo = 300.0;              // Tracktion plays no faster (SPEC §4.4)

    // Lowercase letters and digits in words joined by single hyphens: "bass", "bass-verse-2".
    bool isHyphenatedName (std::string_view name);

    // Valid UTF-8 with no control characters (C0, DEL and C1, so no line
    // breaks or tabs) or Unicode line and paragraph separators (U+2028,
    // U+2029), 1 to maxBytes bytes long: text that a list can show on one line.
    bool isOneLineText (std::string_view text, std::size_t maxBytes);

    // The text with what isOneLineText refuses taken out (control characters,
    // line and paragraph separators, bytes that aren't UTF-8), cut at a
    // character boundary to at most maxBytes: for a name taken from elsewhere,
    // like an MCP client's. Empty if nothing is left.
    std::string oneLineText (std::string_view text, std::size_t maxBytes);

    // A track's, save's or transaction's name (SPEC §4.4): one line of text
    // (isOneLineText) with no character that's invisible or changes the
    // direction of the text around it (zero-width spaces, direction marks
    // and overrides, the byte order mark, Hangul fillers, tags), so one name
    // can't pass for another. The zero-width joiner and non-joiner are
    // allowed: emoji and some scripts need them. Variation selectors are
    // allowed too. Names keep confusion out; they aren't a security boundary.
    bool isNameText (std::string_view text, std::size_t maxBytes);

    // What a message says isNameText asks of a name's characters.
    inline constexpr std::string_view nameCharactersRule = "none that's invisible or changes the text's direction, like a zero-width space";

    // An author's name or label (SPEC §3.1): as isNameText, with the joiners
    // refused too, and no space at either end, so nothing in it hides.
    bool isAuthorNameText (std::string_view text, std::size_t maxBytes);

    // The text with what isAuthorNameText refuses taken out, and cut at a
    // character boundary to at most maxBytes: for a name taken from
    // elsewhere, like an MCP client's. Empty if nothing is left.
    std::string authorNameText (std::string_view text, std::size_t maxBytes);

    // "this one has U+200B, which is invisible or changes the direction of
    // the text around it", for the first such character in the text, or
    // nullopt if it has none: to end a message about a name.
    std::optional<std::string> hiddenCharacterNote (std::string_view text, bool joinersAllowed);

    //==============================================================================
    enum class IdKind
    {
        track,
        clip,
        device
    };

    // "trk-", "clp-", "dev-"
    std::string_view idPrefix (IdKind kind);

    // An ID is its kind's prefix, then lowercase letters and digits in words
    // joined by single hyphens, at most maxIdLength bytes in all (SPEC §4.1).
    std::optional<std::string> idProblem (std::string_view id, IdKind kind);

    // The ASCII letters and digits of text, lowercased, in words joined by
    // single hyphens: "Bass (Verse) #2" is "bass-verse-2". Empty if it has none.
    std::string hyphenatedWords (std::string_view text);

    // A new ID made of words (hyphenated, as hyphenatedWords makes them) that
    // nothing in the project has (SPEC §4.1): the prefix and the words, then
    // with "-2", "-3" and so on, starting from firstNumber (1: the words
    // alone first). The words are cut short to fit maxIdLength.
    std::string unusedId (const Project& project, IdKind kind, std::string_view words, int firstNumber = 1);

    //==============================================================================
    // One line of text, 1 to maxTrackNameLength bytes (isOneLineText).
    std::optional<std::string> trackNameProblem (std::string_view name);

    // minTempo to maxTempo quarter notes per minute. Over the top, it says
    // how to write a faster feel at half the tempo.
    std::optional<std::string> tempoProblem (double bpm);

    // For messages: "120", "97.5".
    std::string formatTempo (double bpm);

    // "midi" or "drums".
    notes::Parsed<TrackType> parseTrackType (std::string_view text);

    //==============================================================================
    // "hocket:synth" or "hocket:drum-sampler".
    notes::Parsed<DeviceType> parseDeviceType (std::string_view text);

    // A drum sampler goes on a drums track only. Says so, and what kind of
    // track this one is; the caller says how to fix it.
    std::optional<std::string> devicePlacementProblem (DeviceType device, TrackType track);

    // A kit is a folder (SPEC §8.4). A bundled kit is named by its folder's
    // name; a kit of the user's own, in Documents\Hocket\Kits, by "user/" and
    // its folder's name, so the two can never clash.
    inline constexpr std::string_view userKitPrefix = "user/";

    bool isUserKit (std::string_view kit);

    // A kit's folder name: "user/dusty-909" is in the folder "dusty-909".
    std::string_view kitFolderName (std::string_view kit);

    // A kit folder's name: hyphenated (isHyphenatedName), at most maxKitNameLength bytes.
    std::optional<std::string> kitFolderNameProblem (std::string_view name);

    // A kit's name as a project names it: a folder name, after "user/" for a user kit.
    std::optional<std::string> kitNameProblem (std::string_view kit);

    //==============================================================================
    struct DrumMapEntry
    {
        std::string name;
        int note = 0; // MIDI note number; anything outside 0 to 127 is reported as out of range
    };

    // Why an entry can't go in the map: its name came earlier or isn't a valid
    // drum name (notes::drumNameProblem), its note isn't 0 to 127, or an
    // earlier entry has the note.
    struct DrumMapProblem
    {
        std::size_t entry = 0;  // index into the entries
        std::string message;    // starts with the name in double quotes, or says what's wrong with it
        bool aboutNote = false; // the note is what's wrong, not the name
    };

    // Adds the entries to map in order, skipping the ones that can't go in,
    // and says why each of those can't.
    std::vector<DrumMapProblem> buildDrumMap (std::span<const DrumMapEntry> entries, notes::DrumMap& map);

    //==============================================================================
    // "clips/<name>.notes", with a hyphenated name (isHyphenatedName) that
    // isn't a Windows device's (isWindowsDeviceName).
    std::optional<std::string> clipFileProblem (std::string_view file);

    // A song is at most maxSongLengthInBars long, so a clip from start to end
    // must end by the end of that bar. Suggests where it could start instead.
    std::optional<std::string> songLengthProblem (notes::Meter meter, notes::Ticks start, notes::Ticks end);

    // Why a clip `length` long can't start at `start` on this track: it would
    // end after bar 999 (songLengthProblem), or overlap another clip there,
    // other than `except` (the clip being moved). Says where the nearest room is.
    std::optional<std::string> clipPlacementProblem (const Project& project, const Track& track, notes::Ticks start, notes::Ticks length,
                                                     std::string_view except = {});

    // A clip file named after a clip ID, that no clip uses: clp-verse-2 gets
    // clips/verse-2.notes, or clips/verse-2-2.notes if that's taken (SPEC §4.4).
    // Never a Windows device name: clp-aux gets clips/aux-2.notes.
    std::string unusedClipFile (const Project& project, std::string_view clipId);

    // A name Windows keeps for a device, whatever extension follows it on
    // Windows 10 and earlier: con, prn, aux, nul, com0-com9, lpt0-lpt9. In
    // lowercase, as Hocket's hyphenated names are.
    bool isWindowsDeviceName (std::string_view name);
}
