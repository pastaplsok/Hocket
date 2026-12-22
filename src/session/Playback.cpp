#include "session/Playback.h"

#include "core/kits/KitLoads.h"

namespace hocket::session
{
Playback::Playback (LiveProject& liveProject, AudioOutput& output, Say sayTo)
    : project (liveProject), say (std::move (sayTo)), kits (liveProject.kits())
{
    project.bus().setOutputMeter (&output.master());
    kits.setNotices ([this] (const std::string& notice) { say ({ notice }); });

    // Said before and after, so a Ctrl+C can be timed to land while they load
    // (tools/acceptance/Check-CtrlCWhileLoading.ps1).
    if (const auto loading = kits::kitsInUse (project.bus().project(), project.kits()); ! loading.empty())
        say ({ "Loading " + loading });

    loadStarted = std::chrono::steady_clock::now();
    editSync.emplace (output.engine(), project.bus(), &kits);
    editSync->setNotices ([this] (const std::string& notice) { say ({ notice, true }); });
}

Playback::~Playback()
{
    project.bus().setOutputMeter (nullptr);
}

bool Playback::kitsLoaded (std::chrono::milliseconds wait)
{
    if (loaded)
        return true;

    if (! kits.waitUntilIdle (wait))
        return false;

    loaded = true;

    for (const auto& line : kits::describeLoads (project.bus().project(), project.kits(),
                                                 std::chrono::duration_cast<std::chrono::milliseconds> (std::chrono::steady_clock::now() - loadStarted)))
        say ({ line.text, line.problem });

    return true;
}
}
