#pragma once

// The one Hocket running (SPEC §6.3): clients find the API through the token
// file, so only one at a time can serve it. A program takes this first, before
// anything on disk changes, and holds it until it exits, whichever project it
// has open, or none: no other Hocket can then be saving into a project's
// folder, or writing its recovery copy.

#include "api/TokenFile.h"
#include "platform/Platform.h"

#include <filesystem>
#include <optional>
#include <string>

namespace hocket::session
{
    class Instance
    {
    public:
        struct Taken;

        // `tokenFile` is where the API's token file goes (the lock is next to
        // it); a test gives one of its own.
        static Taken take (const std::optional<std::filesystem::path>& tokenFile = api::defaultTokenFilePath());

        const std::filesystem::path& tokenFile() const { return file; }

    private:
        Instance (std::filesystem::path tokenFile, platform::FileLock held);

        std::filesystem::path file;
        platform::FileLock lock;
    };

    struct Instance::Taken
    {
        std::optional<Instance> instance;
        std::string problem; // without one: the other Hocket, running or starting, or no place for the token file
    };
}
