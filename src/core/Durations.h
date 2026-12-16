#pragma once

// How long something ran, as a person reads it.

#include <chrono>
#include <string>

namespace hocket
{
    // "45 s", "20 min 31 s", "20 min", "1 h 2 min": seconds are left out from
    // an hour on. For --play's exit report.
    std::string describeRunTime (std::chrono::seconds duration);
}
