// hocket-headless: the Milestone 0 command-line host (SPEC §10.0).
//
// It can check a project folder, list audio devices, and play a project on a
// loop. While it plays, it serves the WebSocket API that MCP clients reach
// through hocket-mcp (SPEC §6.3).

#include "Console.h"

#include "api/Handler.h"
#include "api/Protocol.h"
#include "api/Server.h"
#include "api/TokenFile.h"
#include "core/Durations.h"
#include "core/Paths.h"
#include "core/commands/CommandBus.h"
#include "core/kits/KitCatalog.h"
#include "core/kits/KitLoads.h"
#include "core/project/Project.h"
#include "core/units/Units.h"
#include "engine/EditSync.h"
#include "engine/MasterOutput.h"
#include "engine/PlayDevice.h"
#include "engine/PlaybackDevice.h"
#include "engine/kits/KitLibrary.h"
#include "platform/Platform.h"
#include "session/Instance.h"
#include "session/LiveProject.h"
#include "session/OpenedProject.h"
#include "session/Options.h"
#include "storage/ProjectFolder.h"
#include "storage/SaveKeys.h"
#include "storage/WatchedFolder.h"

#include <tracktion_engine/tracktion_engine.h>

#include <chrono>
#include <cmath>
#include <filesystem>
#include <functional>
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

    // Milestone 0 only plays, so no inputs: opening one can ask for the
    // microphone. And --play opens its device itself, once it has said which
    // (step 11, after the demo song): left to itself, Tracktion opens the
    // device used last time as the Engine is made, before --play can switch
    // to one named, and an ASIO driver whose device is unplugged can hang
    // there, before Ctrl+C is heard.
    struct PlayBehaviour final : tracktion::EngineBehaviour
    {
        bool shouldOpenAudioInputByDefault() override { return false; }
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

    // Deletes the token file when --play ends, unless another instance has replaced it since.
    struct TokenFileGuard
    {
        std::filesystem::path file;
        hocket::api::ApiInfo info;

        ~TokenFileGuard() { hocket::api::removeTokenFile (file, info); }
    };

    // Runs on the message thread while --play plays: stops the message loop on
    // Ctrl+C, says when playback stops by itself, closes API transactions left
    // idle and connections that never said hello, keeps the recovery copy up
    // to date, saves when S is pressed, and, with --watch, sends each project
    // file saved outside Hocket to the bus.
    class PlayLoop final : private juce::Timer
    {
    public:
        PlayLoop (hocket::commands::CommandBus& commandBus, const hocket::engine::EditSync& editSync,
                  const hocket::engine::PlaybackDevice& playbackDevice, hocket::api::Handler& apiHandler, hocket::api::Server& apiServer,
                  hocket::storage::ProjectFolder& projectFolder, hocket::storage::RecoveryKeeper& recoveryKeeper, bool watch,
                  hocket::commands::Author localUser)
            : sync (editSync), device (playbackDevice), api (apiHandler), server (apiServer), recovery (recoveryKeeper), saveKeys (commandBus, localUser),
              deviceWhilePlaying (playbackDevice.description())
        {
            if (watch)
                watched.emplace (commandBus, projectFolder, std::move (localUser));

            startTimer (50);
        }

        ~PlayLoop() override { stopTimer(); }

    private:
        const hocket::engine::EditSync& sync;
        const hocket::engine::PlaybackDevice& device;
        hocket::api::Handler& api;
        hocket::api::Server& server;
        hocket::storage::RecoveryKeeper& recovery;
        hocket::storage::SaveKeys saveKeys;
        std::optional<hocket::storage::WatchedFolder> watched;
        std::string deviceWhilePlaying; // the device's description, as of the last check
        bool stopReported = false;
        bool stallReported = false;

        void timerCallback() override
        {
            if (hocket::interruptRequested())
            {
                stopTimer();
                juce::MessageManager::getInstance()->stopDispatchLoop();
                return;
            }

            // An exception here would end --play, music and all, so it's reported instead.
            try
            {
                reportStopByItself();
                reportStall();
                api.checkIdle();
                server.closeSilentConnections();
                pollWatcher();

                for (const auto key : hocket::typedKeys())
                    if (const auto said = saveKeys.press (key))
                        std::cout << *said << std::endl;

                if (const auto said = recovery.poll())
                    std::cerr << *said << std::endl;
            }
            catch (const std::exception& error)
            {
                std::cerr << "internal error: " << error.what() << std::endl;
            }
        }

        // Once per stop, so that it isn't taken for silence or a crash. A
        // change of device is the likely cause, so it says what changed.
        void reportStopByItself()
        {
            if (! sync.stoppedByItself())
            {
                stopReported = false;
                deviceWhilePlaying = device.description();
                return;
            }

            if (stopReported)
                return;

            stopReported = true;
            const auto now = device.description();

            const auto why = now.empty()                ? std::string ("the audio device closed")
                           : now != deviceWhilePlaying ? "the audio device changed, and is now " + now
                                                       : std::string ("most likely Tracktion rebuilt its device lists, as it does when a MIDI or "
                                                                      "audio device is plugged in, unplugged, or reset by its driver");

            std::cerr << "Playback stopped by itself: " << why << ". An API client's transport play starts it again; Ctrl+C quits."
                      << std::endl;
        }

        // Once per stall: the transport plays, but the device has asked for no
        // audio in about 2 s (SPEC §9), so it isn't taken for silence.
        void reportStall()
        {
            const auto stalled = sync.audioStalledFor();

            if (! stalled)
            {
                stallReported = false;
                return;
            }

            if (stallReported)
                return;

            stallReported = true;
            std::cerr << "Playing, but audio isn't reaching the device: it has asked for none in " << std::lround (*stalled) << " s ("
                      << (device.description().empty() ? std::string ("no device is open") : device.description())
                      << "). Unplugged, or its driver stopped? Changes are kept, and play once it asks again; an API client's transport "
                         "stop and play may get it going; Ctrl+C quits."
                      << std::endl;
        }

        void pollWatcher()
        {
            if (! watched)
                return;

            for (const auto& report : watched->poll())
            {
                (report.ok ? std::cout : std::cerr) << report.file << ": " << report.message << std::endl;

                if (report.warning)
                    std::cerr << report.file << ": " << *report.warning << std::endl;
            }
        }
    };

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

        // Tracktion keeps its settings in %APPDATA%\Hocket\Settings.xml, or in --settings-folder.
        auto storage = std::make_unique<hocket::engine::PlayStorage> (
            "Hocket", settings.empty() ? juce::File() : juce::File (juce::String::fromUTF8 (hocket::utf8FromPath (settings).c_str())));
        auto& playStorage = *storage;
        tracktion::Engine engine { std::move (storage), nullptr, std::make_unique<PlayBehaviour>() };
        auto& devices = engine.getDeviceManager().deviceManager;

        // The device named, or the one used last time, or the system default,
        // said before it's opened, so a driver that hangs there shows where.
        const auto say = [] (const std::string& line) { std::cout << line << std::endl; };

        if (const auto error = hocket::engine::openPlayDevice (engine, playStorage, options.device, say); ! error.empty())
        {
            std::cerr << error << "\n";
            return 1;
        }

        if (devices.getCurrentAudioDevice() == nullptr)
        {
            std::cerr << hocket::engine::noDeviceOpened (devices) << "\n";
            return 1;
        }

        // Let Tracktion catch up with a device change before the Edit picks its outputs.
        devices.dispatchPendingMessages();
        engine.getDeviceManager().dispatchPendingUpdates();

        // Tracktion applies its first MIDI device scan on its 4-second rescan
        // timer (DeviceManager::initialise replaces the 5 ms one it starts), and
        // applying it rebuilds every playback context, which stops playback.
        // So get the scan done now, before there's anything to stop. A Tracktion
        // bug: every Tracktion update checks whether this is still needed
        // (DEPENDENCIES.md, "Updating Tracktion").
        engine.getDeviceManager().rescanMidiDeviceList();
        juce::MessageManager::getInstance()->runDispatchLoopUntil (100);

        const hocket::engine::PlaybackDevice playbackDevice (devices);
        std::cout << "Playing on " << playbackDevice.description() << "\n";

        if (const auto warning = playbackDevice.volumeWarning(); ! warning.empty())
            std::cerr << warning << std::endl;

        // Before anything plays. Declared after the engine, so it's destroyed first.
        hocket::engine::MasterOutput master (engine.getDeviceManager(), options.masterVolume);
        std::cout << "Master level " << hocket::units::format (master.volume(), hocket::units::volume()) << " (--master-volume <dB> changes it)\n";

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

        auto& bus = started.project->bus();
        auto& kits = started.project->kits();
        const auto& localUser = started.project->person();
        bus.setOutputMeter (&master); // made before the bus, so it outlives it

        // The drum samplers' kits load on the library's thread, and play waits
        // for them. Made before the EditSync, whose samplers ask it for kits.
        // It says when a user kit in use changes on disk, and reloads it.
        hocket::engine::KitLibrary kitLibrary (kits);
        kitLibrary.setNotices ([] (const std::string& notice) { std::cout << notice << std::endl; });

        // Said before and after, so a Ctrl+C can be timed to land while they
        // load (step 8's check, tools/acceptance/Check-CtrlCWhileLoading.ps1).
        const auto loading = hocket::kits::kitsInUse (bus.project(), kits);

        if (! loading.empty())
            std::cout << "Loading " << loading << std::endl;

        const auto loadStarted = std::chrono::steady_clock::now();
        hocket::engine::EditSync sync (engine, bus, &kitLibrary);
        sync.setNotices ([] (const std::string& notice) { std::cerr << notice << std::endl; });

        while (! kitLibrary.waitUntilIdle (std::chrono::milliseconds (20)))
            if (stoppedBeforePlaying (", while the kits were loading"))
                return 0; // the library lets the kit it's building finish, then drops it

        for (const auto& line : hocket::kits::describeLoads (bus.project(), kits,
                                                             std::chrono::duration_cast<std::chrono::milliseconds> (std::chrono::steady_clock::now() - loadStarted)))
            (line.problem ? std::cerr : std::cout) << line.text << std::endl;

        if (stoppedBeforePlaying (""))
            return 0;

        // The API for MCP clients (SPEC §6.3), with a new token each run.
        const auto token = hocket::api::makeToken();

        if (token.empty())
        {
            std::cerr << "couldn't get random bytes from the OS for the API's token\n";
            return 1;
        }

        const auto log = [] (const std::string& line) { std::cout << "API: " << line << std::endl; };

        hocket::api::HandlerOptions apiOptions;
        apiOptions.token = token;
        apiOptions.serverName = "hocket-headless";
        apiOptions.localUser = options.user;
        apiOptions.log = log;
        hocket::api::Handler api (bus, std::move (apiOptions));

        hocket::api::Server server (api, [] (std::function<void()> function) { juce::MessageManager::callAsync (std::move (function)); },
                                    { .log = log });

        if (const auto error = server.start(); ! error.empty())
        {
            std::cerr << error << "\n";
            return 1;
        }

        const auto& tokenFile = instance.instance->tokenFile();
        const hocket::api::ApiInfo apiInfo { server.port(), token, hocket::platform::currentProcessId(), hocket::platform::currentProgramName() };

        if (const auto error = hocket::api::writeTokenFile (tokenFile, apiInfo); ! error.empty())
        {
            std::cerr << "couldn't write the API's token file: " << error << "\n";
            return 1;
        }

        const TokenFileGuard tokenFileGuard { tokenFile, apiInfo };
        std::cout << "API: ws://127.0.0.1:" << server.port() << " (token in " << hocket::utf8FromPath (tokenFile) << ")\n";

        const auto played = bus.execute (hocket::commands::Play {}, localUser);

        if (! played.ok)
        {
            std::cerr << played.message << "\n";
            return 1;
        }

        std::cout << played.message << (options.watch ? "; saving project.json or a clip file outside Hocket plays the change" : "") << ". "
                  << hocket::storage::SaveKeys::hint << "; Ctrl+C to stop." << std::endl;

        // For the exit report's "ran 20 min 31 s": from when playback first started.
        const auto playStarted = std::chrono::steady_clock::now();

        {
            PlayLoop loop (bus, sync, playbackDevice, api, server, started.project->folder(), started.project->recovery(), options.watch, localUser);
            juce::MessageManager::getInstance()->runDispatchLoop();
        }

        std::cout << bus.execute (hocket::commands::Stop {}, localUser).message << "; " << playbackDevice.xrunReport() << "; "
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
    // caught where they run (PlayLoop, the API's Handler and Server).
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
