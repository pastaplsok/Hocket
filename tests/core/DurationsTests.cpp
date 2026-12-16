#include "core/Durations.h"

#include <doctest/doctest.h>

using namespace std::chrono_literals;

TEST_CASE ("a run time reads as a person would say it: seconds, minutes and seconds, or hours and minutes")
{
    CHECK (hocket::describeRunTime (0s) == "0 s");
    CHECK (hocket::describeRunTime (45s) == "45 s");
    CHECK (hocket::describeRunTime (60s) == "1 min");
    CHECK (hocket::describeRunTime (20min + 31s) == "20 min 31 s");
    CHECK (hocket::describeRunTime (59min + 59s) == "59 min 59 s");
    CHECK (hocket::describeRunTime (1h) == "1 h");
    CHECK (hocket::describeRunTime (1h + 2min + 59s) == "1 h 2 min");
    CHECK (hocket::describeRunTime (26h + 5min) == "26 h 5 min");
    CHECK (hocket::describeRunTime (-3s) == "0 s");
}
