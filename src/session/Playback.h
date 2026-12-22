#pragma once

// A live project on the engine: the Edit in step with the bus (EditSync), and
// the drum samplers' kits, which load on the library's own thread, so nothing
// here waits for them unless asked to. Wait until they're loaded before
// playing: --play waits, and a window asks each time its timer ticks.
//
// Let it go before the live project and the output it's on; while kits load,
// that waits for the one being built. Message thread only.

#include "engine/EditSync.h"
#include "engine/kits/KitLibrary.h"
#include "session/AudioOutput.h"
#include "session/Line.h"
#include "session/LiveProject.h"

#include <chrono>
#include <optional>

namespace hocket::session
{
    class Playback
    {
    public:
        // The output must be ready. Builds the Edit, and starts the kits
        // loading, which it says first. Later it says when a user kit in use
        // changes on disk and is loaded again, and what goes wrong that no
        // command's result can.
        Playback (LiveProject& project, AudioOutput& output, Say say);
        ~Playback();

        Playback (const Playback&) = delete;
        Playback& operator= (const Playback&) = delete;

        // Whether the kits in use at the start have loaded, waiting up to
        // `wait` for them. The first time they have, it says which did, and
        // which couldn't be.
        bool kitsLoaded (std::chrono::milliseconds wait = {});

        engine::EditSync& sync() { return *editSync; }
        const engine::EditSync& sync() const { return *editSync; }

    private:
        LiveProject& project;
        Say say;
        engine::KitLibrary kits; // before the EditSync, whose samplers ask it for kits
        std::chrono::steady_clock::time_point loadStarted;
        std::optional<engine::EditSync> editSync;
        bool loaded = false;
    };
}
