#include "session/Instance.h"

#include "core/Paths.h"

namespace hocket::session
{
namespace
{
    // Another Hocket the token file says is running, as a problem; empty if there's none.
    std::string running (const std::filesystem::path& tokenFile)
    {
        const auto other = api::runningInstance (tokenFile);

        if (! other)
            return {};

        return "another Hocket is already running (" + other->program + ", process " + std::to_string (other->processId) + ", API on port "
             + std::to_string (other->port) + "); stop it first";
    }
}

Instance::Instance (std::filesystem::path tokenFile, platform::FileLock held)
    : file (std::move (tokenFile)), lock (std::move (held))
{
}

Instance::Taken Instance::take (const std::optional<std::filesystem::path>& tokenFile)
{
    if (! tokenFile)
        return { {}, "can't find the folder for the API's token file (%LOCALAPPDATA% on Windows)" };

    std::error_code ignored;
    std::filesystem::create_directories (tokenFile->parent_path(), ignored);
    const auto lockFile = api::instanceLockFile (*tokenFile);
    auto held = platform::FileLock::acquire (lockFile);
    auto other = running (*tokenFile);

    if (! held)
        return { {}, other.empty() ? "another Hocket is starting (it holds " + utf8FromPath (lockFile) + "); stop it first" : other };

    // A Hocket without the lock (an older build) still writes the token file.
    if (! other.empty())
        return { {}, other };

    return { Instance (*tokenFile, std::move (*held)), {} };
}
}
