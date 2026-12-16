#include "StackWalk.h"

#ifdef _WIN32

#ifndef NOMINMAX
 #define NOMINMAX
#endif
#include <windows.h>
#include <dbghelp.h>

#include <sstream>

namespace hocket::testing
{
namespace
{
    // NtQueryInformationThread's ThreadBasicInformation: where a thread's TEB
    // is, and from it the bounds of its stack.
    struct ThreadBasicInformation
    {
        LONG exitStatus;
        void* tebBaseAddress;
        void* clientId[2];
        ULONG_PTR affinityMask;
        LONG priority;
        LONG basePriority;
    };

    using QueryInformationThread = LONG (NTAPI*) (HANDLE, int, void*, ULONG, ULONG*);

    // Looked up as the program starts, not on first use: a function-local
    // static's first use takes a lock, which a suspended thread could hold.
    const auto queryInformationThread = reinterpret_cast<QueryInformationThread> (
        reinterpret_cast<void*> (GetProcAddress (GetModuleHandleW (L"ntdll.dll"), "NtQueryInformationThread")));

    // The thread's stack, from its TEB: [low, high). False if it can't be read.
    bool stackBounds (HANDLE thread, DWORD64& low, DWORD64& high)
    {
        if (queryInformationThread == nullptr)
            return false;

        ThreadBasicInformation information {};

        if (queryInformationThread (thread, 0 /* ThreadBasicInformation */, &information, sizeof (information), nullptr) < 0
            || information.tebBaseAddress == nullptr)
            return false;

        // The TEB starts with an NT_TIB, and it's in this process.
        const auto* tib = static_cast<const NT_TIB*> (information.tebBaseAddress);
        low = reinterpret_cast<DWORD64> (tib->StackLimit);
        high = reinterpret_cast<DWORD64> (tib->StackBase);
        return low < high;
    }

    // One step of unwinding. A frame whose unwind data leads somewhere
    // unreadable ends the walk rather than the process.
    bool unwindStep (DWORD64 imageBase, PRUNTIME_FUNCTION function, CONTEXT& context) noexcept
    {
        __try
        {
            void* handlerData = nullptr;
            DWORD64 establisherFrame = 0;
            RtlVirtualUnwind (UNW_FLAG_NHANDLER, imageBase, context.Rip, function, &context, &handlerData, &establisherFrame, nullptr);
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }
}

int walkStack (void* thread, std::uint64_t* frames, int maxFrames) noexcept
{
    CONTEXT context {};
    context.ContextFlags = CONTEXT_FULL;

    // Also makes sure the suspension has taken hold: SuspendThread doesn't wait.
    if (maxFrames <= 0 || ! GetThreadContext (static_cast<HANDLE> (thread), &context))
        return 0;

    DWORD64 low = 0, high = 0;
    const auto bounded = stackBounds (static_cast<HANDLE> (thread), low, high);
    int count = 0;

    while (count < maxFrames && context.Rip != 0)
    {
        frames[count++] = context.Rip;

        if (! bounded || context.Rsp < low || context.Rsp + sizeof (DWORD64) > high)
            break;

        const auto before = context.Rsp;
        DWORD64 imageBase = 0;

        if (auto* function = RtlLookupFunctionEntry (context.Rip, &imageBase, nullptr); function == nullptr)
        {
            // A leaf function: the return address is at the top of the stack.
            context.Rip = *reinterpret_cast<const DWORD64*> (context.Rsp);
            context.Rsp += sizeof (DWORD64);
        }
        else if (! unwindStep (imageBase, function, context))
        {
            break;
        }

        // Each frame is further up the stack than the one it called.
        if (context.Rsp <= before)
            break;
    }

    return count;
}

SymbolNames::SymbolNames()
{
    // Names come from the PDBs next to the program, and Windows' own exports.
    SymSetOptions (SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES);
    ok = SymInitialize (GetCurrentProcess(), nullptr, TRUE) != FALSE;
}

SymbolNames::~SymbolNames()
{
    if (ok)
        SymCleanup (GetCurrentProcess());
}

std::string SymbolNames::function (std::uint64_t address) const
{
    alignas (SYMBOL_INFO) char buffer[sizeof (SYMBOL_INFO) + MAX_SYM_NAME] {};
    auto* symbol = reinterpret_cast<SYMBOL_INFO*> (buffer);
    symbol->SizeOfStruct = sizeof (SYMBOL_INFO);
    symbol->MaxNameLen = MAX_SYM_NAME;
    DWORD64 displacement = 0;

    return ok && SymFromAddr (GetCurrentProcess(), address, &displacement, symbol) ? std::string (symbol->Name) : std::string();
}

std::string SymbolNames::describe (std::uint64_t address) const
{
    const auto process = GetCurrentProcess();
    std::ostringstream text;

    if (! ok)
    {
        text << "0x" << std::hex << address;
        return text.str();
    }

    IMAGEHLP_MODULE64 module {};
    module.SizeOfStruct = sizeof (module);

    if (SymGetModuleInfo64 (process, address, &module))
        text << module.ModuleName << "!";

    alignas (SYMBOL_INFO) char buffer[sizeof (SYMBOL_INFO) + MAX_SYM_NAME] {};
    auto* symbol = reinterpret_cast<SYMBOL_INFO*> (buffer);
    symbol->SizeOfStruct = sizeof (SYMBOL_INFO);
    symbol->MaxNameLen = MAX_SYM_NAME;
    DWORD64 displacement = 0;

    if (SymFromAddr (process, address, &displacement, symbol))
        text << symbol->Name << "+0x" << std::hex << displacement << std::dec;
    else
        text << "0x" << std::hex << address << std::dec;

    IMAGEHLP_LINE64 line {};
    line.SizeOfStruct = sizeof (line);
    DWORD lineDisplacement = 0;

    if (SymGetLineFromAddr64 (process, address, &lineDisplacement, &line))
        text << "  (" << line.FileName << ":" << line.LineNumber << ")";

    return text.str();
}
}

#else

namespace hocket::testing
{
int walkStack (void*, std::uint64_t*, int) noexcept
{
    return 0;
}

SymbolNames::SymbolNames() = default;
SymbolNames::~SymbolNames() = default;

std::string SymbolNames::describe (std::uint64_t) const
{
    return {};
}

std::string SymbolNames::function (std::uint64_t) const
{
    return {};
}
}

#endif
