#pragma once

// What a session does every 50 ms while it runs, on the message thread: says
// when playback stops by itself or no audio reaches the device, closes API
// transactions left idle and connections that never said hello, takes in files
// saved outside Hocket (with --watch), lets the program see to its own input,
// and keeps the recovery copy up to date. In that order.

#include "session/ApiService.h"
#include "session/AudioOutput.h"
#include "session/Line.h"
#include "session/LiveProject.h"
#include "session/Playback.h"
#include "storage/WatchedFolder.h"

#include <juce_events/juce_events.h>

#include <functional>
#include <optional>
#include <string>

namespace hocket::session
{
    class Upkeep final : private juce::Timer
    {
    public:
        // The program's part in it. Any of these may be empty.
        struct Program
        {
            // Asked first, each time: whether the program is ending (Ctrl+C).
            // Once it says so, the upkeep is over, and does nothing more. The
            // message loop is the program's to stop, not the library's.
            std::function<bool()> ending;

            // Its own input, --play's keys: after outside files are taken in,
            // so a save it makes doesn't find them changed, and before the
            // recovery copy, which a save removes.
            std::function<void()> input;

            // What the person can do, said after what happened: when playback
            // stopped by itself (a sentence), and when no audio reaches the
            // device (the end of one).
            std::string whenStopped, whenStalled;
        };

        // All of them must outlive it.
        Upkeep (LiveProject& project, const Playback& playback, const AudioOutput& output, ApiService& api, bool watch, Program program, Say say);
        ~Upkeep() override;

        static constexpr int intervalMs = 50;

    private:
        LiveProject& project;
        const engine::EditSync& sync;
        const engine::PlaybackDevice& device;
        ApiService& api;
        Program program;
        Say say;
        std::optional<storage::WatchedFolder> watched;
        std::string deviceWhilePlaying; // the device's description, as of the last check
        bool stopReported = false;
        bool stallReported = false;

        void timerCallback() override;
        void reportStopByItself();
        void reportStall();
        void pollWatcher();
    };
}
