#include "session/OpenedProject.h"

#include "core/Paths.h"
#include "platform/Platform.h"

namespace hocket::session
{
Places Places::ofThisMachine()
{
    const auto documents = platform::documentsFolder();
    return { platform::currentProgramFolder() / pathFromUtf8 ("kits"),
             documents ? *documents / pathFromUtf8 ("Hocket") / pathFromUtf8 ("Kits") : std::filesystem::path(),
             storage::defaultRecoveryFolder() };
}

OpenedProject::OpenedProject (project::Project start, storage::ProjectFolder projectFolder, storage::RecoveryCopy copy, kits::KitCatalog installed)
    : project (std::move (start)), folder (std::move (projectFolder)), recoveryCopy (std::move (copy)), kits (std::move (installed))
{
}

std::vector<std::string> silentTracks (const project::Project& project, kits::KitCatalog& kits)
{
    std::vector<std::string> lines;

    for (const auto& track : project.tracks)
        for (const auto& device : track.devices)
            if (device.type == project::DeviceType::drumSampler)
                if (const auto found = kits.find (device.kit); found.kit == nullptr)
                    lines.push_back ("Note: track " + track.id + " is silent: " + found.problem + ".");

    return lines;
}

Opening openProject (const std::filesystem::path& folder, storage::RecoveryChoice choice, const Places& places, const Say& say)
{
    // A save a crash interrupted part-way (SPEC §4.5): finished as it meant,
    // all of it, before the folder is read. One that can't be, or whose
    // finishing fails part-way, stops here: a session started on the folder
    // would be playing, and saving over, half of it.
    const auto finished = storage::finishInterruptedSave (folder);

    if (! finished.message.empty())
        say ({ finished.message, ! finished.proceed() });

    if (! finished.proceed())
        return { {}, NotOpened::unfinishedSave };

    auto [loaded, projectFolder] = storage::ProjectFolder::open (folder);

    for (const auto& error : loaded.errors)
        say ({ project::formatDiagnostic (error), true });

    // A recovery copy an earlier session left (SPEC §4.5): looked for once no
    // other Hocket can be writing it. Without a choice, it stops here if the
    // copy holds unsaved changes.
    if (! places.recoveryFolder)
    {
        say ({ "can't find the folder for recovery copies (%LOCALAPPDATA% on Windows)", true });
        return { {}, NotOpened::noRecoveryFolder };
    }

    storage::RecoveryCopy recoveryCopy (*places.recoveryFolder, folder);
    storage::RecoveryStart recovery;
    std::optional<project::Project> start;
    const auto loads = loaded.project.has_value();

    if (loads)
    {
        recovery = storage::startRecovery (recoveryCopy, *projectFolder, *loaded.project, choice);
        start = std::move (loaded.project);
    }
    else
    {
        // Files that don't load: what there is to go back to, and with
        // --recover, the recovery copy in their place, unsaved.
        auto unloadable = storage::startUnloadable (recoveryCopy, folder, choice);
        recovery = { unloadable.proceed, std::move (unloadable.message) };
        start = std::move (unloadable.recovered);
        projectFolder = std::move (unloadable.folder);
    }

    if (! recovery.message.empty())
        say ({ recovery.message, ! recovery.proceed });

    if (! recovery.proceed)
        return { {}, ! loads                                     ? NotOpened::doesNotLoad
                     : choice == storage::RecoveryChoice::none ? NotOpened::recoveryCopy
                                                               : NotOpened::choiceNotCarried };

    auto opened = std::make_unique<OpenedProject> (std::move (*start), std::move (*projectFolder), std::move (recoveryCopy), places.installedKits());
    opened->recovered = std::move (recovery.recovered);
    opened->recoveredAs = std::move (recovery.description);
    opened->startsUnsaved = ! loads;

    // Kit folders Hocket can't use, then tracks whose kit can't play.
    for (const auto& problem : opened->kits.problems())
        say ({ "Note: " + problem, true });

    for (const auto& line : silentTracks (opened->project, opened->kits))
        say ({ line, true });

    return { std::move (opened), {} };
}
}
