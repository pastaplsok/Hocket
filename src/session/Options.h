#pragma once

// The options that start a session: hocket-headless --play's, and hocket.exe's
// until its window has other ways (Milestone 2, steps 8 and 9).

#include "engine/MasterOutput.h"
#include "engine/PlaybackDevice.h"
#include "storage/Recovery.h"

#include <filesystem>
#include <optional>
#include <span>
#include <string>

namespace hocket::session
{
    struct Options
    {
        std::string folder;
        engine::DeviceChoice device; // empty and zero: as last time, or the system default
        double masterVolume = engine::defaultMasterVolume; // dB (SPEC §9)
        bool watch = false;
        std::string user = "user"; // the display name of the person at the DAW (SPEC §3.1)
        storage::RecoveryChoice recovery = storage::RecoveryChoice::none;
        std::string settingsFolder; // for the device settings, in place of %APPDATA%\Hocket; empty: there
        std::string error;          // an option's value that's wrong, and why
    };

    // The options after the project's folder; nullopt if one isn't known, or
    // its value is missing or not of its kind, which the usage text answers.
    std::optional<Options> parseOptions (std::string folder, std::span<const std::string> arguments);

    // The person's name follows the rules for an author's (SPEC §3.1), as an
    // API client's does: one line, at most 64 bytes, and not history's words.
    // What's wrong with it, for --user; empty if nothing is.
    std::string userNameProblem (const std::string& name);

    // The folder --settings-folder names, in full, made if it isn't there;
    // empty without the option, for %APPDATA%\Hocket. Sets `error` if it
    // can't be used.
    std::filesystem::path settingsFolder (const std::string& named, std::string& error);
}
