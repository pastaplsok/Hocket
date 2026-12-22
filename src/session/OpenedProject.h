#pragma once

// Opening a project's folder for a session (SPEC §4.5): a save a crash
// interrupted finished first, then the files loaded, then a recovery copy an
// earlier session left looked for, and the person's choice about it carried
// out. Call it once this Hocket is the one running (Instance).
//
// When it can't go on, it says why, and nothing is open. It can be called
// again, with another choice: a window asks what to do with the recovery copy
// and calls again, where hocket-headless --play ends, and is run again with
// --recover or --discard-recovery.
//
// Message thread only. It opens no device, and needs none.

#include "core/kits/KitCatalog.h"
#include "core/project/Project.h"
#include "session/Line.h"
#include "storage/ProjectFolder.h"
#include "storage/Recovery.h"
#include "storage/RecoveryCopy.h"

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace hocket::session
{
    // Where a session finds things that aren't the project's.
    struct Places
    {
        std::filesystem::path bundledKits;                   // kits\ next to the program
        std::filesystem::path userKits;                      // Documents\Hocket\Kits; empty if there's no such folder
        std::optional<std::filesystem::path> recoveryFolder; // %LOCALAPPDATA%\Hocket\Recovery

        // As they are on this machine. A test gives its own.
        static Places ofThisMachine();

        // The kits Hocket can play (SPEC §8.4): the bundled ones, and the user's own.
        kits::KitCatalog installedKits() const { return { bundledKits, userKits }; }
    };

    // A project ready to be made live (LiveProject), which it must outlive.
    struct OpenedProject
    {
        OpenedProject (project::Project, storage::ProjectFolder, storage::RecoveryCopy, kits::KitCatalog);

        project::Project project;      // what the session starts as; the live project takes it
        storage::ProjectFolder folder; // where saves go, noting each file as it was read, so a save never overwrites a change made outside Hocket unasked
        storage::RecoveryCopy recoveryCopy;
        kits::KitCatalog kits;

        // --recover: the copy's project, to bring in as one command the
        // person can undo, and what history says of it.
        std::optional<project::Project> recovered;
        std::string recoveredAs;

        // The files don't load, so the project is the recovery copy's: not what's on disk.
        bool startsUnsaved = false;
    };

    // Why a project isn't open.
    enum class NotOpened
    {
        unfinishedSave,   // a save a crash interrupted that can't be finished
        doesNotLoad,      // its files' problems have been said, and what there is to go back to
        recoveryCopy,     // it has one, with changes never saved, and no choice was given: ask, then call again
        choiceNotCarried, // the choice given couldn't be carried out (no copy to recover, say)
        noRecoveryFolder  // the OS doesn't say where app data goes
    };

    struct Opening
    {
        std::unique_ptr<OpenedProject> opened;
        std::optional<NotOpened> whyNot; // when it isn't; `say` has been told all of it
    };

    Opening openProject (const std::filesystem::path& folder, storage::RecoveryChoice choice, const Places& places, const Say& say);

    // A line for each drums track whose kit can't play, saying why: the
    // project is still valid (SPEC §8.4), but the track is silent.
    std::vector<std::string> silentTracks (const project::Project& project, kits::KitCatalog& kits);
}
