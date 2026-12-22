#pragma once

// What a session says to the person, a line (or a few) at a time. The library
// never prints: hocket-headless --play puts information on stdout and problems
// on stderr, and hocket.exe puts both in its log panel (Milestone 2).

#include <functional>
#include <string>

namespace hocket::session
{
    struct Line
    {
        std::string text;
        bool problem = false; // something went wrong, or needs the person
    };

    using Say = std::function<void (const Line&)>;
}
