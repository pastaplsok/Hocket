#include "core/Durations.h"

#include <algorithm>

namespace hocket
{
std::string describeRunTime (std::chrono::seconds duration)
{
    const auto total = std::max<std::chrono::seconds::rep> (0, duration.count());
    const auto hours = total / 3600;
    const auto minutes = total % 3600 / 60;
    const auto seconds = total % 60;

    if (hours > 0)
        return std::to_string (hours) + " h" + (minutes > 0 ? " " + std::to_string (minutes) + " min" : std::string());

    if (minutes > 0)
        return std::to_string (minutes) + " min" + (seconds > 0 ? " " + std::to_string (seconds) + " s" : std::string());

    return std::to_string (seconds) + " s";
}
}
