#include "BlockWatchdog.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <sstream>

namespace hocket::testing
{
std::string lateBlock (int block, double wall, double cpu, double held)
{
    std::ostringstream text;
    text.precision (3);
    text << "block " << block << " took " << wall * 1000.0 << " ms";

    const auto working = wall - held;

    if (held > 0.0)
        text << " (" << working * 1000.0 << " ms without the " << held * 1000.0 << " ms the watchdog held the threads suspended)";

    if (cpu < 0.0)
        text << (held > 0.0 ? "; " : " (") << "its CPU time couldn't be measured" << (held > 0.0 ? "" : ")");
    else if (cpu < 0.5 * working)
        text << ", " << cpu * 1000.0 << " ms of it on the audio thread's CPU: it was kept waiting (the OS ran something else, or a lock held it), not working";
    else
        text << ", " << cpu * 1000.0 << " ms of it on the audio thread's CPU: it was working, so the work itself was too much";

    return text.str();
}

std::string stallVerdict (std::optional<double> lost, double wallWithoutHeld)
{
    std::ostringstream text;
    text.precision (3);

    if (! lost)
        text << "the watchdog has no record of its own wake-ups in the block's span";
    else if (*lost >= 0.5 * wallWithoutHeld)
        text << "the watchdog, on another thread, lost " << *lost * 1000.0 << " ms in the block's span, at least half the block's "
             << wallWithoutHeld * 1000.0 << " ms: the whole machine stalled, not only the audio thread";
    else
        text << "the watchdog, on another thread, woke on time in the block's span (at most " << *lost * 1000.0
             << " ms late), so it wasn't the whole machine stalling";

    return text.str();
}

bool isWaitCall (std::string_view function)
{
    // The system calls that wait or sleep, as ntdll and win32u export them.
    // Spinning (NtYieldExecution, a pause loop) isn't waiting.
    constexpr std::array prefixes {
        std::string_view ("NtWaitFor"), std::string_view ("ZwWaitFor"),
        std::string_view ("NtDelayExecution"), std::string_view ("ZwDelayExecution"),
        std::string_view ("NtRemoveIoCompletion"), std::string_view ("ZwRemoveIoCompletion"),
        std::string_view ("NtSignalAndWaitForSingleObject"), std::string_view ("ZwSignalAndWaitForSingleObject"),
        std::string_view ("NtUserMsgWaitForMultipleObjectsEx"), std::string_view ("NtUserGetMessage"), std::string_view ("NtUserWaitMessage"),
        std::string_view ("NtReplyWaitReceivePort"), std::string_view ("ZwReplyWaitReceivePort"),
        std::string_view ("NtAlpcSendWaitReceivePort"), std::string_view ("ZwAlpcSendWaitReceivePort"),
    };

    return std::ranges::any_of (prefixes, [function] (std::string_view prefix) { return function.starts_with (prefix); });
}
}

#ifdef _WIN32

#ifndef NOMINMAX
 #define NOMINMAX
#endif
#include <windows.h>
#include <intrin.h>

#include <atomic>
#include <map>
#include <numeric>
#include <thread>
#include <vector>

namespace hocket::testing
{
namespace
{
    using Clock = std::chrono::steady_clock;
    using Ticks = Clock::rep;

    Ticks now()
    {
        return Clock::now().time_since_epoch().count();
    }

    double seconds (Ticks ticks)
    {
        return std::chrono::duration<double> (Clock::duration (ticks)).count();
    }

    Ticks ticks (std::chrono::nanoseconds duration)
    {
        return std::chrono::duration_cast<Clock::duration> (duration).count();
    }

    constexpr int maxThreads = 128;           // more than the tests have: Tracktion's pool, JUCE's, Windows' own
    constexpr int maxFrames = 40;
    constexpr int maxSnapshotsPerBlock = 64;  // a snapshot a millisecond: a block of about 70 ms
    constexpr int maxSnapshots = 256;         // a test's
    constexpr int maxHolds = 1024;
    constexpr int maxEndRecords = 64;
    constexpr auto interval = std::chrono::milliseconds (1);
    constexpr auto refreshInterval = std::chrono::milliseconds (250);

    // Left uninitialised until a snapshot writes it, so the pool's pages are
    // never touched by a test that has no block over budget.
    struct Sample
    {
        DWORD thread;
        bool hasCycles;
        ULONG64 cycles;
        int frameCount;
        std::uint64_t frames[maxFrames];
    };

    constexpr int poolSize = maxSnapshots * maxThreads;

    struct Snapshot
    {
        int block = -1;
        Ticks at = 0;
        int first = 0;   // its samples in the pool, or with endOfBlock its cycles in endCycles
        int count = 0;
        bool endOfBlock = false; // only each thread's CPU time, as the block ended
    };

    struct Hold
    {
        Ticks from = 0, to = 0;
    };

    struct Wake
    {
        Ticks due = 0, woke = 0;
    };

    struct LiveThread
    {
        DWORD id = 0;
        HANDLE handle = nullptr;
    };

    // NtGetNextThread: each of a process's threads in turn, as a handle with
    // the access asked for. Looked up as the program starts.
    using GetNextThread = LONG (NTAPI*) (HANDLE process, HANDLE thread, ACCESS_MASK access, ULONG attributes, ULONG flags, HANDLE* next);

    const auto getNextThread = reinterpret_cast<GetNextThread> (
        reinterpret_cast<void*> (GetProcAddress (GetModuleHandleW (L"ntdll.dll"), "NtGetNextThread")));

    std::string threadDescription (HANDLE thread)
    {
        // GetThreadDescription is Windows 10 1607 on; looked up rather than linked.
        using GetDescription = HRESULT (WINAPI*) (HANDLE, PWSTR*);
        static const auto getDescription = reinterpret_cast<GetDescription> (
            reinterpret_cast<void*> (GetProcAddress (GetModuleHandleW (L"kernel32.dll"), "GetThreadDescription")));

        PWSTR wide = nullptr;

        if (getDescription == nullptr || FAILED (getDescription (thread, &wide)) || wide == nullptr)
            return {};

        std::string text;
        const auto length = WideCharToMultiByte (CP_UTF8, 0, wide, -1, nullptr, 0, nullptr, nullptr);

        if (length > 1)
        {
            text.resize (static_cast<std::size_t> (length));
            WideCharToMultiByte (CP_UTF8, 0, wide, -1, text.data(), length, nullptr, nullptr);
            text.resize (static_cast<std::size_t> (length - 1));
        }

        LocalFree (wide);
        return text;
    }
}

struct BlockWatchdog::Impl
{
    const Options options;
    const Ticks budget;
    const DWORD messageThread = GetCurrentThreadId();
    DWORD self = 0;

    // Written by the audio thread.
    std::atomic<DWORD> audioThread { 0 };
    std::atomic<int> current { -1 };
    std::atomic<Ticks> currentStart { 0 };
    std::unique_ptr<std::atomic<Ticks>[]> starts, ends;

    // The watchdog thread's own, read by the rest once it has stopped.
    std::vector<Wake> wakes; // a ring
    std::size_t wakesWritten = 0;
    std::vector<Hold> holds;
    std::vector<Snapshot> snapshots;
    std::unique_ptr<Sample[]> pool = std::make_unique_for_overwrite<Sample[]> (poolSize); // about 11 MB of address space
    int poolUsed = 0;
    std::vector<std::pair<DWORD, ULONG64>> endCycles;
    std::vector<LiveThread> live;
    std::map<DWORD, std::string> names;
    bool audioThreadListed = false;
    int unlisted = 0; // threads past maxThreads, never sampled
    int sampledBlock = -1;
    bool endRecorded = true;
    int snapshotsOfSampled = 0;
    Ticks lastRefresh = 0;

    // For turning cycle counts into seconds.
    const Ticks startTicks = now();
    const unsigned long long startCycles = __rdtsc();
    double cyclesPerSecond = 0.0;

    HANDLE timer = nullptr;
    std::atomic<bool> running { true };
    std::thread thread;

    explicit Impl (Options o)
        : options (o),
          budget (ticks (std::chrono::duration_cast<std::chrono::nanoseconds> (std::chrono::duration<double> (o.budget)))),
          starts (std::make_unique<std::atomic<Ticks>[]> (static_cast<std::size_t> (std::max (1, o.maxBlocks)))),
          ends (std::make_unique<std::atomic<Ticks>[]> (static_cast<std::size_t> (std::max (1, o.maxBlocks))))
    {
        for (int i = 0; i < std::max (1, o.maxBlocks); ++i)
        {
            starts[static_cast<std::size_t> (i)].store (0);
            ends[static_cast<std::size_t> (i)].store (0);
        }

        // A wake-up a millisecond for as long as the blocks may take, and some.
        wakes.resize (static_cast<std::size_t> (o.maxSeconds * 1000.0) + 4096);
        holds.reserve (maxHolds);
        snapshots.reserve (maxSnapshots + maxEndRecords);
        endCycles.reserve (static_cast<std::size_t> (maxEndRecords * maxThreads));
        live.reserve (maxThreads);

        // A high-resolution timer wakes it within a fraction of a millisecond,
        // whatever the system timer's resolution.
        timer = CreateWaitableTimerExW (nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);

        thread = std::thread ([this] { run(); });
    }

    ~Impl()
    {
        stop();

        for (const auto& t : live)
            CloseHandle (t.handle);

        if (timer != nullptr)
            CloseHandle (timer);
    }

    void stop()
    {
        if (! thread.joinable())
            return;

        running.store (false);
        thread.join();

        const auto elapsed = seconds (now() - startTicks);
        cyclesPerSecond = elapsed > 0.0 ? static_cast<double> (__rdtsc() - startCycles) / elapsed : 0.0;
    }

    //==============================================================================
    void run()
    {
        self = GetCurrentThreadId();
        SetThreadPriority (GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
        refresh();

        auto due = now() + ticks (interval);

        while (running.load())
        {
            waitUntil (due);
            wakes[wakesWritten++ % wakes.size()] = { due, now() };
            look();

            // From when its work is done, so its own work isn't counted as lateness.
            due = now() + ticks (interval);
        }

        if (! endRecorded)
            recordEnd();
    }

    void waitUntil (Ticks due)
    {
        const auto remaining = due - now();

        if (remaining <= 0)
            return;

        if (timer != nullptr)
        {
            LARGE_INTEGER relative {};
            relative.QuadPart = -std::max<LONGLONG> (1, static_cast<LONGLONG> (seconds (remaining) * 1.0e7)); // 100 ns units, relative

            if (SetWaitableTimer (timer, &relative, 0, nullptr, nullptr, FALSE))
            {
                WaitForSingleObject (timer, INFINITE);
                return;
            }
        }

        Sleep (1);
    }

    void look()
    {
        // The block and its start, read so that both are the same block's.
        auto block = current.load (std::memory_order_acquire);
        const auto start = currentStart.load (std::memory_order_acquire);

        if (current.load (std::memory_order_acquire) != block)
            block = -1;

        if (! endRecorded && block != sampledBlock)
            recordEnd();

        // The audio thread may have started since the last look at the list.
        if (block >= 0 && ! audioThreadListed && now() - lastRefresh > ticks (std::chrono::milliseconds (20)))
            refresh();

        if (block >= 0 && now() - start > budget)
        {
            if (block != sampledBlock)
            {
                sampledBlock = block;
                endRecorded = false;
                snapshotsOfSampled = 0;
            }

            if (snapshotsOfSampled < maxSnapshotsPerBlock && static_cast<int> (snapshots.size()) < maxSnapshots)
                snapshot (block);

            return;
        }

        if (now() - lastRefresh > ticks (refreshInterval))
            refresh();
    }

    // The process's threads, kept with their handles. Never while any is
    // suspended: it allocates. NtGetNextThread walks this process's threads
    // only, in tens of microseconds; a toolhelp snapshot lists the whole
    // system's, and took about 20 ms on Lee's laptop, which the watchdog spent
    // not looking at the block.
    void refresh()
    {
        lastRefresh = now();
        constexpr ACCESS_MASK access = THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION;
        std::vector<std::pair<DWORD, HANDLE>> found;

        // Each call takes the last handle as its place in the list; every
        // handle is closed below unless it's kept.
        for (HANDLE previous = nullptr, next = nullptr;
             getNextThread != nullptr && getNextThread (GetCurrentProcess(), previous, access, 0, 0, &next) >= 0;
             previous = next)
            found.emplace_back (GetThreadId (next), next);

        // Gone, or ended (an ID can be reused once its thread has ended).
        std::erase_if (live, [&found] (const LiveThread& t)
        {
            DWORD code = 0;
            const auto gone = std::ranges::none_of (found, [&t] (const auto& f) { return f.first == t.id; })
                           || ! GetExitCodeThread (t.handle, &code) || code != STILL_ACTIVE;

            if (gone)
                CloseHandle (t.handle);

            return gone;
        });

        unlisted = 0;

        for (const auto& [id, handle] : found)
        {
            DWORD code = 0;
            const auto keep = id != self && GetExitCodeThread (handle, &code) && code == STILL_ACTIVE
                           && std::ranges::none_of (live, [id] (const LiveThread& t) { return t.id == id; });

            if (keep && static_cast<int> (live.size()) >= maxThreads)
                ++unlisted;

            if (! keep || static_cast<int> (live.size()) >= maxThreads)
            {
                CloseHandle (handle);
                continue;
            }

            live.push_back ({ id, handle });

            if (! names.contains (id))
                names[id] = threadDescription (handle);
        }

        const auto audio = audioThread.load();
        audioThreadListed = audio != 0 && std::ranges::any_of (live, [audio] (const LiveThread& t) { return t.id == audio; });
    }

    void snapshot (int block)
    {
        if (poolUsed + static_cast<int> (live.size()) > poolSize || static_cast<int> (holds.size()) >= maxHolds)
            return;

        // From here until every thread is resumed: nothing that allocates,
        // logs or takes a lock. A suspended thread may hold any of them.
        std::array<bool, maxThreads> suspended {};
        const auto from = now();

        for (std::size_t i = 0; i < live.size(); ++i)
            suspended[i] = SuspendThread (live[i].handle) != static_cast<DWORD> (-1);

        int count = 0;

        for (std::size_t i = 0; i < live.size(); ++i)
        {
            if (! suspended[i])
                continue;

            auto& sample = pool[static_cast<std::size_t> (poolUsed + count++)];
            sample.thread = live[i].id;
            sample.frameCount = walkStack (live[i].handle, sample.frames, maxFrames);
            sample.hasCycles = QueryThreadCycleTime (live[i].handle, &sample.cycles) != FALSE;
        }

        // The audio thread is suspended, so this can't change under it.
        const auto stillPlaying = current.load (std::memory_order_acquire) == block;

        if (options.extraHold.count() > 0)
            for (const auto until = now() + ticks (options.extraHold); now() < until;) {}

        for (std::size_t i = 0; i < live.size(); ++i)
            if (suspended[i])
                ResumeThread (live[i].handle);

        holds.push_back ({ from, now() });

        // A block that ended as the threads were being suspended: the
        // snapshot is of the time after it. The hold still counts, for any
        // block it overlapped.
        if (stillPlaying)
        {
            snapshots.push_back ({ block, from, poolUsed, count, false });
            poolUsed += count;
            ++snapshotsOfSampled;
        }
    }

    // Each thread's CPU time as the sampled block ended.
    void recordEnd()
    {
        endRecorded = true;

        if (snapshotsOfSampled == 0 || std::ranges::count_if (snapshots, [] (const Snapshot& s) { return s.endOfBlock; }) >= maxEndRecords)
            return;

        const auto first = static_cast<int> (endCycles.size());

        for (const auto& t : live)
            if (ULONG64 cycles = 0; QueryThreadCycleTime (t.handle, &cycles))
                endCycles.emplace_back (t.id, cycles);

        snapshots.push_back ({ sampledBlock, now(), first, static_cast<int> (endCycles.size()) - first, true });
    }

    //==============================================================================
    // The block's span: [start, end), or nothing if it isn't known.
    std::optional<std::pair<Ticks, Ticks>> span (int block) const
    {
        if (block < 0 || block >= options.maxBlocks)
            return {};

        const auto start = starts[static_cast<std::size_t> (block)].load();
        const auto end = ends[static_cast<std::size_t> (block)].load();
        return start != 0 && end >= start ? std::optional (std::pair (start, end)) : std::nullopt;
    }

    double held (int block) const
    {
        const auto s = span (block);

        if (! s)
            return 0.0;

        Ticks total = 0;

        for (const auto& hold : holds)
            total += std::max<Ticks> (0, std::min (hold.to, s->second) - std::max (hold.from, s->first));

        return seconds (total);
    }

    std::optional<double> lost (int block) const
    {
        const auto s = span (block);
        const auto kept = std::min (wakesWritten, wakes.size());

        if (! s || kept == 0)
            return {};

        // The ring's oldest record must be before the block, or part of its span may be missing.
        const auto oldest = wakesWritten - kept;

        if (wakes[oldest % wakes.size()].due > s->first)
            return {};

        std::optional<double> latest;

        for (auto i = oldest; i < wakesWritten; ++i)
        {
            const auto& wake = wakes[i % wakes.size()];

            if (wake.due < s->second && wake.woke > s->first)
                latest = std::max (latest.value_or (0.0), seconds (wake.woke - wake.due));
        }

        return latest;
    }

    std::string label (DWORD id) const
    {
        auto text = id == audioThread.load() ? "the audio thread (thread " + std::to_string (id) + ")"
                  : id == messageThread      ? "the message thread (thread " + std::to_string (id) + ")"
                                             : "thread " + std::to_string (id);

        if (const auto name = names.find (id); name != names.end() && ! name->second.empty())
            text += " \"" + name->second + "\"";

        return text;
    }

    std::string describe (int block, double wall, const SymbolNames& symbols) const
    {
        std::ostringstream text;
        text.precision (3);

        const auto heldSeconds = held (block);
        auto verdict = stallVerdict (lost (block), wall - heldSeconds);
        verdict[0] = static_cast<char> (std::toupper (static_cast<unsigned char> (verdict[0])));
        text << ".\n    " << verdict;

        std::vector<const Snapshot*> taken;
        const Snapshot* end = nullptr;

        for (const auto& s : snapshots)
        {
            if (s.block != block)
                continue;

            if (s.endOfBlock)
                end = &s;
            else
                taken.push_back (&s);
        }

        if (taken.empty())
        {
            text << ". It took no snapshot of the threads: the block ended before it looked, or it had taken all it may";
            return text.str();
        }

        const auto blockStart = span (block) ? span (block)->first : taken.front()->at;
        text << ". It took " << taken.size() << " snapshot" << (taken.size() == 1 ? "" : "s") << " of every thread, the first "
             << seconds (taken.front()->at - blockStart) * 1000.0 << " ms into the block, holding them " << heldSeconds * 1000.0 << " ms in all";

        if (unlisted > 0)
            text << " (" << unlisted << " more threads than it can sample were left out)";

        // Each thread's samples, the audio thread first, then the message thread.
        struct Seen
        {
            std::map<std::vector<std::uint64_t>, int> stacks;
            int notWaiting = 0;
            std::optional<ULONG64> firstCycles, lastCycles;
        };

        std::map<DWORD, Seen> threads;
        std::map<std::uint64_t, bool> waitCalls; // by innermost frame

        const auto waits = [&] (const std::vector<std::uint64_t>& frames)
        {
            if (frames.empty())
                return false;

            auto [at, added] = waitCalls.try_emplace (frames.front(), false);

            if (added)
                at->second = isWaitCall (symbols.function (frames.front()));

            return at->second;
        };

        for (const auto* s : taken)
        {
            for (int i = 0; i < s->count; ++i)
            {
                const auto& sample = pool[static_cast<std::size_t> (s->first + i)];
                auto& seen = threads[sample.thread];
                const std::vector<std::uint64_t> frames (sample.frames, sample.frames + sample.frameCount);
                ++seen.stacks[frames];

                if (! waits (frames))
                    ++seen.notWaiting;

                if (sample.hasCycles)
                {
                    if (! seen.firstCycles)
                        seen.firstCycles = sample.cycles;

                    seen.lastCycles = sample.cycles;
                }
            }
        }

        // How long the threads could have run from the first snapshot to the
        // block's end: the watchdog's holds in that time taken off.
        const auto spanFrom = taken.front()->at;
        const auto spanTo = end != nullptr ? end->at : taken.back()->at;
        Ticks heldInSpan = 0;

        for (const auto& hold : holds)
            heldInSpan += std::max<Ticks> (0, std::min (hold.to, spanTo) - std::max (hold.from, spanFrom));

        const auto watchedSpan = seconds (spanTo - spanFrom - heldInSpan);

        if (end != nullptr)
            for (int i = 0; i < end->count; ++i)
                if (const auto& [id, cycles] = endCycles[static_cast<std::size_t> (end->first + i)]; threads.contains (id))
                    threads[id].lastCycles = cycles;

        std::vector<DWORD> order;

        for (const auto first : { audioThread.load(), messageThread })
            if (threads.contains (first))
                order.push_back (first);

        for (const auto& [id, seen] : threads)
            if (std::ranges::find (order, id) == order.end())
                order.push_back (id);

        int waiting = 0;

        for (const auto id : order)
        {
            const auto& seen = threads.at (id);

            if (id != audioThread.load() && seen.notWaiting == 0)
            {
                ++waiting;
                continue;
            }

            const auto total = std::accumulate (seen.stacks.begin(), seen.stacks.end(), 0, [] (int sum, const auto& s) { return sum + s.second; });
            text << "\n    - " << label (id) << ", not in a wait in " << seen.notWaiting << " of " << total << " snapshots; ";

            if (seen.firstCycles && seen.lastCycles && cyclesPerSecond > 0.0 && watchedSpan > 0.0)
            {
                // Each snapshot itself costs a thread a few microseconds of
                // CPU (reading its registers runs a little kernel code in it),
                // so "barely" is against the span, not zero.
                // Stalled: out of a wait in most snapshots, yet hardly running. One
                // caught once on its way into or out of a wait is only listed.
                const auto grew = static_cast<double> (*seen.lastCycles - *seen.firstCycles) / cyclesPerSecond;
                const auto barely = grew < 0.1 * watchedSpan;

                text << "its CPU time " << (barely ? "barely grew, " : "grew ") << grew * 1000.0 << " ms in the " << watchedSpan * 1000.0
                     << " ms from the first snapshot to the block's end (the watchdog's holds aside)"
                     << (barely && 2 * seen.notWaiting > total ? ": mid-work, but stalled" : "");
            }
            else
            {
                text << "its CPU time couldn't be read";
            }

            // Its stacks, the commonest first, innermost frame first.
            std::vector<std::pair<int, const std::vector<std::uint64_t>*>> stacks;

            for (const auto& [frames, count] : seen.stacks)
                stacks.emplace_back (count, &frames);

            std::ranges::stable_sort (stacks, [] (const auto& a, const auto& b) { return a.first > b.first; });
            constexpr std::size_t shownStacks = 4;

            for (std::size_t i = 0; i < stacks.size() && i < shownStacks; ++i)
            {
                const auto& [count, frames] = stacks[i];
                text << "\n        " << count << " of " << total << " snapshots" << (waits (*frames) ? ", waiting" : "") << ":";

                for (const auto address : *frames)
                    text << "\n            " << symbols.describe (address);

                if (frames->empty())
                    text << "\n            (its stack couldn't be read)";
            }

            if (stacks.size() > shownStacks)
                text << "\n        and " << stacks.size() - shownStacks << " other stacks";
        }

        text << "\n    " << waiting << " other thread" << (waiting == 1 ? " was" : "s were") << " waiting (in a wait or sleep call) in every snapshot";
        return text.str();
    }
};

BlockWatchdog::BlockWatchdog (Options options) : impl (std::make_unique<Impl> (options)) {}
BlockWatchdog::~BlockWatchdog() = default;

void BlockWatchdog::blockStarted (int block) noexcept
{
    const auto at = now();

    if (impl->audioThread.load (std::memory_order_relaxed) == 0)
        impl->audioThread.store (GetCurrentThreadId());

    if (block >= 0 && block < impl->options.maxBlocks)
        impl->starts[static_cast<std::size_t> (block)].store (at, std::memory_order_relaxed);

    impl->currentStart.store (at, std::memory_order_release);
    impl->current.store (block, std::memory_order_release);
}

void BlockWatchdog::blockEnded() noexcept
{
    const auto block = impl->current.load (std::memory_order_relaxed);

    if (block >= 0 && block < impl->options.maxBlocks)
        impl->ends[static_cast<std::size_t> (block)].store (now(), std::memory_order_relaxed);

    impl->current.store (-1, std::memory_order_release);
}

void BlockWatchdog::stop()
{
    impl->stop();
}

double BlockWatchdog::heldDuring (int block) const
{
    return impl->held (block);
}

std::optional<double> BlockWatchdog::lostDuring (int block) const
{
    return impl->lost (block);
}

int BlockWatchdog::snapshotsOf (int block) const
{
    return static_cast<int> (std::ranges::count_if (impl->snapshots, [block] (const Snapshot& s) { return s.block == block && ! s.endOfBlock; }));
}

std::string BlockWatchdog::describe (int block, double wall, const SymbolNames& names) const
{
    return impl->describe (block, wall, names);
}
}

#else

namespace hocket::testing
{
struct BlockWatchdog::Impl
{
};

BlockWatchdog::BlockWatchdog (Options) {}
BlockWatchdog::~BlockWatchdog() = default;
void BlockWatchdog::blockStarted (int) noexcept {}
void BlockWatchdog::blockEnded() noexcept {}
void BlockWatchdog::stop() {}
double BlockWatchdog::heldDuring (int) const { return 0.0; }
std::optional<double> BlockWatchdog::lostDuring (int) const { return {}; }
int BlockWatchdog::snapshotsOf (int) const { return 0; }

std::string BlockWatchdog::describe (int, double wall, const SymbolNames&) const
{
    return ".\n    " + stallVerdict ({}, wall);
}
}

#endif
