#pragma once

// Walking a suspended thread's stack, and naming what's on it: shared by
// StackSampler and BlockWatchdog. Windows only; elsewhere nothing is walked.

#include <cstdint>
#include <string>

namespace hocket::testing
{
    // Walks the stack of a thread that's suspended (`thread` is its handle, with
    // THREAD_GET_CONTEXT and THREAD_QUERY_INFORMATION), innermost frame first,
    // into `frames`, returning how many it wrote. It allocates nothing, takes no
    // lock a suspended thread could hold (barring the loader's, while a DLL loads),
    // and reads only within the thread's stack, so it's safe while any other
    // thread of the process is suspended.
    int walkStack (void* thread, std::uint64_t* frames, int maxFrames) noexcept;

    // Names code addresses with dbghelp: "module!function+0x1c  (file:line)".
    // Not thread-safe (dbghelp isn't): one at a time, after sampling.
    class SymbolNames
    {
    public:
        SymbolNames();
        ~SymbolNames();

        SymbolNames (const SymbolNames&) = delete;
        SymbolNames& operator= (const SymbolNames&) = delete;

        bool loaded() const { return ok; }

        std::string describe (std::uint64_t address) const;

        // Just the function's name, or empty if it has none.
        std::string function (std::uint64_t address) const;

    private:
        bool ok = false;
    };
}
