#pragma once

// An opened project while a session works on it: the command bus every client
// uses, saving into the project's folder, and its recovery copy kept up to
// date (SPEC §3.1, §4.5). It needs no device and no engine: the Edit follows
// the bus once there's one (EditSync), and until then the project can be read
// and changed all the same.
//
// When it's let go, however the session ends, it removes the recovery copy if
// nothing is unsaved, or makes sure it's up to date and says where it is. Let
// go of whatever uses the bus first.
//
// Message thread only.

#include "core/commands/CommandBus.h"
#include "session/Line.h"
#include "session/OpenedProject.h"
#include "storage/Recovery.h"

#include <memory>
#include <string>

namespace hocket::session
{
    class LiveProject
    {
    public:
        struct Started;

        // `opened` must outlive it. Changes recovered from the recovery copy
        // come in here, as one unsaved history entry the person can undo.
        static Started start (OpenedProject& opened, commands::Author person, Say say);

        ~LiveProject();

        LiveProject (const LiveProject&) = delete;
        LiveProject& operator= (const LiveProject&) = delete;

        commands::CommandBus& bus() { return commandBus; }
        storage::ProjectFolder& folder() { return opened.folder; }
        storage::RecoveryKeeper& recovery() { return *keeper; }
        kits::KitCatalog& kits() { return opened.kits; }

        // The person at the DAW: one fixed identity, so no session ID (SPEC §3.1).
        const commands::Author& person() const { return localPerson; }

    private:
        LiveProject (OpenedProject&, commands::Author, Say);

        OpenedProject& opened;
        commands::Author localPerson;
        Say say;
        commands::CommandBus commandBus;
        std::unique_ptr<storage::RecoveryKeeper> keeper; // once the recovered changes are in
    };

    struct LiveProject::Started
    {
        std::unique_ptr<LiveProject> project;
        std::string problem; // without one: why the recovered changes couldn't come in; the recovery copy stays
    };
}
