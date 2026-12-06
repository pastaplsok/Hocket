#include "core/project/Rules.h"
#include "core/Quoting.h"
#include "core/Utf8.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <set>
#include <utility>
#include <vector>

namespace hocket::project
{
namespace
{
    // Values from outside, cut short when they're long (core/Quoting.h).
    std::string singleQuoted (std::string_view text)
    {
        return quotedInput (text);
    }

    std::string doubleQuoted (std::string_view text)
    {
        return quotedInput (text, '"');
    }

    // Unicode's control characters (C0, DEL and C1, where U+0085 is a line
    // break), and its line and paragraph separators: none belongs in one line of text.
    bool breaksOneLine (char32_t c)
    {
        return c < 0x20 || (c >= 0x7f && c <= 0x9f) || c == 0x2028 || c == 0x2029;
    }

    // Characters that show nothing where they are, or change the direction of
    // the text around them, so a name holding one can look like another
    // (SPEC §3.1, §4.4): Unicode's format characters (zero-width spaces and
    // joiners, direction marks, embeddings, overrides and isolates, the byte
    // order mark, the soft hyphen, tags and the like), and the characters
    // that show as blank (the combining grapheme joiner, Hangul fillers).
    // Variation selectors aren't among them: emoji need them, and they
    // change how the character before them looks rather than hiding.
    bool isInvisible (char32_t c)
    {
        return c == 0x00AD || c == 0x034F || (c >= 0x0600 && c <= 0x0605) || c == 0x061C || c == 0x06DD || c == 0x070F || c == 0x0890
            || c == 0x0891 || c == 0x08E2 || c == 0x115F || c == 0x1160 || c == 0x180E || (c >= 0x200B && c <= 0x200F)
            || (c >= 0x202A && c <= 0x202E) || (c >= 0x2060 && c <= 0x206F) || c == 0x3164 || c == 0xFEFF || c == 0xFFA0
            || (c >= 0xFFF9 && c <= 0xFFFB) || c == 0x110BD || c == 0x110CD || (c >= 0x13430 && c <= 0x1343F) || (c >= 0x1BCA0 && c <= 0x1BCA3)
            || (c >= 0x1D173 && c <= 0x1D17A) || (c >= 0xE0000 && c <= 0xE007F);
    }

    // The zero-width non-joiner and joiner, which emoji (a family, a woman
    // technologist) and some scripts (Persian, the Indic scripts) need.
    bool isJoiner (char32_t c)
    {
        return c == 0x200C || c == 0x200D;
    }

    // Unicode's spaces: one at either end of an author's name hides there.
    bool isSpace (char32_t c)
    {
        return c == 0x20 || c == 0xA0 || c == 0x1680 || (c >= 0x2000 && c <= 0x200A) || c == 0x202F || c == 0x205F || c == 0x3000;
    }

    // The first character in the text that a name can't hold, or nullopt.
    std::optional<char32_t> firstHidden (std::string_view text, bool joinersAllowed)
    {
        for (std::size_t i = 0; i < text.size();)
        {
            const auto character = utf8::characterAt (text, i);

            if (! character)
                return {};

            if (isInvisible (character->codePoint) && ! (joinersAllowed && isJoiner (character->codePoint)))
                return character->codePoint;

            i += character->length;
        }

        return {};
    }

    // "U+200B"
    std::string codePointText (char32_t c)
    {
        char text[16];
        std::snprintf (text, sizeof (text), "U+%04X", static_cast<unsigned> (c));
        return text;
    }

    bool hasLineBreak (std::string_view text)
    {
        return text.find_first_of ("\r\n") != std::string_view::npos || text.find ("\xC2\x85") != std::string_view::npos
            || text.find ("\xE2\x80\xA8") != std::string_view::npos || text.find ("\xE2\x80\xA9") != std::string_view::npos;
    }

    std::string_view idExample (IdKind kind)
    {
        switch (kind)
        {
            case IdKind::track: return "trk-bass";
            case IdKind::clip: return "clp-bass-verse";
            case IdKind::device: return "dev-bass-synth";
        }

        return "trk-bass";
    }

    std::string_view idKindName (IdKind kind)
    {
        switch (kind)
        {
            case IdKind::track: return "track";
            case IdKind::clip: return "clip";
            case IdKind::device: return "device";
        }

        return "track";
    }
}

bool isHyphenatedName (std::string_view name)
{
    if (name.empty() || name.front() == '-' || name.back() == '-' || name.find ("--") != std::string_view::npos)
        return false;

    return std::ranges::all_of (name, [] (char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-'; });
}

bool isOneLineText (std::string_view text, std::size_t maxBytes)
{
    if (text.empty() || text.size() > maxBytes)
        return false;

    for (std::size_t i = 0; i < text.size();)
    {
        const auto character = utf8::characterAt (text, i);

        if (! character || breaksOneLine (character->codePoint))
            return false;

        i += character->length;
    }

    return true;
}

std::string oneLineText (std::string_view text, std::size_t maxBytes)
{
    std::string fitted;

    for (std::size_t i = 0; i < text.size();)
    {
        const auto character = utf8::characterAt (text, i);

        // A byte that isn't part of a character goes on its own.
        if (! character)
        {
            ++i;
            continue;
        }

        // Whole characters only, so the cut never splits one.
        if (! breaksOneLine (character->codePoint))
        {
            if (fitted.size() + character->length > maxBytes)
                break;

            fitted += text.substr (i, character->length);
        }

        i += character->length;
    }

    return fitted;
}

bool isNameText (std::string_view text, std::size_t maxBytes)
{
    return isOneLineText (text, maxBytes) && ! firstHidden (text, true);
}

bool isAuthorNameText (std::string_view text, std::size_t maxBytes)
{
    if (! isOneLineText (text, maxBytes) || firstHidden (text, false))
        return false;

    const auto first = utf8::characterAt (text, 0);
    auto lastStart = text.size() - 1;

    while (lastStart > 0 && (static_cast<unsigned char> (text[lastStart]) & 0xC0) == 0x80)
        --lastStart;

    const auto last = utf8::characterAt (text, lastStart);
    return first && last && ! isSpace (first->codePoint) && ! isSpace (last->codePoint);
}

std::string authorNameText (std::string_view text, std::size_t maxBytes)
{
    // Every character a name can hold, in whole characters.
    std::vector<std::pair<std::string_view, bool>> kept; // each character, and whether it's a space

    for (std::size_t i = 0; i < text.size();)
    {
        const auto character = utf8::characterAt (text, i);

        if (! character)
        {
            ++i;
            continue;
        }

        if (! breaksOneLine (character->codePoint) && ! isInvisible (character->codePoint))
            kept.emplace_back (text.substr (i, character->length), isSpace (character->codePoint));

        i += character->length;
    }

    // No spaces at either end, before the cut and after it.
    std::size_t from = 0;

    while (from < kept.size() && kept[from].second)
        ++from;

    std::string fitted;
    std::size_t endOfText = 0; // fitted's length without the spaces at its end

    for (auto i = from; i < kept.size() && fitted.size() + kept[i].first.size() <= maxBytes; ++i)
    {
        fitted += kept[i].first;

        if (! kept[i].second)
            endOfText = fitted.size();
    }

    fitted.resize (endOfText);
    return fitted;
}

std::optional<std::string> hiddenCharacterNote (std::string_view text, bool joinersAllowed)
{
    if (const auto hidden = firstHidden (text, joinersAllowed))
        return "this one has " + codePointText (*hidden) + ", which is invisible or changes the direction of the text around it";

    return {};
}

//==============================================================================
std::string_view idPrefix (IdKind kind)
{
    switch (kind)
    {
        case IdKind::track: return "trk-";
        case IdKind::clip: return "clp-";
        case IdKind::device: return "dev-";
    }

    return "trk-";
}

std::optional<std::string> idProblem (std::string_view id, IdKind kind)
{
    const auto kindName = std::string (idKindName (kind));
    const auto prefix = idPrefix (kind);
    const auto example = idExample (kind);

    if (! id.starts_with (prefix))
    {
        for (const auto other : { IdKind::track, IdKind::clip, IdKind::device })
            if (id.starts_with (idPrefix (other)))
                return singleQuoted (id) + " is a " + std::string (idKindName (other)) + " ID; a " + kindName + " ID starts with "
                     + singleQuoted (prefix) + ", e.g. " + singleQuoted (example);

        return singleQuoted (id) + " isn't a valid " + kindName + " ID: " + kindName + " IDs start with " + singleQuoted (prefix)
             + ", e.g. " + singleQuoted (example);
    }

    if (id.size() > maxIdLength)
        return singleQuoted (id) + " is too long: IDs are at most " + std::to_string (maxIdLength) + " characters";

    if (! isHyphenatedName (id.substr (prefix.size())))
        return singleQuoted (id) + " isn't a valid " + kindName + " ID: after " + singleQuoted (prefix)
             + ", use lowercase letters and digits in words joined by single hyphens, e.g. " + singleQuoted (example);

    return {};
}

std::string hyphenatedWords (std::string_view text)
{
    std::string words;
    bool gap = false;

    for (const auto c : text)
    {
        const auto isLetterOrDigit = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');

        if (! isLetterOrDigit)
        {
            gap = true;
            continue;
        }

        if (gap && ! words.empty())
            words += '-';

        words += c >= 'A' && c <= 'Z' ? static_cast<char> (c - 'A' + 'a') : c;
        gap = false;
    }

    return words;
}

std::string unusedId (const Project& project, IdKind kind, std::string_view words, int firstNumber)
{
    const auto prefix = std::string (idPrefix (kind));

    for (auto number = std::max (1, firstNumber);; ++number)
    {
        const auto suffix = number == 1 ? std::string() : "-" + std::to_string (number);
        auto base = std::string (words.substr (0, maxIdLength - prefix.size() - suffix.size()));

        while (! base.empty() && base.back() == '-')
            base.pop_back();

        const auto id = prefix + base + suffix;

        if (! whatHasId (project, id))
            return id;
    }
}

//==============================================================================
std::optional<std::string> trackNameProblem (std::string_view name)
{
    if (isNameText (name, maxTrackNameLength))
        return {};

    std::string what;

    if (name.empty())
        what = "this one is empty";
    else if (name.size() > maxTrackNameLength)
        what = "this one is " + std::to_string (name.size()) + " bytes long";
    else if (! utf8::isValid (name))
        what = "this one isn't valid UTF-8 text";
    else if (hasLineBreak (name))
        what = "this one has a line break";
    else if (name.find ('\t') != std::string_view::npos)
        what = "this one has a tab";
    else if (const auto hidden = hiddenCharacterNote (name, true))
        what = *hidden;
    else
        what = "this one has a control character";

    return "a track's name is one line of text, 1 to " + std::to_string (maxTrackNameLength) + " bytes, with no control characters and "
         + std::string (nameCharactersRule) + ", e.g. \"Bass\"; " + what;
}

std::optional<std::string> tempoProblem (double bpm)
{
    // Written so that NaN fails too.
    if (bpm >= minTempo && bpm <= maxTempo)
        return {};

    const auto range = "the tempo is " + formatTempo (minTempo) + " to " + formatTempo (maxTempo) + " BPM (quarter notes per minute), e.g. 120";

    if (! (bpm > maxTempo))
        return formatTempo (bpm) + " is out of range: " + range;

    // Tracktion, which plays the song, goes no faster (Lee, 2026-11-16).
    auto message = formatTempo (bpm) + " is too fast: " + range + ". A faster feel can be written at half the tempo with notes half as long";

    if (std::isfinite (bpm) && bpm / 2 <= maxTempo)
        message += ": " + formatTempo (bpm) + " BPM in quarter notes sounds the same as " + formatTempo (bpm / 2) + " BPM in eighth notes";

    return message;
}

std::string formatTempo (double bpm)
{
    if (std::isfinite (bpm) && std::floor (bpm) == bpm && std::abs (bpm) < 1e15)
        return std::to_string (static_cast<long long> (bpm));

    // The shortest text that reads back as the same number.
    char buffer[32] {};
    const auto written = std::to_chars (buffer, buffer + sizeof (buffer), bpm);
    return std::string (buffer, written.ptr);
}

notes::Parsed<TrackType> parseTrackType (std::string_view text)
{
    if (text == "midi")
        return { TrackType::midi, {} };

    if (text == "drums")
        return { TrackType::drums, {} };

    return { {}, doubleQuoted (text) + " tracks aren't supported yet; so far there are \"midi\" and \"drums\" tracks" };
}

//==============================================================================
notes::Parsed<DeviceType> parseDeviceType (std::string_view text)
{
    if (text == "hocket:synth")
        return { DeviceType::synth, {} };

    if (text == "hocket:drum-sampler")
        return { DeviceType::drumSampler, {} };

    if (text == "tracktion:4osc")
        return { {}, doubleQuoted (text) + " is now written \"hocket:synth\": Hocket's synth, which 4OSC plays for now" };

    return { {}, doubleQuoted (text) + " isn't available; so far there are \"hocket:synth\", Hocket's synth, "
                                       "and \"hocket:drum-sampler\", which plays a drum kit" };
}

std::optional<std::string> devicePlacementProblem (DeviceType device, TrackType track)
{
    if (device != DeviceType::drumSampler || track == TrackType::drums)
        return {};

    return "a \"hocket:drum-sampler\" goes on a \"drums\" track, whose drum map names the kit's pieces; this is a \""
         + std::string (trackTypeName (track)) + "\" track";
}

bool isUserKit (std::string_view kit)
{
    return kit.starts_with (userKitPrefix);
}

std::string_view kitFolderName (std::string_view kit)
{
    return isUserKit (kit) ? kit.substr (userKitPrefix.size()) : kit;
}

std::optional<std::string> kitFolderNameProblem (std::string_view name)
{
    if (name.size() <= maxKitNameLength && isHyphenatedName (name))
        return {};

    if (name.empty())
        return "a kit's name can't be empty";

    return singleQuoted (name) + " isn't a valid kit name: it should be lowercase letters and digits in words joined by single hyphens, "
                                 "at most " + std::to_string (maxKitNameLength) + " bytes, e.g. \"dusty-909\"";
}

std::optional<std::string> kitNameProblem (std::string_view kit)
{
    const auto name = kitFolderName (kit);

    if (name.size() <= maxKitNameLength && isHyphenatedName (name))
        return {};

    if (isUserKit (kit))
        return singleQuoted (kit) + " isn't a valid kit name: after \"user/\" comes the name of the kit's folder in Documents\\Hocket\\Kits, "
                                    "lowercase letters and digits in words joined by single hyphens, e.g. \"user/dusty-909\"";

    return singleQuoted (kit) + " isn't a valid kit name: a bundled kit's name is lowercase letters and digits in words joined by single "
                                "hyphens, e.g. \"acoustic\", and a kit of the user's own is \"user/\" and its folder's name, e.g. \"user/dusty-909\"";
}

//==============================================================================
std::vector<DrumMapProblem> buildDrumMap (std::span<const DrumMapEntry> entries, notes::DrumMap& map)
{
    std::vector<DrumMapProblem> problems;
    std::set<std::string_view> seen; // including names that couldn't go in

    for (std::size_t i = 0; i < entries.size(); ++i)
    {
        const auto& [name, note] = entries[i];
        const auto problem = [&] (std::string message, bool aboutNote) { problems.push_back ({ i, std::move (message), aboutNote }); };

        if (! seen.insert (name).second)
            problem (doubleQuoted (name) + " appears twice; a name stands for one note, so keep only one", false);
        else if (auto nameProblem = notes::drumNameProblem (name))
            problem (std::move (*nameProblem), false);
        else if (note < 0 || note > 127)
            problem (doubleQuoted (name) + " should be a MIDI note number from 0 to 127, e.g. 36", true);
        else if (const auto* other = map.nameOf (note))
            problem (doubleQuoted (name) + " and " + doubleQuoted (*other) + " are both note " + std::to_string (note)
                         + ", but a note has one name in a drum map, so that clips are written one way; remove one, or give it another note",
                     true);
        else
            map.add (name, note);
    }

    return problems;
}

//==============================================================================
std::optional<std::string> clipFileProblem (std::string_view file)
{
    // The narrow character set also keeps paths safe and case-insensitive file systems happy.
    constexpr std::string_view folder = "clips/";
    constexpr std::string_view extension = ".notes";

    if (! file.starts_with (folder) || ! file.ends_with (extension) || file.size() <= folder.size() + extension.size()
        || ! isHyphenatedName (file.substr (folder.size(), file.size() - folder.size() - extension.size())))
        return singleQuoted (file) + " isn't a valid clip file: clip files are 'clips/<name>.notes' "
                                     "with a lowercase, hyphenated name, e.g. 'clips/bass-verse.notes'";

    // Windows 10 and earlier open the device, whatever the extension, so a
    // save would write to it, or fail (SPEC §4.4).
    if (const auto name = file.substr (folder.size(), file.size() - folder.size() - extension.size()); isWindowsDeviceName (name))
        return singleQuoted (file) + " can't be a clip file: Windows 10 and earlier take " + singleQuoted (name)
             + " for a device, whatever comes after the dot, as they do con, prn, aux, nul, com0 to com9 and lpt0 to lpt9. "
               "Name it something else, e.g. 'clips/" + std::string (name) + "-2.notes'";

    return {};
}

std::optional<std::string> songLengthProblem (notes::Meter meter, notes::Ticks start, notes::Ticks end)
{
    const auto songLimit = maxSongLengthInBars * meter.ticksPerBar();

    if (end <= songLimit)
        return {};

    return "it runs from " + notes::formatPosition (start, meter) + " to " + notes::formatPosition (end, meter) + ", but a song is at most "
         + std::to_string (maxSongLengthInBars) + " bars long, so every clip ends by " + notes::formatPosition (songLimit, meter)
         + "; start it at " + notes::formatPosition (std::max<notes::Ticks> (0, songLimit - (end - start)), meter) + " or earlier";
}

std::optional<std::string> clipPlacementProblem (const Project& project, const Track& track, notes::Ticks start, notes::Ticks length,
                                                 std::string_view except)
{
    const auto meter = project.meter;
    const auto end = start + length;

    if (auto problem = songLengthProblem (meter, start, end))
        return problem;

    struct Span
    {
        const Clip* clip;
        notes::Ticks start;
        notes::Ticks end;
    };

    std::vector<Span> others;

    for (const auto& clip : track.clips)
        if (clip.id != except)
            others.push_back ({ &clip, clip.start, clipEnd (project, clip) });

    std::ranges::sort (others, {}, &Span::start);
    std::vector<std::string> inTheWay;

    for (const auto& other : others)
        if (other.start < end && start < other.end)
            inTheWay.push_back (singleQuoted (other.clip->id) + " (" + notes::formatPosition (other.start, meter) + " to "
                                + notes::formatPosition (other.end, meter) + ")");

    if (inTheWay.empty())
        return {};

    // The free stretches of the track, up to the end of the longest song, and
    // the nearest start in them on either side of the one asked for.
    const auto songLimit = maxSongLengthInBars * meter.ticksPerBar();
    std::optional<notes::Ticks> before;
    std::optional<notes::Ticks> after;
    notes::Ticks freeFrom = 0;

    const auto consider = [&] (notes::Ticks freeStart, notes::Ticks freeEnd)
    {
        if (freeEnd - freeStart < length)
            return;

        const auto latest = freeEnd - length;

        if (freeStart <= start)
            before = std::max (before.value_or (0), std::min (start, latest));

        if (latest >= start)
            after = std::min (after.value_or (songLimit), std::max (start, freeStart));
    };

    for (const auto& other : others)
    {
        consider (freeFrom, other.start);
        freeFrom = std::max (freeFrom, other.end);
    }

    consider (freeFrom, songLimit);

    std::string listed;

    for (std::size_t i = 0; i < inTheWay.size(); ++i)
        listed += (i == 0 ? "" : i + 1 == inTheWay.size() ? " and " : ", ") + inTheWay[i];

    auto message = "it would run from " + notes::formatPosition (start, meter) + " to " + notes::formatPosition (end, meter) + " on " + track.id
                 + ", overlapping " + (inTheWay.size() == 1 ? "clip " : "clips ") + listed + "; clips on a track can't overlap. ";

    if (before && after)
        message += "The nearest starts where it fits are " + notes::formatPosition (*before, meter) + " and " + notes::formatPosition (*after, meter);
    else if (before || after)
        message += "The nearest start where it fits is " + notes::formatPosition (before ? *before : *after, meter);
    else
        message += "There's no room for it anywhere on " + track.id;

    return message;
}

bool isWindowsDeviceName (std::string_view name)
{
    constexpr std::array<std::string_view, 4> devices { "con", "prn", "aux", "nul" };

    if (std::ranges::find (devices, name) != devices.end())
        return true;

    // com0 to com9 and lpt0 to lpt9.
    return name.size() == 4 && (name.starts_with ("com") || name.starts_with ("lpt")) && name[3] >= '0' && name[3] <= '9';
}

std::string unusedClipFile (const Project& project, std::string_view clipId)
{
    const auto words = std::string (clipId.substr (idPrefix (IdKind::clip).size()));

    // A device name is taken, as far as Windows is concerned: "aux.notes" is
    // the AUX device on Windows 10, whatever comes after the dot.
    for (int number = isWindowsDeviceName (words) ? 2 : 1;; ++number)
    {
        auto file = "clips/" + words + (number == 1 ? std::string() : "-" + std::to_string (number)) + ".notes";

        if (! project.notesFiles.contains (file))
            return file;
    }
}
}
