// What the command plans share.

#include "core/commands/Planning.h"
#include "core/notes/NotesSyntax.h"

#include <algorithm>

namespace hocket::commands::planning
{
edits::Plan refused (std::string message)
{
    return { { false, std::move (message) }, {}, {}, {} };
}

edits::Plan unchanged (std::string message)
{
    return { { true, std::move (message) }, {}, {}, {} };
}

std::string singleQuoted (std::string_view text)
{
    return "'" + std::string (text) + "'";
}

std::string doubleQuoted (std::string_view text)
{
    return "\"" + std::string (text) + "\"";
}

std::string barsText (int bars)
{
    return std::to_string (bars) + (bars == 1 ? "bar" : "bars");
}

std::string countText (std::size_t count, std::string_view noun)
{
    return std::to_string (count) + " " + std::string (noun) + (count == 1 ? "" : "s");
}

std::string listText (const std::vector<std::string>& items)
{
    std::string text;

    for (std::size_t i = 0; i < items.size(); ++i)
        text += (i == 0 ? "" : i + 1 == items.size() ? " and " : ", ") + items[i];

    return text;
}

std::string respellingRemark (const std::vector<Respelling>& respellings, notes::Meter meter, std::string_view trackId)
{
    constexpr std::size_t shown = 6; // notes named in each clip; then "and N more"
    std::vector<std::string> parts;

    for (const auto& [clips, before, after] : respellings)
    {
        std::vector<std::string> respelt;

        // Respelling changes no note's place in the order, only its spelling.
        for (std::size_t i = 0; i < before.notes.size() && i < after.notes.size(); ++i)
        {
            const auto& was = before.notes[i];
            const auto& now = after.notes[i];

            const auto wasText = notes::formatPitch (was.pitch, was.spelling);
            const auto nowText = notes::formatPitch (now.pitch, now.spelling);

            if (was.start == now.start && was.pitch == now.pitch && wasText != nowText)
                respelt.push_back (notes::formatPosition (was.start, meter) + " " + wasText + " as " + nowText);
        }

        if (respelt.empty())
            continue;

        if (respelt.size() > shown + 1)
        {
            const auto more = respelt.size() - shown;
            respelt.resize (shown);
            respelt.push_back (std::to_string (more) + " more");
        }

        parts.push_back ("in " + listText (clips) + (clips.size() > 1 ? " (linked)" : "") + ", " + listText (respelt));
    }

    if (parts.empty())
        return {};

    std::string list;

    for (const auto& part : parts)
        list += (list.empty() ? "" : "; ") + part;

    return "Respelt the notes " + std::string (trackId) + "'s drum map came to name: " + list
         + " (a note a drum map names is spelt sharp, and stays sharp if the map stops naming it)";
}
}
