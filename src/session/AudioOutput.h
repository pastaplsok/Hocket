#pragma once

// The audio device a session plays on, opened in stages so that a program with
// a window can let its message loop run between them (Milestone 2, step 1):
//
//   choose    which device, by name, loading no driver. It says "Opening ...",
//             so what's being opened can be on screen before the next stage.
//   open      opens it. This holds the message thread as long as the driver
//             takes, for ever if it hangs.
//   settle    starts Tracktion's first MIDI scan. The message loop must then
//             run for settlingMs: --play waits in it, and a window, whose loop
//             is running anyway, comes back later.
//   ready     says what it plays on, and puts the master level on the output.
//             Once: a second time would take the level off (Milestone 2, step 2).
//
// When choose or open fails, both can be called again with another device.
//
// It holds Tracktion's Engine, one at a time in a process, whichever project is
// open, or none. Message thread only.

#include "engine/MasterOutput.h"
#include "engine/PlayDevice.h"
#include "engine/PlaybackDevice.h"
#include "session/Line.h"

#include <tracktion_engine/tracktion_engine.h>

#include <filesystem>
#include <memory>
#include <string>

namespace hocket::session
{
    class AudioOutput
    {
    public:
        // Makes the engine, which opens nothing. Tracktion's settings, the
        // device used last time among them, are in `settingsFolder`, or
        // %APPDATA%\Hocket if it's empty.
        explicit AudioOutput (const std::filesystem::path& settingsFolder);

        AudioOutput (const AudioOutput&) = delete;
        AudioOutput& operator= (const AudioOutput&) = delete;

        // The stages, in order. Each returns why it can't go on, or empty.
        std::string choose (const engine::DeviceChoice& choice, const Say& say);
        std::string open();
        void settle();
        void ready (double masterVolume, const Say& say);

        static constexpr int settlingMs = 100;

        tracktion::Engine& engine() { return tracktionEngine; }
        const engine::PlaybackDevice& device() const { return playbackDevice; }

        // The master level and the output's meter, once it's ready.
        engine::MasterOutput& master() { return *masterOutput; }

    private:
        engine::PlayStorage& storage; // the engine's
        tracktion::Engine tracktionEngine;
        engine::PlaybackDevice playbackDevice;
        engine::DeviceChoice chosen;
        engine::StartingDevice starting; // from choose, for open
        std::unique_ptr<engine::MasterOutput> masterOutput; // after the engine, so it goes first

        AudioOutput (std::unique_ptr<engine::PlayStorage> settings);
    };
}
