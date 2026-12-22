// hocket-headless: the Milestone 0 command-line host (SPEC §10.0).
//
// It can check a project folder, list audio devices, and play a project on a
// loop. While it plays, it serves the WebSocket API that MCP clients reach
// through hocket-mcp (SPEC §6.3).

#include "Console.h"

#include "api/Protocol.h"
#include "core/Durations.h"
#include "core/Paths.h"
#include "core/commands/CommandBus.h"
#include "core/kits/KitCatalog.h"
#include "core/project/Project.h"
#include "engine/MasterOutput.h"
#include "engine/PlaybackDevice.h"
#include "platform/Platform.h"
#include "session/ApiService.h"
#include "session/AudioOutput.h"
#include "session/Instance.h"
#include "session/LiveProject.h"
#include "session/OpenedProject.h"
#include "session/Options.h"
#include "session/Playback.h"
#include "session/Upkeep.h"
#include "storage/ProjectFolder.h"
#include "storage/SaveKeys.h"

#include <tracktion_engine/tracktion_engine.h>

#include <chrono>
#include <filesystem>
#include <iostream>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace
{
    // Listing devices must not open one, so Tracktion's device manager isn't
    // initialised on startup.
    struct ListDevicesBehaviour final : tracktion::EngineBehaviour
    {
        bool autoInitialiseDeviceManager() override { return false; }
    };

    void printUsage (std::ostream& out)
    {
        out << "usage: hocket-headless --check <project-folder>   validate a project; errors go to stderr\n"
               "       hocket-headless --new <project-folder> [--user <name>]\n"
               "                                                  make an empty project (120 BPM, 4/4, no tracks)\n"
               "                                                  in a new or empty folder\n"
               "       hocket-headless --play <project-folder> [--driver <type>] [--device <name>]\n"
               "                       [--sample-rate <Hz>] [--buffer-size <samples>] [--master-volume <dB>]\n"
               "                       [--watch] [--user <name>] [--recover | --discard-recovery]\n"
               "                       [--settings-folder <folder>]\n"
               "                                                  play the project on a loop until Ctrl+C\n"
               "       hocket-headless --list-devices [--driver <type>] [--device <name>]\n"
               "                                                  list audio devices by driver type; for a driver\n"
               "                                                  or device named, also the sample rates and\n"
               "                                                  buffer sizes it offers\n"
               "       hocket-headless --version                  print version numbers\n"
               "\n"
               "While --play plays, AI clients can work on the project through its API on 127.0.0.1;\n"
               "the port and token are in %LOCALAPPDATA%\\Hocket\\api.json until it stops.\n"
               "\n"
               "--play options:\n"
               "  --driver <type>           a driver type as --list-devices prints it, e.g. ASIO\n"
               "  --device <name>           an output device as --list-devices prints it, e.g. \"ASIO4ALL v2\"\n"
               "                            Without these, it plays on the device used last time, or the\n"
               "                            system default. --device alone picks the first driver listing it.\n"
               "  --sample-rate <Hz>        e.g. 48000, and\n"
               "  --buffer-size <samples>   e.g. 256: values the device offers (--list-devices --device <name>\n"
               "                            lists them). Without these, it keeps the device's last ones.\n"
               "                            The device, sample rate and buffer size are kept for the next run.\n"
               "  --master-volume <dB>      the level of everything it plays, written like a track's volume:\n"
               "                            e.g. -6dB, -infdB (silence). Default 0dB, as the project mixes it.\n"
               "                            Some drivers bypass the Windows volume slider: turn the device down first.\n"
               "                            Not kept. At Ctrl+C it prints the peak output level.\n"
               "  --watch                   when project.json or a clip's .notes file is saved outside Hocket,\n"
               "                            play the change: it's sent as your command (a write_clip, or one\n"
               "                            replacing the project), so it can be undone like any other edit\n"
               "  --user <name>             your name in the history and in messages to AI clients, e.g. \"was\n"
               "                            made by Lee, not Claude\". Default: user\n"
               "  --recover                 play the recovery copy an earlier session left, with changes it\n"
               "                            never saved: they come in as one history entry, unsaved, which\n"
               "                            undo takes back. Without this or --discard-recovery, --play won't\n"
               "                            play a project that has one\n"
               "  --discard-recovery        play the files as saved, filing that recovery copy with the project's\n"
               "                            kept saves, so revert can still bring it back\n"
               "  --settings-folder <folder>  keep the device, sample rate and buffer size for the next run in\n"
               "                            this folder, made if need be, not in %APPDATA%\\Hocket. The API's\n"
               "                            token file and the recovery copies stay where they are\n"
               "\n"
               "\n"
               "Keys while --play plays:\n"
               "  S                         save the project, as --user. A save never overwrites files changed\n"
               "                            outside Hocket: it says which, and offers O\n"
               "  O                         straight after S was refused for files changed outside Hocket:\n"
               "                            save over them, keeping what's on disk as a kept save first\n"
               "\n"
               "A few seconds after changes stop, --play writes the project to a recovery copy in\n"
               "%LOCALAPPDATA%\\Hocket\\Recovery, so a crash loses nothing. It's removed once nothing is unsaved.\n";
    }

    // --play's lines: information on stdout, problems on stderr.
    void print (const hocket::session::Line& line)
    {
        (line.problem ? std::cerr : std::cout) << line.text << std::endl;
    }

    int checkProject (const std::string& folder)
    {
        const auto result = hocket::project::load (hocket::pathFromUtf8 (folder));

        for (const auto& error : result.errors)
            std::cerr << hocket::project::formatDiagnostic (error) << "\n";

        // It changes nothing, so it only says so; --play finishes it, or
        // says why it can't (SPEC §4.5).
        if (const auto note = hocket::storage::describeInterruptedSave (hocket::pathFromUtf8 (folder)); ! note.empty())
            std::cerr << note << "\n";

        if (! result.project)
            return 1;

        const auto& project = *result.project;
        std::size_t clipCount = 0;

        for (const auto& track : project.tracks)
            clipCount += track.clips.size();

        std::cout << "OK: " << project.tempo << " BPM, " << project.meter.text() << ", "
                  << project.tracks.size() << (project.tracks.size() == 1 ? " track, " : " tracks, ")
                  << clipCount << (clipCount == 1 ? " clip" : " clips");

        if (const auto files = project.notesFiles.size(); files < clipCount)
            std::cout << " in " << files << (files == 1 ? " file" : " files") << ", as linked clips share them";

        std::cout << "\n";

        auto kits = hocket::session::Places::ofThisMachine().installedKits();

        for (const auto& line : hocket::session::silentTracks (project, kits))
            std::cerr << line << "\n";

        return 0;
    }

    struct NewOptions
    {
        std::string folder;
        std::string user = "user";
    };

    std::optional<NewOptions> parseNewOptions (const std::vector<std::string>& arguments)
    {
        if (arguments.size() < 3 || arguments[1] != "--new")
            return {};

        NewOptions options { arguments[2] };

        for (std::size_t i = 3; i < arguments.size(); ++i)
        {
            if (arguments[i] == "--user" && i + 1 < arguments.size() && ! arguments[i + 1].empty())
                options.user = arguments[++i];
            else
                return {};
        }

        return options;
    }

    int newProject (const NewOptions& options)
    {
        const auto folder = hocket::pathFromUtf8 (options.folder);

        if (const auto problem = hocket::session::userNameProblem (options.user); ! problem.empty())
        {
            std::cerr << problem << "\n";
            return 1;
        }

        if (const auto error = hocket::storage::createProject (folder, { options.user }); ! error.empty())
        {
            std::cerr << error << "\n";
            return 1;
        }

        std::error_code error;
        const auto absolute = std::filesystem::absolute (folder, error);
        std::cout << "Made an empty project in " << hocket::utf8FromPath (error ? folder : absolute)
                  << ": 120 BPM, 4/4, no tracks. --play plays it, and serves the API to build it with.\n";
        return 0;
    }

    struct ListOptions
    {
        std::string driver; // empty: every driver
        std::string device; // empty: every device
    };

    std::optional<ListOptions> parseListOptions (const std::vector<std::string>& arguments)
    {
        if (arguments.size() < 2 || arguments[1] != "--list-devices")
            return {};

        ListOptions options;

        for (std::size_t i = 2; i < arguments.size(); ++i)
        {
            const auto hasValue = i + 1 < arguments.size();

            if (arguments[i] == "--driver" && hasValue)
                options.driver = arguments[++i];
            else if (arguments[i] == "--device" && hasValue)
                options.device = arguments[++i];
            else
                return {};
        }

        return options;
    }

    int listDevices (const ListOptions& options)
    {
        tracktion::Engine engine { "Hocket", nullptr, std::make_unique<ListDevicesBehaviour>() };
        const auto list = hocket::engine::listDevices (engine.getDeviceManager().deviceManager, options.driver, options.device);

        if (! list.error.empty())
        {
            std::cerr << list.error << "\n";
            return 1;
        }

        std::cout << list.text;
        return 0;
    }

    //==============================================================================
    std::optional<hocket::session::Options> parsePlayOptions (const std::vector<std::string>& arguments)
    {
        if (arguments.size() < 3 || arguments[1] != "--play")
            return {};

        return hocket::session::parseOptions (arguments[2], std::span (arguments).subspan (3));
    }

    int playProject (const hocket::session::Options& options)
    {
        if (! options.error.empty())
        {
            std::cerr << options.error << "\n";
            return 1;
        }

        std::string settingsProblem;
        const auto settings = hocket::session::settingsFolder (options.settingsFolder, settingsProblem);

        if (! settingsProblem.empty())
        {
            std::cerr << settingsProblem << "\n";
            return 1;
        }

        // Held until --play ends, and taken before anything on disk changes.
        const auto instance = hocket::session::Instance::take();

        if (! instance.instance)
        {
            std::cerr << instance.problem << "\n";
            return 1;
        }

        // Stops here, before the device is opened, if the folder's files don't
        // load, or it has a recovery copy and no --recover or --discard-recovery.
        const auto opening = hocket::session::openProject (hocket::pathFromUtf8 (options.folder), options.recovery,
                                                           hocket::session::Places::ofThisMachine(), print);

        if (opening.opened == nullptr)
            return 1;

        // From here on, Ctrl+C (or Ctrl+Break, or closing the window) stops
        // --play cleanly. Before play starts, that's at the next place it can
        // stop: once the device has opened, or while the kits load, closing
        // the device on the way out (step 8).
        hocket::catchInterrupts();

        const auto stoppedBeforePlaying = [] (std::string_view when)
        {
            if (! hocket::interruptRequested())
                return false;

            std::cout << "stopped before playing" << when << std::endl;
            return true;
        };

        // The device named, or the one used last time, or the system default,
        // said before it's opened, so a driver that hangs there shows where.
        // Opening it can't be interrupted.
        hocket::session::AudioOutput output (settings);

        if (const auto problem = output.choose (options.device, print); ! problem.empty())
        {
            std::cerr << problem << "\n";
            return 1;
        }

        if (const auto problem = output.open(); ! problem.empty())
        {
            std::cerr << problem << "\n";
            return 1;
        }

        output.settle();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (hocket::session::AudioOutput::settlingMs);
        output.ready (options.masterVolume, print);

        if (stoppedBeforePlaying (""))
            return 0;

        // The bus, --recover's changes and the recovery copy. Ending, it says
        // what became of unsaved changes, once all below it has gone.
        const auto started = hocket::session::LiveProject::start (*opening.opened, { options.user }, print);

        if (started.project == nullptr)
        {
            std::cerr << started.problem << "\n";
            return 1;
        }

        // The Edit, and its kits: play waits for them.
        hocket::session::Playback playback (*started.project, output, print);

        while (! playback.kitsLoaded (std::chrono::milliseconds (20)))
            if (stoppedBeforePlaying (", while the kits were loading"))
                return 0; // the library lets the kit it's building finish, then drops it

        if (stoppedBeforePlaying (""))
            return 0;

        auto& bus = started.project->bus();
        const auto& localUser = started.project->person();
        const auto api = hocket::session::ApiService::start (bus, *instance.instance, options.user, "hocket-headless", print);

        if (api.api == nullptr)
        {
            std::cerr << api.problem << "\n";
            return 1;
        }

        const auto played = bus.execute (hocket::commands::Play {}, localUser);

        if (! played.ok)
        {
            std::cerr << played.message << "\n";
            return 1;
        }

        std::cout << played.message << (options.watch ? "; saving project.json or a clip file outside Hocket plays the change" : "") << ". "
                  << hocket::storage::SaveKeys::hint << "; Ctrl+C to stop." << std::endl;

        const auto& master = output.master();

        // For the exit report's "ran 20 min 31 s": from when playback first started.
        const auto playStarted = std::chrono::steady_clock::now();

        {
            hocket::storage::SaveKeys saveKeys (bus, localUser);

            const auto ending = []
            {
                if (! hocket::interruptRequested())
                    return false;

                juce::MessageManager::getInstance()->stopDispatchLoop();
                return true;
            };

            const auto keys = [&saveKeys]
            {
                for (const auto key : hocket::typedKeys())
                    if (const auto said = saveKeys.press (key))
                        std::cout << *said << std::endl;
            };

            const hocket::session::Upkeep upkeep (*started.project, playback, output, *api.api, options.watch,
                                                  { ending, keys, "An API client's transport play starts it again; Ctrl+C quits.",
                                                    "an API client's transport stop and play may get it going; Ctrl+C quits." },
                                                  print);
            juce::MessageManager::getInstance()->runDispatchLoop();
        }

        std::cout << bus.execute (hocket::commands::Stop {}, localUser).message << "; " << output.device().xrunReport() << "; "
                  << hocket::engine::describePeak (master.peak()) << "; ran "
                  << hocket::describeRunTime (std::chrono::duration_cast<std::chrono::seconds> (std::chrono::steady_clock::now() - playStarted))
                  << std::endl;

        if (const auto warning = hocket::engine::clippingWarning (master.peak(), master.clippedSamples(), master.volume()); ! warning.empty())
            std::cerr << warning << "\n";

        return 0;
    }

    int printVersion()
    {
        std::cout << "hocket-headless " << HOCKET_VERSION << " (API build " << hocket::api::buildFingerprint() << ")\n"
                  << "Tracktion Engine " << HOCKET_TRACKTION_VERSION << "\n"
                  << juce::SystemStats::getJUCEVersion().toStdString() << "\n";
        return 0;
    }
}

int main (int argc, char* argv[])
{
    hocket::initialiseConsole();
    const auto arguments = hocket::platform::utf8Arguments (argc, argv);

    // Tracktion needs JUCE's message manager, even without a GUI.
    juce::ScopedJuceInitialiser_GUI juceInitialiser;

    // Say what went wrong rather than end with no message (e.g. if Tracktion
    // can't create the Edit). Exceptions in the message loop's callbacks are
    // caught where they run (session::Upkeep, the API's Handler and Server).
    try
    {
        if (arguments.size() == 2 && arguments[1] == "--version")
            return printVersion();

        if (const auto options = parseListOptions (arguments))
            return listDevices (*options);

        if (arguments.size() == 3 && arguments[1] == "--check")
            return checkProject (arguments[2]);

        if (const auto options = parseNewOptions (arguments))
            return newProject (*options);

        if (const auto options = parsePlayOptions (arguments))
            return playProject (*options);
    }
    catch (const std::exception& error)
    {
        std::cerr << "hocket-headless stopped on an internal error: " << error.what() << "\n";
        return 1;
    }

    printUsage (std::cerr);
    return 1;
}
