#pragma once

// A watchdog for the stress tests' audio blocks (PROGRESS.md, step 11, part 6).
//
// When a block runs past its budget, it suspends every other thread in the
// process, walks each one's stack and reads its CPU time, resumes them, and
// does it again each millisecond while the block runs. Tracktion's audio
// thread spins while it waits for its pool threads, so the audio thread's CPU
// time can't tell its own work from a pool thread stalled on a node: the other
// threads' stacks can. It also keeps a record of how late its own wake-ups
// were, so a block that ran long while the watchdog, on another thread, lost
// as much time can be told for what it is: the whole machine stalling.
//
// Windows only; elsewhere it watches nothing. For function names in the
// stacks, build with symbols: the vs2026-symbols preset.

#include "StackWalk.h"

#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace hocket::testing
{
    // "block 812 took 6.14 ms, 0.21 ms of it on the audio thread's CPU: it was
    // kept waiting (the OS ran something else, or a lock held it), not working".
    // `held` is how long the watchdog held the threads suspended during the
    // block: it stretches the block's wall time but not its CPU time, so it's
    // taken off before the working-or-waiting verdict, and both are printed.
    std::string lateBlock (int block, double wall, double cpu, double held = 0.0);

    // Whether the watchdog lost about as much time as the block, in the
    // block's span: `lost` is its latest wake-up then (nothing if it has no
    // record of the span), `wallWithoutHeld` the block's time without what the
    // watchdog held.
    std::string stallVerdict (std::optional<double> lost, double wallWithoutHeld);

    // Whether a stack's innermost function is a call that waits or sleeps
    // (NtWaitForSingleObject, NtDelayExecution, NtRemoveIoCompletion, ...).
    bool isWaitCall (std::string_view function);

    class BlockWatchdog
    {
    public:
        struct Options
        {
            double budget = 0.0;      // seconds: a block still running after this is sampled
            int maxBlocks = 0;        // how many blocks there may be
            double maxSeconds = 0.0;  // how long they may take: how much of its wake-ups' record it keeps
            std::chrono::microseconds extraHold {}; // tests only: how much longer to hold the threads at each snapshot
        };

        // Starts watching, on a thread of its own. The thread that makes it is
        // called the message thread in what it reports.
        explicit BlockWatchdog (Options);
        ~BlockWatchdog();

        BlockWatchdog (const BlockWatchdog&) = delete;
        BlockWatchdog& operator= (const BlockWatchdog&) = delete;

        // On the thread that plays the blocks, around each one's work: no
        // locks, no allocation. That thread is called the audio thread.
        void blockStarted (int block) noexcept;
        void blockEnded() noexcept;

        // Stops watching. The rest reads what it saw, after this.
        void stop();

        // How long it held the threads suspended while the block played.
        double heldDuring (int block) const;

        // Its latest wake-up in the block's span; nothing if it has no record of it.
        std::optional<double> lostDuring (int block) const;

        // How many snapshots it took while the block played.
        int snapshotsOf (int block) const;

        // What it saw of a block, to follow the block's line from lateBlock:
        // its stall verdict, then each thread not waiting in a snapshot (and
        // the audio thread whatever it did), with its stacks and whether its
        // CPU time grew, and a count of those that only waited. `wall` is the
        // block's own measure of how long it took. One SymbolNames can serve
        // several blocks: loading the symbols takes a while.
        std::string describe (int block, double wall, const SymbolNames& names) const;

    private:
        struct Impl;
        std::unique_ptr<Impl> impl;
    };
}
