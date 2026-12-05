#include "core/Utf8.h"
#include "core/notes/NotesPatch.h"
#include "core/notes/NotesSyntax.h"

#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <string_view>
#include <vector>

namespace hocket::notes
{
namespace
{
    std::string trimmed (std::string_view text)
    {
        while (! text.empty() && (text.front() == ' ' || text.front() == '\t'))
            text.remove_prefix (1);

        while (! text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r'))
            text.remove_suffix (1);

        return std::string (text);
    }

    std::string countText (std::size_t count, std::string_view noun)
    {
        return std::to_string (count) + " " + std::string (noun) + (count == 1 ? "" : "s");
    }

    std::string join (const std::vector<std::string>& parts, std::string_view separator)
    {
        std::string text;

        for (const auto& part : parts)
            text += (text.empty() ? "" : std::string (separator)) + part;

        return text;
    }

    // "kick", or "Eb2"
    std::string pitchText (const Note& note, const DrumMap* drumMap)
    {
        if (drumMap != nullptr)
            if (const auto* name = drumMap->nameOf (note.pitch))
                return *name;

        return formatPitch (note.pitch, note.spelling);
    }

    // The lines these notes are written as in canonical form, as read_clip shows them.
    std::string linesOf (const Clip& clip, std::vector<Note> notes, Meter meter, const DrumMap* drumMap)
    {
        Clip part;
        part.lengthInBars = clip.lengthInBars;
        part.notes = std::move (notes);

        auto text = write (part, meter, drumMap);
        const auto start = text.find ("\n\n"); // after the @length line
        text = start == std::string::npos ? std::string() : text.substr (start + 2);

        while (! text.empty() && text.back() == '\n')
            text.pop_back();

        return text;
    }

    // The notes written on one line with `note`: the same start, length and velocity.
    std::vector<std::size_t> lineOf (const Clip& clip, const Note& note)
    {
        std::vector<std::size_t> line;

        for (std::size_t i = 0; i < clip.notes.size(); ++i)
        {
            const auto& other = clip.notes[i];

            if (other.start == note.start && other.length == note.length && other.velocity == note.velocity)
                line.push_back (i);
        }

        return line;
    }

    std::vector<Note> notesAt (const Clip& clip, const std::vector<std::size_t>& indices)
    {
        std::vector<Note> notes;

        for (const auto i : indices)
            notes.push_back (clip.notes[i]);

        return notes;
    }

    // A line's comments as the writer merges them: leading ones in order, trailing ones joined with "; ".
    Comments mergedComments (const Clip& clip, const std::vector<std::size_t>& line)
    {
        Comments merged;
        std::vector<std::string> trailing;

        for (const auto i : line)
        {
            const auto& comments = clip.notes[i].comments;
            merged.leading.insert (merged.leading.end(), comments.leading.begin(), comments.leading.end());

            if (comments.trailing && ! trimmed (*comments.trailing).empty())
                trailing.push_back (trimmed (*comments.trailing));
        }

        if (! trailing.empty())
            merged.trailing = " " + join (trailing, "; ");

        return merged;
    }

    // An edit's old or new text, read as lines of this clip.
    struct Lines
    {
        std::optional<Clip> clip;
        std::string error;
    };

    Lines readLines (std::string_view text, const std::string& which, const Clip& clip, Meter meter, const DrumMap* drumMap)
    {
        // As at the start of a file (SPEC §5.4): text copied from one may have it.
        if (text.starts_with (utf8::byteOrderMark))
            text.remove_prefix (utf8::byteOrderMark.size());

        for (std::size_t start = 0; start <= text.size();)
        {
            const auto end = std::min (text.find ('\n', start), text.size());

            if (trimmed (text.substr (start, end - start)).starts_with ("@"))
                return { {}, which + " has a directive line, but patch_clip changes notes only: give a new @length with write_clip" };

            start = end + 1;
        }

        // Read under the clip's own @length, so a note at or past its end is an
        // error, and comments before the first note go with it, not a header.
        const auto bars = std::to_string (clip.lengthInBars) + (clip.lengthInBars == 1 ? "bar" : "bars");
        auto parsed = parse ("@length " + bars + "\n" + std::string (text), meter, drumMap);

        if (! parsed.clip)
        {
            std::vector<std::string> problems;

            for (std::size_t i = 0; i < parsed.errors.size() && i < 3; ++i)
                problems.push_back ("line " + std::to_string (parsed.errors[i].line - 1) + ":" + std::to_string (parsed.errors[i].column) + ": "
                                    + parsed.errors[i].message);

            if (parsed.errors.size() > 3)
                problems.push_back ("and " + countText (parsed.errors.size() - 3, "more problem"));

            return { {}, which + " can't be read: " + join (problems, "; ") };
        }

        if (parsed.clip->notes.empty())
            return { {}, which + " has no notes: give its lines in .notes form, e.g. \"1.3 E2 1/8 v90\"" };

        return { std::move (parsed.clip), {} };
    }

    // Full-line comments as read_clip shows them, for messages: "'# intro' and '# verse'".
    std::string commentLines (const std::vector<std::string>& comments)
    {
        std::vector<std::string> quoted;

        for (const auto& text : comments)
            quoted.push_back ("'#" + text + "'");

        return join (quoted, " and ");
    }

    // "1.3 E2", "2.2 snare"
    std::string noteName (const Note& note, Meter meter, const DrumMap* drumMap)
    {
        return formatPosition (note.start, meter) + " " + pitchText (note, drumMap);
    }

    std::optional<std::size_t> find (const Clip& clip, const Note& note)
    {
        for (std::size_t i = 0; i < clip.notes.size(); ++i)
            if (clip.notes[i].start == note.start && clip.notes[i].pitch == note.pitch)
                return i;

        return std::nullopt;
    }

    // Takes a note out, leaving its line's comments with what's left of the
    // line. When it was the line's last note, returns the line's comments,
    // which go with it.
    std::optional<Comments> removeNote (Clip& clip, std::size_t index)
    {
        const auto line = lineOf (clip, clip.notes[index]);
        auto merged = mergedComments (clip, line);

        for (const auto i : line)
            clip.notes[i].comments = {};

        const auto first = std::ranges::find_if (line, [index] (std::size_t i) { return i != index; });
        std::optional<Comments> taken;

        if (first != line.end())
            clip.notes[*first].comments = std::move (merged);
        else
            taken = std::move (merged);

        clip.notes.erase (clip.notes.begin() + static_cast<std::ptrdiff_t> (index));
        return taken;
    }

    // A comment is compared by its text without the spaces at its ends,
    // wherever it sits; one with nothing else is no comment (SPEC §6.2).
    std::vector<std::string> comparable (const std::vector<std::string>& comments)
    {
        std::vector<std::string> texts;

        for (const auto& comment : comments)
            if (auto text = trimmed (comment); ! text.empty())
                texts.push_back (std::move (text));

        return texts;
    }

    std::string comparable (const std::optional<std::string>& comment)
    {
        return comment ? trimmed (*comment) : std::string();
    }

    // A line: the notes the writer writes together, with one start, length and velocity.
    struct LineKey
    {
        Ticks start = 0;
        Ticks length = 0;
        int velocity = 0;

        auto operator<=> (const LineKey&) const = default;
    };

    LineKey keyOf (const Note& note)
    {
        return { note.start, note.length, note.velocity };
    }

    // "1.1 C3", "1.1 [C3 E3]": a line's place and notes, as read_clip shows them.
    std::string lineName (const Clip& clip, const LineKey& key, Meter meter, const DrumMap* drumMap)
    {
        std::vector<const Note*> notes;

        for (const auto& note : clip.notes)
            if (keyOf (note) == key)
                notes.push_back (&note);

        std::ranges::sort (notes, [] (const Note* a, const Note* b) { return a->pitch < b->pitch; });
        std::string pitches;

        for (const auto* note : notes)
            pitches += (pitches.empty() ? "" : " ") + pitchText (*note, drumMap);

        return formatPosition (key.start, meter) + " " + (notes.size() == 1 ? pitches : "[" + pitches + "]");
    }

    // Which of a stored line's comments an edit's old gave: then new decides them.
    struct Given
    {
        bool leading = false;
        bool trailing = false;
    };

    // A line whose last note an edit's old took out, with its comments.
    struct Emptied
    {
        LineKey key;
        std::string name; // as it was before the edit: "1.1 [C3 E3]"
        Comments comments;
        Given given;
    };

    // "'# a' and '# b' above 1.1 C3", "'# root' at the end of 1.1 C3", for a summary.
    struct NamedComments
    {
        std::size_t count = 0;
        std::vector<std::string> items;

        void add (const std::vector<std::string>& texts, const std::string& where)
        {
            count += texts.size();
            items.push_back (commentLines (texts) + " " + where);
        }

        std::string text() const
        {
            std::string list;

            for (std::size_t i = 0; i < items.size(); ++i)
                list += (i == 0 ? "" : i + 1 == items.size() ? " and " : ", ") + items[i];

            return std::string (count == 1 ? "the comment " : "the comments ") + list;
        }
    };

    // A replaced line's comments on the new note that takes them: full-line
    // ones above its own, and a trailing one, which it takes only where new
    // gave none there. Its own are left as new wrote them.
    void prependComments (Comments& into, const Comments& carried)
    {
        auto leading = carried.leading;
        leading.insert (leading.end(), into.leading.begin(), into.leading.end());
        into.leading = std::move (leading);

        if (carried.trailing)
            into.trailing = carried.trailing;
    }
}

PatchResult patch (const Clip& clip, std::span<const PatchEdit> edits, Meter meter, const DrumMap* drumMap)
{
    auto working = clip;
    std::vector<std::string> summaries;

    for (std::size_t e = 0; e < edits.size(); ++e)
    {
        const auto& edit = edits[e];
        const auto label = "edit " + std::to_string (e + 1);
        const auto fail = [&label] (const std::string& why) { return PatchResult { {}, label + why + "; nothing was changed", {} }; };
        const auto failShowing = [&label] (const std::string& why, const std::string& lines)
        { return PatchResult { {}, label + why + ", so nothing was changed. " + lines, {} }; };

        if (! edit.oldText && ! edit.newText)
            return fail (" has neither old nor new: give old to remove notes, new to add them, or both to replace them");

        // The clip as this edit finds it, for errors that show a line as it was.
        const auto beforeEdit = working;
        std::size_t removed = 0;
        std::size_t added = 0;
        std::map<LineKey, Given> given;
        std::vector<Emptied> emptied;

        if (edit.oldText)
        {
            const auto old = readLines (*edit.oldText, "'s old", working, meter, drumMap);

            if (! old.clip)
                return fail (old.error);

            // A full-line comment in old is matched against those above the
            // line after it, so one after the last line is above none.
            if (! comparable (old.clip->footer).empty())
                return fail ("'s old ends with " + commentLines (old.clip->footer) + ", with no note line after it. In old, a full-line comment "
                             "must be the one above the stored line of the note after it, so put it above that note, or leave it out");

            for (const auto& wanted : old.clip->notes)
            {
                const auto name = noteName (wanted, meter, drumMap);
                const auto index = find (working, wanted);

                if (! index)
                {
                    const auto bar = wanted.start / meter.ticksPerBar();
                    std::vector<Note> inBar;

                    for (const auto& note : working.notes)
                        if (note.start / meter.ticksPerBar() == bar)
                            inBar.push_back (note);

                    const auto barText = "bar " + std::to_string (bar + 1);
                    return failShowing (": " + name + " isn't in the clip",
                                        inBar.empty() ? "There are no notes in " + barText + " now."
                                                      : "Its lines in " + barText + " now:\n" + linesOf (working, std::move (inBar), meter, drumMap));
                }

                const auto& stored = working.notes[*index];
                const auto line = lineOf (working, stored);
                const auto storedComments = mergedComments (working, line);
                const auto wantedLeading = comparable (wanted.comments.leading);
                const auto wantedTrailing = comparable (wanted.comments.trailing);
                std::vector<std::string> differences;

                if (stored.length != wanted.length)
                    differences.push_back ("length " + formatLength (stored.length) + ", not " + formatLength (wanted.length));

                if (stored.velocity != wanted.velocity)
                    differences.push_back ("velocity v" + std::to_string (stored.velocity) + ", not v" + std::to_string (wanted.velocity));

                // Comments, the same way at a line's end and above it.
                if (! wantedTrailing.empty() && comparable (storedComments.trailing) != wantedTrailing)
                    differences.push_back ((storedComments.trailing ? "the comment \"#" + *storedComments.trailing + "\"" : std::string ("no comment"))
                                           + ", not \"#" + *wanted.comments.trailing + "\"");

                if (! wantedLeading.empty() && comparable (storedComments.leading) != wantedLeading)
                    differences.push_back ((comparable (storedComments.leading).empty() ? std::string ("no comment above it")
                                                                                       : commentLines (storedComments.leading) + " above it")
                                           + ", not " + commentLines (wanted.comments.leading));

                // Shown as the line was before this edit: old's notes before
                // this one may have taken some of it out already.
                if (! differences.empty())
                {
                    const auto was = find (beforeEdit, wanted);
                    const auto& shown = was ? beforeEdit : working;
                    const auto shownLine = was ? lineOf (beforeEdit, beforeEdit.notes[*was]) : line;
                    return failShowing (": " + name + " is in the clip, but with " + join (differences, " and "),
                                        "Its line is:\n" + linesOf (shown, notesAt (shown, shownLine), meter, drumMap));
                }

                const auto key = keyOf (stored);
                given[key].leading = given[key].leading || ! wantedLeading.empty();
                given[key].trailing = given[key].trailing || ! wantedTrailing.empty();

                if (auto taken = removeNote (working, *index))
                    emptied.push_back ({ key, lineName (beforeEdit, key, meter, drumMap), std::move (*taken), given[key] });

                ++removed;
            }
        }

        const auto firstAdded = working.notes.size();

        if (edit.newText)
        {
            const auto fresh = readLines (*edit.newText, "'s new", working, meter, drumMap);

            if (! fresh.clip)
                return fail (fresh.error);

            for (const auto& note : fresh.clip->notes)
            {
                if (const auto index = find (working, note))
                    return failShowing (": " + noteName (note, meter, drumMap) + " is in the clip already",
                                        "Its line is:\n" + linesOf (working, notesAt (working, lineOf (working, working.notes[*index])), meter, drumMap)
                                            + "\nTo change it, put it in old as it is, and in new as it should be.");

                working.notes.push_back (note);
                ++added;
            }

            // Comments after new's last note come after the clip's last line, as write_clip keeps them.
            working.footer.insert (working.footer.end(), fresh.clip->footer.begin(), fresh.clip->footer.end());
        }

        // A line old emptied keeps its comments on the first note new adds at
        // its place, unless old gave them: then new decides. A trailing
        // comment new gives there replaces the line's. The rest go. The
        // summary names each kept, replaced or taken away, unless new gives
        // it again there.
        NamedComments kept;
        NamedComments replaced;
        NamedComments takenAway;
        std::set<Ticks> keptAt;
        std::map<std::size_t, Comments> carried; // by the note in working that takes them

        for (const auto& line : emptied)
        {
            std::optional<std::size_t> target;
            std::vector<std::string> newLeading;
            std::vector<std::string> newTrailing;

            for (auto i = firstAdded; i < working.notes.size(); ++i)
            {
                const auto& note = working.notes[i];

                if (note.start != line.key.start)
                    continue;

                if (! target)
                    target = i;

                for (const auto& text : comparable (note.comments.leading))
                    newLeading.push_back (text);

                if (auto text = comparable (note.comments.trailing); ! text.empty())
                    newTrailing.push_back (text);
            }

            const auto leading = line.comments.leading;
            const auto trailing = comparable (line.comments.trailing);
            const auto above = "above " + line.name;
            const auto atEnd = "at the end of " + line.name;
            const auto inNew = [&newLeading] (const std::string& text) { return std::ranges::find (newLeading, text) != newLeading.end(); };

            if (! comparable (leading).empty())
            {
                if (target && ! line.given.leading)
                {
                    auto& into = carried[*target].leading;
                    into.insert (into.end(), leading.begin(), leading.end());
                    kept.add (leading, above);
                    keptAt.insert (line.key.start);
                }
                else if (! std::ranges::all_of (comparable (leading), inNew))
                {
                    takenAway.add (leading, above);
                }
            }

            // A trailing comment new gives there replaces the line's; without
            // one, the line's carries over as the full-line ones do.
            if (! trailing.empty())
            {
                if (! newTrailing.empty())
                {
                    if (std::ranges::find (newTrailing, trailing) == newTrailing.end())
                        replaced.add ({ " " + trailing }, atEnd);
                }
                else if (target && ! line.given.trailing)
                {
                    carried[*target].trailing = carried[*target].trailing ? " " + trimmed (*carried[*target].trailing) + "; " + trailing : " " + trailing;
                    kept.add ({ " " + trailing }, atEnd);
                    keptAt.insert (line.key.start);
                }
                else
                {
                    takenAway.add ({ " " + trailing }, atEnd);
                }
            }
        }

        for (const auto& [index, comments] : carried)
            prependComments (working.notes[index].comments, comments);

        auto summary = label + (removed > 0 && added > 0 ? " removed " + countText (removed, "note") + " and added " + std::to_string (added)
                                : removed > 0             ? " removed " + countText (removed, "note")
                                                          : " added " + countText (added, "note"));
        std::vector<std::string> said;

        if (! kept.items.empty())
            said.push_back ("keeping " + kept.text() + " on the new line" + (keptAt.size() == 1 ? "" : "s") + " there");

        if (! replaced.items.empty())
            said.push_back ("replacing " + replaced.text());

        if (! takenAway.items.empty())
            said.push_back ("taking away " + takenAway.text());

        if (! said.empty())
            summary += ", " + join (said, ", and ");

        summaries.push_back (std::move (summary));
    }

    return { std::move (working), {}, join (summaries, "; ") };
}
}
