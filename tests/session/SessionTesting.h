#pragma once

// Helpers for the session tests: what a session says, kept, and a saved
// project with places of its own for everything else a session uses.

#include "session/Line.h"
#include "session/OpenedProject.h"
#include "storage/StorageTesting.h"

#include <string>
#include <vector>

namespace hocket::testing
{
    // What a session said, in order: "problem: ..." or "said: ...".
    struct Said
    {
        std::vector<std::string> lines;

        session::Say say()
        {
            return [this] (const session::Line& line) { lines.push_back ((line.problem ? "problem: " : "said: ") + line.text); };
        }
    };

    using Lines = std::vector<std::string>;

    // The drum fixture, saved in a folder of its own with a non-ASCII name,
    // and temporary places for the kits, the recovery copies and the token file.
    struct SessionFolder : SavedProject
    {
        SessionFolder() { bus.reset(); }

        session::Places places { pathFromUtf8 (HOCKET_KITS_DIR), {}, temporary.path / pathFromUtf8 ("Recovery") };
        std::filesystem::path tokenFile = temporary.path / pathFromUtf8 ("Hocket") / pathFromUtf8 ("api.json");

        // Its drum kit isn't installed, which is said each time it opens.
        static inline const std::string silent = "problem: Note: track trk-drums is silent: kit 'not-installed' isn't installed. "
                                                 "The installed kits are 'electronic' (bundled).";

        // As an earlier session that ended with this unsaved left it.
        void leaveRecoveryCopy (const project::Project& unsaved)
        {
            REQUIRE (storage::RecoveryCopy (*places.recoveryFolder, folder).write (project::write (unsaved)).empty());
        }

        bool hasRecoveryCopy() const { return storage::RecoveryCopy (*places.recoveryFolder, folder).find().has_value(); }

        project::Project withTempo (double tempo) const
        {
            auto project = loaded (folder);
            project.tempo = tempo;
            return project;
        }
    };
}
