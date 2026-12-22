#include "session/Upkeep.h"

#include <cmath>

namespace hocket::session
{
Upkeep::Upkeep (LiveProject& liveProject, const Playback& playback, const AudioOutput& output, ApiService& apiService, bool watch, Program theProgram,
                Say sayTo)
    : project (liveProject), sync (playback.sync()), device (output.device()), api (apiService), program (std::move (theProgram)), say (std::move (sayTo)),
      deviceWhilePlaying (output.device().description())
{
    if (watch)
        watched.emplace (project.bus(), project.folder(), project.person());

    startTimer (intervalMs);
}

Upkeep::~Upkeep()
{
    stopTimer();
}

void Upkeep::timerCallback()
{
    if (program.ending && program.ending())
    {
        stopTimer();
        return;
    }

    // An exception here would end the program, music and all, so it's reported instead.
    try
    {
        reportStopByItself();
        reportStall();
        api.checkClients();
        pollWatcher();

        if (program.input)
            program.input();

        if (const auto said = project.recovery().poll())
            say ({ *said, true });
    }
    catch (const std::exception& error)
    {
        say ({ std::string ("internal error: ") + error.what(), true });
    }
}

// Once per stop, so that it isn't taken for silence or a crash. A change of
// device is the likely cause, so it says what changed.
void Upkeep::reportStopByItself()
{
    if (! sync.stoppedByItself())
    {
        stopReported = false;
        deviceWhilePlaying = device.description();
        return;
    }

    if (stopReported)
        return;

    stopReported = true;
    const auto now = device.description();

    const auto why = now.empty()                ? std::string ("the audio device closed")
                   : now != deviceWhilePlaying ? "the audio device changed, and is now " + now
                                               : std::string ("most likely Tracktion rebuilt its device lists, as it does when a MIDI or "
                                                              "audio device is plugged in, unplugged, or reset by its driver");

    say ({ "Playback stopped by itself: " + why + ". " + program.whenStopped, true });
}

// Once per stall: the transport plays, but the device has asked for no audio
// in about 2 s (SPEC §9), so it isn't taken for silence.
void Upkeep::reportStall()
{
    const auto stalled = sync.audioStalledFor();

    if (! stalled)
    {
        stallReported = false;
        return;
    }

    if (stallReported)
        return;

    stallReported = true;
    const auto open = device.description();

    say ({ "Playing, but audio isn't reaching the device: it has asked for none in " + std::to_string (std::lround (*stalled)) + " s ("
               + (open.empty() ? std::string ("no device is open") : open)
               + "). Unplugged, or its driver stopped? Changes are kept, and play once it asks again; " + program.whenStalled,
           true });
}

void Upkeep::pollWatcher()
{
    if (! watched)
        return;

    for (const auto& report : watched->poll())
    {
        say ({ report.file + ": " + report.message, ! report.ok });

        if (report.warning)
            say ({ report.file + ": " + *report.warning, true });
    }
}
}
