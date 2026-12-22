#include "session/Options.h"

#include "core/Paths.h"
#include "core/commands/CommandBus.h"
#include "core/project/Rules.h"
#include "core/units/Units.h"

#include <charconv>

namespace hocket::session
{
namespace
{
    // A whole number above zero, or nullopt.
    std::optional<int> positiveNumber (const std::string& text)
    {
        int value = 0;
        const auto* end = text.data() + text.size();
        const auto [next, error] = std::from_chars (text.data(), end, value);

        if (error != std::errc() || next != end || value <= 0)
            return {};

        return value;
    }
}

std::string userNameProblem (const std::string& name)
{
    if (! project::isAuthorNameText (name, 64))
        return "--user: a name is one line of text, 1 to 64 bytes, with no space at either end and no control character or invisible one, "
               "like a zero-width space, e.g. \"Lee\"";

    if (commands::isReservedName (name))
        return "--user: history calls the reader \"you\" and everyone else \"others\", so neither can be a name; use your own, e.g. \"Lee\"";

    return {};
}

std::optional<Options> parseOptions (std::string folder, std::span<const std::string> arguments)
{
    Options options { std::move (folder) };

    for (std::size_t i = 0; i < arguments.size(); ++i)
    {
        const auto hasValue = i + 1 < arguments.size();
        const auto number = hasValue ? positiveNumber (arguments[i + 1]) : std::nullopt;

        if (arguments[i] == "--watch")
            options.watch = true;
        else if (arguments[i] == "--recover" || arguments[i] == "--discard-recovery")
        {
            const auto choice = arguments[i] == "--recover" ? storage::RecoveryChoice::recover : storage::RecoveryChoice::discard;

            if (options.recovery != storage::RecoveryChoice::none && options.recovery != choice && options.error.empty())
                options.error = "--recover and --discard-recovery don't go together: --recover plays the recovery copy, --discard-recovery "
                                "files it with the kept saves and plays the files as saved. Pick one";

            options.recovery = choice;
        }
        else if (arguments[i] == "--driver" && hasValue)
            options.device.driver = arguments[++i];
        else if (arguments[i] == "--device" && hasValue)
            options.device.device = arguments[++i];
        else if (arguments[i] == "--sample-rate" && number)
        {
            options.device.sampleRate = *number;
            ++i;
        }
        else if (arguments[i] == "--buffer-size" && number)
        {
            options.device.bufferSize = *number;
            ++i;
        }
        else if (arguments[i] == "--user" && hasValue && ! arguments[i + 1].empty())
            options.user = arguments[++i];
        else if (arguments[i] == "--settings-folder" && hasValue && ! arguments[i + 1].empty())
            options.settingsFolder = arguments[++i];
        else if (arguments[i] == "--master-volume" && hasValue)
        {
            const auto parsed = units::parse (arguments[++i], units::volume());

            if (parsed.value)
                options.masterVolume = *parsed.value;
            else if (options.error.empty())
                options.error = "--master-volume: " + parsed.error;
        }
        else
            return {};
    }

    if (options.error.empty())
        options.error = userNameProblem (options.user);

    return options;
}

std::filesystem::path settingsFolder (const std::string& named, std::string& error)
{
    if (named.empty())
        return {};

    std::error_code problem;
    const auto folder = std::filesystem::absolute (pathFromUtf8 (named), problem);

    if (! problem)
        std::filesystem::create_directories (folder, problem);

    std::error_code ignored;

    if (! std::filesystem::is_directory (folder, ignored))
    {
        error = "--settings-folder: '" + named + "' can't be used: "
              + (std::filesystem::exists (folder, ignored) ? std::string ("it's a file, not a folder") : "it couldn't be made (" + problem.message() + ")");
        return {};
    }

    return folder;
}
}
