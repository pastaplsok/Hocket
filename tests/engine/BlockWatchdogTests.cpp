// The stress tests' watchdog for slow blocks (BlockWatchdog.h): its verdicts,
// and what it sees of real threads while a block runs long.

#include "BlockWatchdog.h"

#include "platform/Platform.h"

#include <doctest/doctest.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

#ifdef _WIN32
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #include <windows.h>
#endif

using namespace hocket;
using namespace hocket::testing;
using namespace std::chrono_literals;

TEST_CASE ("the watchdog's verdicts: what it held is taken off a block's wall time before working-or-waiting, with both printed")
{
    // 3.5 ms of CPU in 10 ms looks like waiting; but 6 ms of the 10 were the
    // watchdog holding the threads, so it was 3.5 of 4: working.
    CHECK (lateBlock (3, 0.010, 0.0035) == "block 3 took 10 ms, 3.5 ms of it on the audio thread's CPU: it was kept waiting (the OS ran something else, or a lock held it), not working");
    CHECK (lateBlock (3, 0.010, 0.0035, 0.006)
           == "block 3 took 10 ms (4 ms without the 6 ms the watchdog held the threads suspended), 3.5 ms of it on the audio thread's CPU: it was working, so the work itself was too much");
    CHECK (lateBlock (3, 0.010, 0.001, 0.006)
           == "block 3 took 10 ms (4 ms without the 6 ms the watchdog held the threads suspended), 1 ms of it on the audio thread's CPU: it was kept waiting (the OS ran something else, or a lock held it), not working");
    CHECK (lateBlock (4, 0.007, -1.0, 0.002) == "block 4 took 7 ms (5 ms without the 2 ms the watchdog held the threads suspended); its CPU time couldn't be measured");
    CHECK (lateBlock (4, 0.007, -1.0) == "block 4 took 7 ms (its CPU time couldn't be measured)");
}

TEST_CASE ("the watchdog's verdicts: it says the machine stalled when it lost at least half the block's time itself")
{
    CHECK (stallVerdict (0.031, 0.0347) == "the watchdog, on another thread, lost 31 ms in the block's span, at least half the block's 34.7 ms: the whole machine stalled, not only the audio thread");
    CHECK (stallVerdict (0.0174, 0.0347) == "the watchdog, on another thread, lost 17.4 ms in the block's span, at least half the block's 34.7 ms: the whole machine stalled, not only the audio thread");
    CHECK (stallVerdict (0.0004, 0.0347) == "the watchdog, on another thread, woke on time in the block's span (at most 0.4 ms late), so it wasn't the whole machine stalling");
    CHECK (stallVerdict ({}, 0.0347) == "the watchdog has no record of its own wake-ups in the block's span");
}

TEST_CASE ("the watchdog's verdicts: which innermost functions wait or sleep")
{
    for (const auto* waiting : { "NtWaitForSingleObject", "NtWaitForMultipleObjects", "NtWaitForAlertByThreadId", "ZwWaitForWorkViaWorkerFactory",
                                 "NtDelayExecution", "NtRemoveIoCompletion", "NtUserMsgWaitForMultipleObjectsEx", "NtAlpcSendWaitReceivePort" })
    {
        CAPTURE (std::string (waiting));
        CHECK (isWaitCall (waiting));
    }

    for (const auto* working : { "NtYieldExecution", "tracktion::graph::LockFreeMultiThreadedNodePlayer::process", "RtlQueryPerformanceCounter", "" })
    {
        CAPTURE (std::string (working));
        CHECK_FALSE (isWaitCall (working));
    }
}

#ifdef _WIN32

namespace
{
    using Clock = std::chrono::steady_clock;

    struct Played
    {
        double wall = 0.0; // seconds
        double cpu = 0.0;
        DWORD thread = 0;
    };

    // Plays one "block" on a thread of its own, as the stress harness's audio
    // thread does: the watchdog told around the work, its wall and CPU times measured.
    Played play (BlockWatchdog& watchdog, int block, const std::function<void()>& work)
    {
        Played played;

        std::thread audio ([&]
        {
            played.thread = GetCurrentThreadId();
            const auto cpuBefore = platform::currentThreadCpuSeconds();
            watchdog.blockStarted (block);
            const auto before = Clock::now();
            work();
            played.wall = std::chrono::duration<double> (Clock::now() - before).count();
            watchdog.blockEnded();
            const auto cpuAfter = platform::currentThreadCpuSeconds();
            played.cpu = cpuBefore && cpuAfter ? *cpuAfter - *cpuBefore : -1.0;
        });

        audio.join();
        return played;
    }

    void spinFor (std::chrono::milliseconds duration)
    {
        for (const auto until = Clock::now() + duration; Clock::now() < until;) {}
    }

    bool lists (const std::string& seen, DWORD thread)
    {
        const auto label = "- thread " + std::to_string (thread);
        return seen.find (label + ",") != std::string::npos || seen.find (label + " \"") != std::string::npos;
    }

    BlockWatchdog::Options options (double budget, std::chrono::microseconds extraHold = {})
    {
        return { budget, 4, 5.0, extraHold };
    }
}

TEST_CASE ("the watchdog: a block working past its budget has every thread sampled while it runs, the audio thread among them, its CPU time growing")
{
    (void) platform::currentThreadCpuSeconds(); // its first call's measuring, out of the way

    BlockWatchdog watchdog (options (0.005));
    std::this_thread::sleep_for (20ms);
    const auto played = play (watchdog, 0, [] { spinFor (30ms); });
    watchdog.stop();

    const SymbolNames names;
    const auto seen = watchdog.describe (0, played.wall, names);
    MESSAGE (lateBlock (0, played.wall, played.cpu, watchdog.heldDuring (0)) << seen);

    CHECK (watchdog.snapshotsOf (0) >= 5);
    CHECK (watchdog.heldDuring (0) > 0.0);
    CHECK (watchdog.heldDuring (0) < played.wall);
    CHECK (watchdog.lostDuring (0).has_value());
    CHECK (seen.find ("snapshots of every thread, the first ") != std::string::npos);
    CHECK (seen.find ("- the audio thread (thread " + std::to_string (played.thread) + "), not in a wait in ") != std::string::npos);
    const auto audioLine = seen.substr (seen.find ("- the audio thread"));
    CHECK (audioLine.find ("its CPU time grew ") < audioLine.find ('\n'));
    CHECK (seen.find ("in every snapshot") != std::string::npos);
}

TEST_CASE ("the watchdog: a block that sleeps has the audio thread listed though it waits, and a thread that only waits counted, not listed")
{
    std::mutex mutex;
    std::condition_variable released;
    bool release = false;
    std::atomic<DWORD> waiterId { 0 };

    std::thread waiter ([&]
    {
        waiterId.store (GetCurrentThreadId());
        std::unique_lock lock (mutex);
        released.wait (lock, [&release] { return release; });
    });

    while (waiterId.load() == 0)
        std::this_thread::yield();

    BlockWatchdog watchdog (options (0.005));
    std::this_thread::sleep_for (20ms);
    const auto played = play (watchdog, 0, [] { std::this_thread::sleep_for (30ms); });

    {
        const std::scoped_lock lock (mutex);
        release = true;
    }

    released.notify_all();
    waiter.join();
    watchdog.stop();

    const SymbolNames names;
    const auto seen = watchdog.describe (0, played.wall, names);
    MESSAGE (lateBlock (0, played.wall, played.cpu, watchdog.heldDuring (0)) << seen);

    // Listed though it waits: its commonest stack is the sleep. Now and then a
    // snapshot catches it just back from the sleep's system call (in
    // RtlDelayExecution, 1 of 16 in one run of 23); it isn't stalled for that.
    REQUIRE (watchdog.snapshotsOf (0) >= 5);
    const auto audioLine = seen.find ("- the audio thread (thread " + std::to_string (played.thread) + "), not in a wait in ");
    REQUIRE (audioLine != std::string::npos);
    const auto audio = seen.substr (audioLine);
    CHECK (audio.find ("its CPU time barely grew, ") < audio.find ('\n'));
    const auto commonestStack = audio.substr (audio.find ('\n') + 1); // "        15 of 15 snapshots, waiting:" and the frames
    CHECK (commonestStack.substr (0, commonestStack.find ('\n')).ends_with (", waiting:"));
    CHECK (seen.find ("mid-work, but stalled") == std::string::npos);
    CHECK_FALSE (lists (seen, waiterId.load()));
    CHECK (seen.find ("waiting (in a wait or sleep call) in every snapshot") != std::string::npos);
}

TEST_CASE ("the watchdog: a thread stalled part-way through its work, in no wait and using no CPU, is listed as stalled")
{
    // A worker suspended mid-loop stands for a pool thread stalled on a node:
    // it isn't waiting, but it isn't getting anything done either.
    std::atomic<bool> stop { false };
    std::atomic<DWORD> workerId { 0 };

    std::thread worker ([&]
    {
        workerId.store (GetCurrentThreadId());

        while (! stop.load()) {}
    });

    while (workerId.load() == 0)
        std::this_thread::yield();

    const auto handle = OpenThread (THREAD_SUSPEND_RESUME, FALSE, workerId.load());
    REQUIRE (handle != nullptr);
    REQUIRE (SuspendThread (handle) != static_cast<DWORD> (-1));

    BlockWatchdog watchdog (options (0.005));
    std::this_thread::sleep_for (20ms);
    const auto played = play (watchdog, 0, [] { std::this_thread::sleep_for (30ms); });

    ResumeThread (handle);
    CloseHandle (handle);
    stop.store (true);
    worker.join();
    watchdog.stop();

    const SymbolNames names;
    const auto seen = watchdog.describe (0, played.wall, names);
    MESSAGE (lateBlock (0, played.wall, played.cpu, watchdog.heldDuring (0)) << seen);

    REQUIRE (watchdog.snapshotsOf (0) >= 5);
    REQUIRE (lists (seen, workerId.load()));
    const auto line = seen.substr (seen.find ("- thread " + std::to_string (workerId.load())));
    CHECK (line.find ("its CPU time barely grew, ") < line.find ('\n'));
    CHECK (line.substr (0, line.find ('\n')).ends_with (" from the first snapshot to the block's end (the watchdog's holds aside): mid-work, but stalled"));
}

TEST_CASE ("the watchdog: holding the threads doesn't change the verdict: a working block held 3 ms a snapshot is still called working")
{
    (void) platform::currentThreadCpuSeconds();

    REQUIRE (platform::currentThreadCpuSeconds().has_value());

    // The block works for 15 ms of CPU. Past its budget, the watchdog holds it
    // 3 ms or more a snapshot, so most of its wall time is the watchdog's. That
    // needs the watchdog to get its turns: in one of 20 overnight runs it took
    // only one snapshot, and the block itself lost 6 ms it wasn't held (the
    // machine pausing, most likely), so a try with fewer than 5 is shown and
    // made again, up to 3 times. The checks are the same whichever try it is.
    Played played;
    double held = 0.0;

    for (int attempt = 1; attempt <= 3; ++attempt)
    {
        BlockWatchdog watchdog (options (0.005, 3000us));
        std::this_thread::sleep_for (20ms);

        played = play (watchdog, 0, []
        {
            const auto start = platform::currentThreadCpuSeconds();

            for (auto now = start; now && *now - *start < 0.015; now = platform::currentThreadCpuSeconds()) {}
        });

        watchdog.stop();
        held = watchdog.heldDuring (0);
        MESSAGE ("try " << attempt << ": wall " << played.wall * 1000.0 << " ms, CPU " << played.cpu * 1000.0 << " ms, held " << held * 1000.0
                        << " ms in " << watchdog.snapshotsOf (0) << " snapshots");

        if (watchdog.snapshotsOf (0) >= 5)
            break;

        const SymbolNames names;
        MESSAGE ("too few snapshots to show the hold's effect; what the watchdog saw: " << watchdog.describe (0, played.wall, names));
    }

    // Without taking it off, the held time alone would make it look like waiting.
    REQUIRE (played.cpu < 0.5 * played.wall);
    CHECK (lateBlock (0, played.wall, played.cpu).find ("it was kept waiting") != std::string::npos);
    CHECK (lateBlock (0, played.wall, played.cpu, held).find ("it was working") != std::string::npos);
    CHECK (lateBlock (0, played.wall, played.cpu, held).find (" ms the watchdog held the threads suspended)") != std::string::npos);
}

TEST_CASE ("the watchdog: blocks within their budget are never sampled, and nothing is held")
{
    BlockWatchdog watchdog (options (0.020));
    std::this_thread::sleep_for (20ms);
    std::vector<Played> played;

    for (int block = 0; block < 3; ++block)
        played.push_back (play (watchdog, block, [] { spinFor (2ms); }));

    watchdog.stop();
    const SymbolNames names;

    for (int block = 0; block < 3; ++block)
    {
        CAPTURE (block);
        CHECK (watchdog.snapshotsOf (block) == 0);
        CHECK (watchdog.heldDuring (block) == 0.0);
        CHECK (watchdog.lostDuring (block).has_value());
        CHECK (watchdog.describe (block, played[static_cast<std::size_t> (block)].wall, names).find ("It took no snapshot of the threads") != std::string::npos);
    }
}

#endif
