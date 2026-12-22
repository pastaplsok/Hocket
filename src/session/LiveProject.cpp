#include "session/LiveProject.h"

namespace hocket::session
{
LiveProject::LiveProject (OpenedProject& openedProject, commands::Author person, Say sayTo)
    : opened (openedProject), localPerson (std::move (person)), say (std::move (sayTo)), commandBus (std::move (openedProject.project))
{
    commandBus.setKitCatalog (&opened.kits);
    commandBus.setStorage (&opened.folder);

    // Started as the recovery copy, since the files don't load: not what's on disk.
    if (opened.startsUnsaved)
        commandBus.markUnsaved();
}

LiveProject::Started LiveProject::start (OpenedProject& opened, commands::Author person, Say say)
{
    std::unique_ptr<LiveProject> live (new LiveProject (opened, std::move (person), std::move (say)));
    const auto recovered = opened.recovered.has_value();

    if (recovered)
    {
        const auto result = live->commandBus.execute (commands::ReplaceProject { std::move (*opened.recovered), opened.recoveredAs }, live->localPerson);

        if (! result.ok)
            return { {}, "--recover: " + result.message };

        live->say ({ "Recovered: " + result.message });
    }

    live->keeper = std::make_unique<storage::RecoveryKeeper> (live->commandBus, opened.folder, opened.recoveryCopy, recovered || opened.startsUnsaved);
    return { std::move (live), {} };
}

LiveProject::~LiveProject()
{
    if (keeper == nullptr)
        return;

    try
    {
        if (const auto said = keeper->finish(); ! said.empty())
            say ({ said });
    }
    catch (const std::exception& error)
    {
        say ({ std::string ("internal error while finishing the recovery copy: ") + error.what(), true });
    }
}
}
