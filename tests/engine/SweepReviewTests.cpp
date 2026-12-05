// The review of bug sweep area 4's PR (#4, 2026-12-05), finding 5: the test
// helpers that let EditSync's gate act gave it a count of blocks and a few
// milliseconds of message loop, but once no block has come for 100 ms the
// gate looks only every 50 ms (EditSync's noBlocksGateIntervalMs). On a busy
// machine a check took that long, and "sync: random replacements of the
// whole project during playback" failed. These make the 100 ms happen on
// purpose, with the message loop running, and repeat it, so the old helpers
// failed almost every time (should_fail until the fix).

#include "EngineTesting.h"

#include <doctest/doctest.h>

using namespace hocket;
using namespace hocket::testing;

namespace
{
    constexpr int quarter = 22050; // samples: a beat at 120 BPM and 44.1 kHz

    void runMessages (int milliseconds) { juce::MessageManager::getInstance()->runDispatchLoopUntil (milliseconds); }

    // Lead and bass sounding at 1.2, then a change to the bass let in at once,
    // which shuts the gate until the graph it built has played.
    struct Stalled
    {
        commands::CommandBus bus { makeProject ({
            makeTrack ("trk-lead", "Lead", { makeClip ("clp-lead", 0, "@length 2bar\n\n1.1 E3 1/1 v100\n") }),
            makeTrack ("trk-bass", "Bass", { makeClip ("clp-bass", 0, "@length 2bar\n\n1.1 C2 1/1 v100\n") }),
        }) };

        FakeAudioDevice device;
        engine::EditSync sync { testEngine(), bus };

        explicit Stalled (const commands::Command& change = commands::WriteClip { "clp-bass", "@length 2bar\n" })
        {
            sync.edit().dispatchPendingUpdatesSynchronously();
            REQUIRE (timedPlay (bus, lee).ok);
            device.play (quarter);
            REQUIRE (bus.execute (change, claude).ok);
            REQUIRE_FALSE (sync.changesWaiting());
        }

        // No block for longer than the gate waits before it looks only every
        // 50 ms, with the message loop running, as a slow check would leave it.
        void noBlocksFor (int milliseconds)
        {
            runMessages (milliseconds);
            REQUIRE (sync.gateTimerIntervalMs() == 50);
        }
    };
}

TEST_CASE ("review #5: letChangesIn lets changes in however long the gate takes to look" * doctest::should_fail())
{
    for (int attempt = 0; attempt < 20; ++attempt)
    {
        CAPTURE (attempt);
        Stalled stalled;
        REQUIRE (stalled.bus.execute (commands::WriteClip { "clp-lead", "@length 2bar\n" }, claude).ok);
        REQUIRE (stalled.sync.changesWaiting());

        stalled.noBlocksFor (130 + 3 * attempt);
        letChangesIn (stalled.device, stalled.sync);
        checkEditMatches (stalled.sync, stalled.bus);
    }
}

TEST_CASE ("review #5: letEditSettle settles however long the gate takes to look" * doctest::should_fail())
{
    for (int attempt = 0; attempt < 15; ++attempt)
    {
        CAPTURE (attempt);
        // A clip removed while it plays is emptied, and taken out once a block has played so.
        Stalled stalled (commands::RemoveClip { "clp-bass" });
        REQUIRE_FALSE (stalled.sync.endingClips().empty());

        stalled.noBlocksFor (130 + 3 * attempt);
        letEditSettle (stalled.device, stalled.sync);
    }
}
