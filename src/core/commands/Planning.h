#pragma once

// Validating each command against the project, and planning the edits that
// carry it out. Internal to the bus, which records what a plan does.

#include "core/commands/Edits.h"
#include "core/kits/KitCatalog.h"

namespace hocket::commands::planning
{
    // SongCommands.cpp
    edits::Plan plan (const project::Project& project, const SetTempo& command);
    edits::Plan plan (const project::Project& project, const SetTimeSignature& command);

    // TrackCommands.cpp. Assigning a kit looks it up in the installed kits
    // (nullptr: none are installed), and adds its names to the drum map (SPEC §5.2).
    edits::Plan plan (const project::Project& project, const AddTrack& command, kits::KitCatalog* kits);
    edits::Plan plan (const project::Project& project, const RemoveTrack& command);
    edits::Plan plan (const project::Project& project, const RenameTrack& command);
    edits::Plan plan (const project::Project& project, const MoveTrack& command);
    edits::Plan plan (const project::Project& project, const SetMix& command);
    edits::Plan plan (const project::Project& project, const SetInstrument& command, kits::KitCatalog* kits);
    edits::Plan plan (const project::Project& project, const SetDrumMap& command);
    edits::Plan plan (const project::Project& project, const ChangeDrumMap& command);

    // ClipCommands.cpp
    edits::Plan plan (const project::Project& project, const WriteClip& command);
    edits::Plan plan (const project::Project& project, const AddClip& command);
    edits::Plan plan (const project::Project& project, const MoveClip& command);
    edits::Plan plan (const project::Project& project, const RemoveClip& command);
    edits::Plan plan (const project::Project& project, const MakeClipUnique& command);

    // ProjectCommands.cpp. The new project must be valid as written; a
    // replacement that writes out the same changes nothing.
    edits::Plan plan (const project::Project& project, const ReplaceProject& command);

    // The edits that turn `from` into `to` exactly, touching only what
    // differs, in an order each can apply in. Both are canonical
    // (project::canonical), as the project in memory always is.
    std::vector<edits::Edit> replacementEdits (const project::Project& from, const project::Project& to);

    // A refusal: what was being done, why not, and how to fix it.
    edits::Plan refused (std::string message);

    // Valid, but it changes nothing: says so, and adds no history entry.
    edits::Plan unchanged (std::string message);

    // "'clp-a'"
    std::string singleQuoted (std::string_view text);
    std::string doubleQuoted (std::string_view text);

    // "1bar", "4bars", as @length writes them.
    std::string barsText (int bars);

    // "1 note", "3 notes"
    std::string countText (std::size_t count, std::string_view noun);

    // "a", "a and b", "a, b and c"
    std::string listText (const std::vector<std::string>& items);

    // A clip file's notes before and after a drum map came to name some of
    // them, which respells them (SPEC §5.2), and the clips whose notes they are.
    struct Respelling
    {
        std::vector<std::string> clips; // linked clips share the notes
        notes::Clip before;
        notes::Clip after;
    };

    // Which notes were respelt, and in which clips, for a result: "Respelt
    // the notes trk-d's drum map came to name: in clp-d, 1.2 Bb5 as A#5 and
    // 1.3 Db2 as C#2 (...)". Empty when none were.
    std::string respellingRemark (const std::vector<Respelling>& respellings, notes::Meter meter, std::string_view trackId);
}
