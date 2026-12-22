// The options a session starts with (session::parseOptions).

#include "common/TemporaryFolder.h"
#include "platform/Platform.h"
#include "session/Options.h"

#include <doctest/doctest.h>

#include <limits>
#include <string>
#include <vector>

using namespace hocket;
using namespace hocket::session;

namespace
{
    std::optional<Options> parse (const std::vector<std::string>& arguments)
    {
        return parseOptions ("song", arguments);
    }
}

TEST_CASE ("options: without any, the last device, 0 dB, and no choice about a recovery copy")
{
    const auto options = parse ({});

    REQUIRE (options);
    CHECK (options->folder == "song");
    CHECK (options->device.driver.empty());
    CHECK (options->device.device.empty());
    CHECK (options->device.sampleRate == 0);
    CHECK (options->device.bufferSize == 0);
    CHECK (options->masterVolume == 0.0);
    CHECK_FALSE (options->watch);
    CHECK (options->user == "user");
    CHECK (options->recovery == storage::RecoveryChoice::none);
    CHECK (options->settingsFolder.empty());
    CHECK (options->error.empty());
}

TEST_CASE ("options: each one, in any order")
{
    const auto options = parse ({ "--watch", "--user", "Lee", "--driver", "ASIO", "--device", "FL Studio ASIO", "--sample-rate", "48000", "--buffer-size", "480",
                                  "--master-volume", "-6dB", "--recover", "--settings-folder", "ünï" });

    REQUIRE (options);
    CHECK (options->watch);
    CHECK (options->user == "Lee");
    CHECK (options->device.driver == "ASIO");
    CHECK (options->device.device == "FL Studio ASIO");
    CHECK (options->device.sampleRate == 48000);
    CHECK (options->device.bufferSize == 480);
    CHECK (options->masterVolume == -6.0);
    CHECK (options->recovery == storage::RecoveryChoice::recover);
    CHECK (options->settingsFolder == "ünï");
    CHECK (options->error.empty());

    CHECK (parse ({ "--discard-recovery" })->recovery == storage::RecoveryChoice::discard);
    CHECK (parse ({ "--master-volume", "-infdB" })->masterVolume == -std::numeric_limits<double>::infinity());
}

TEST_CASE ("options: one that isn't known, or has no value of its kind, is for the usage text")
{
    for (const auto& arguments : std::vector<std::vector<std::string>> { { "--wach" }, { "song2" }, { "--driver" }, { "--device" }, { "--user" }, { "--user", "" },
                                                                         { "--settings-folder" }, { "--settings-folder", "" }, { "--master-volume" },
                                                                         { "--sample-rate", "fast" }, { "--sample-rate", "0" }, { "--buffer-size", "-256" },
                                                                         { "--buffer-size", "256.5" } })
    {
        INFO (arguments.front());
        CHECK_FALSE (parse (arguments));
    }
}

TEST_CASE ("options: a value that's wrong says why, the first one first")
{
    CHECK (parse ({ "--recover", "--discard-recovery" })->error
           == "--recover and --discard-recovery don't go together: --recover plays the recovery copy, --discard-recovery files it with the kept saves and "
              "plays the files as saved. Pick one");
    CHECK (parse ({ "--master-volume", "-12" })->error.starts_with ("--master-volume: '-12' isn't a valid volume: it has no unit"));
    CHECK (parse ({ "--user", "You" })->error.starts_with ("--user: history calls the reader \"you\""));
    CHECK (parse ({ "--user", " Lee" })->error.starts_with ("--user: a name is one line of text"));
    CHECK (parse ({ "--master-volume", "loud", "--user", "You" })->error.starts_with ("--master-volume: "));
}

TEST_CASE ("options: the settings folder is made, in full, and a file in its place is refused")
{
    const testing::TemporaryFolder temporary (testing::unicodeName);
    const auto wanted = temporary.path / pathFromUtf8 ("settings ünï") / pathFromUtf8 ("deeper");
    std::string error;

    CHECK (settingsFolder ("", error).empty());
    CHECK (error.empty());

    CHECK (settingsFolder (utf8FromPath (wanted), error) == wanted);
    CHECK (error.empty());
    CHECK (std::filesystem::is_directory (wanted));
    CHECK (settingsFolder (utf8FromPath (wanted), error) == wanted); // there already

    const auto file = temporary.path / pathFromUtf8 ("a file");
    REQUIRE (platform::writeFileToDisk (file, "text").empty());
    CHECK (settingsFolder (utf8FromPath (file), error).empty());
    CHECK (error == "--settings-folder: '" + utf8FromPath (file) + "' can't be used: it's a file, not a folder");

    error.clear();
    CHECK (settingsFolder (utf8FromPath (file / pathFromUtf8 ("under it")), error).empty());
    CHECK (error.find ("can't be used: it couldn't be made (") != std::string::npos);
}
