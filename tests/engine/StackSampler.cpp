#include "StackSampler.h"
#include "StackWalk.h"

#ifdef _WIN32

#ifndef NOMINMAX
 #define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <atomic>
#include <map>
#include <sstream>
#include <thread>
#include <vector>

namespace hocket::testing
{
namespace
{
    constexpr int maxFrames = 48;
    using Frames = std::vector<std::uint64_t>;
}

struct StackSampler::Impl
{
    HANDLE target = nullptr;
    std::atomic<bool> running { true };
    std::vector<Frames> samples;
    std::thread sampler;

    explicit Impl (int intervalMs)
    {
        DuplicateHandle (GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &target,
                         THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, 0);
        samples.reserve (1000);

        sampler = std::thread ([this, intervalMs]
        {
            while (running.load())
            {
                std::this_thread::sleep_for (std::chrono::milliseconds (intervalMs));

                if (! running.load() || SuspendThread (target) == static_cast<DWORD> (-1))
                    break;

                // Nothing allocates while it's suspended: it might hold the heap's lock.
                std::array<std::uint64_t, maxFrames> frames {};
                const auto count = walkStack (target, frames.data(), maxFrames);
                ResumeThread (target);

                if (samples.size() < samples.capacity())
                    samples.emplace_back (frames.begin(), frames.begin() + count);
            }
        });
    }

    ~Impl()
    {
        running.store (false);

        if (sampler.joinable())
            sampler.join();

        if (target != nullptr)
            CloseHandle (target);
    }
};

StackSampler::StackSampler (int intervalMs) : impl (std::make_unique<Impl> (intervalMs))
{
}

StackSampler::~StackSampler() = default;

std::string StackSampler::stop()
{
    impl->running.store (false);

    if (impl->sampler.joinable())
        impl->sampler.join();

    const SymbolNames names;
    std::map<Frames, int> counts;

    for (const auto& frames : impl->samples)
        ++counts[frames];

    std::vector<std::pair<int, const Frames*>> byCount;

    for (const auto& [frames, count] : counts)
        byCount.emplace_back (count, &frames);

    std::ranges::sort (byCount, [] (const auto& a, const auto& b) { return a.first > b.first; });

    std::ostringstream text;
    text << impl->samples.size() << " samples of the message thread, " << counts.size() << " distinct stacks"
         << (names.loaded() ? "" : " (no symbols could be loaded)") << ":\n";

    for (const auto& [count, frames] : byCount)
    {
        text << "\n" << count << " sample(s):\n";

        for (const auto address : *frames)
            text << "    " << names.describe (address) << "\n";
    }

    return text.str();
}
}

#else

namespace hocket::testing
{
struct StackSampler::Impl
{
};

StackSampler::StackSampler (int) {}
StackSampler::~StackSampler() = default;

std::string StackSampler::stop()
{
    return "stack sampling is Windows only\n";
}
}

#endif
