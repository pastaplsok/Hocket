// A session's start from the device on, and what it does while it runs
// (session::AudioOutput, Playback, ApiService, Upkeep), on the song in
// examples/m1-demo with fake drivers: no real audio or MIDI device, and
// settings, a token file and a recovery folder of its own. The device start
// itself is tests/devices'.

#include "api/Client.h"
#include "api/Protocol.h"
#include "engine/FakeDrivers.h"
#include "session/ApiService.h"
#include "session/AudioOutput.h"
#include "session/Instance.h"
#include "session/LiveProject.h"
#include "session/Playback.h"
#include "session/SessionTesting.h"
#include "session/Upkeep.h"

#include <future>
#include <regex>
#include <thread>

using namespace hocket;
using namespace hocket::session;
using namespace hocket::testing;
using storage::RecoveryChoice;

namespace
{
    constexpr int testPort = 46360;

    void runMessages (int ms)
    {
        juce::MessageManager::getInstance()->runDispatchLoopUntil (ms);
    }

    // The demo song in a folder of its own, with everything else a session uses.
    struct DemoSong
    {
        TemporaryFolder temporary { unicodeName };
        std::filesystem::path folder = temporary.path / pathFromUtf8 ("song " + unicodeName);
        Places places { pathFromUtf8 (HOCKET_KITS_DIR), {}, temporary.path / pathFromUtf8 ("Recovery") };
        std::filesystem::path tokenFile = temporary.path / pathFromUtf8 ("Hocket") / pathFromUtf8 ("api.json");
        std::filesystem::path settings = temporary.path / pathFromUtf8 ("settings");

        DemoSong()
        {
            const auto demo = pathFromUtf8 (HOCKET_EXAMPLES_DIR) / pathFromUtf8 ("m1-demo");
            std::filesystem::create_directories (folder);
            std::filesystem::copy (demo / pathFromUtf8 ("project.json"), folder / pathFromUtf8 ("project.json"));
            std::filesystem::copy (demo / pathFromUtf8 ("clips"), folder / pathFromUtf8 ("clips"));
        }

        bool hasRecoveryCopy() const { return storage::RecoveryCopy (*places.recoveryFolder, folder).find().has_value(); }
    };

    // At 48 kHz, so the 44.1 kHz kit takes a moment to convert as it loads.
    Offered offering (const juce::String& name)
    {
        Offered offered { name };
        offered.sampleRates = { 48000.0 };
        offered.bufferSizes = { 480 };
        return offered;
    }

    // A session, a stage at a time. Its members go in reverse, as a program lets them go.
    struct Session
    {
        Session (const DemoSong& demo, std::vector<Offered> offered) : song (demo), drivers (std::move (offered)) {}

        const DemoSong& song;
        std::vector<Offered> drivers;
        engine::DeviceChoice device { "Test", "Interface" };
        RecoveryChoice recovery = RecoveryChoice::none;
        bool watch = false;
        Upkeep::Program program { {}, {}, "Play again.", "wait for it." };
        Said said;

        std::optional<Instance> instance;
        Opening opening;
        std::unique_ptr<AudioOutput> output;
        TestDeviceType* type = nullptr;
        LiveProject::Started live;
        std::unique_ptr<Playback> playback;
        ApiService::Started api;
        std::unique_ptr<Upkeep> upkeep;

        // Every stage, in --play's order. Each says how long the message loop
        // must run before the next: 0 for no time at all, or -1 to ask again.
        using Stage = std::function<int()>;

        std::vector<std::pair<std::string, Stage>> stages()
        {
            return {
                { "the program's place", [this] { instance = Instance::take (song.tokenFile).instance; REQUIRE (instance); return 0; } },
                { "the project's folder", [this] { opening = openProject (song.folder, recovery, song.places, said.say()); REQUIRE (opening.opened); return 0; } },
                { "making the engine", [this] { makeOutput(); return 0; } },
                { "which device", [this] { REQUIRE (output->choose (device, said.say()).empty()); return 0; } },
                { "opening it", [this] { REQUIRE (output->open().empty()); return 0; } },
                { "settling", [this] { output->settle(); return AudioOutput::settlingMs; } },
                { "the master level", [this] { output->ready (0.0, said.say()); return 0; } },
                { "the live project", [this] { goLive(); return 0; } },
                { "the Edit", [this] { playback = std::make_unique<Playback> (*live.project, *output, said.say()); return 0; } },
                { "its kits", [this] { return playback->kitsLoaded() ? 0 : -1; } },
                { "the API", [this] { serve(); return 0; } },
                { "play, and upkeep", [this] { REQUIRE (bus().execute (Play {}, lee).ok); keepUp(); return 0; } },
            };
        }

        void makeOutput()
        {
            output = std::make_unique<AudioOutput> (song.settings);
            auto& manager = output->engine().getDeviceManager();
            type = &addTestDevices (manager.deviceManager, drivers);
            manager.getHostedAudioDeviceInterface(); // with it, Tracktion's MIDI scan leaves the machine's MIDI devices alone
        }

        void goLive()
        {
            live = LiveProject::start (*opening.opened, lee, said.say());
            REQUIRE (live.project);
        }

        void serve()
        {
            api = ApiService::start (bus(), *instance, "Lee", "tests", said.say(), { testPort, 10 });
            REQUIRE (api.api);
        }

        void keepUp() { upkeep = std::make_unique<Upkeep> (*live.project, *playback, *output, *api.api, watch, program, said.say()); }

        CommandBus& bus() { return live.project->bus(); }

        // As --play starts: each stage straight after the one before, waiting
        // where one has to be waited for. Up to `count` stages.
        void startAsPlay (std::size_t count = 99)
        {
            for (auto& [name, stage] : stages())
            {
                if (count-- == 0)
                    return;

                INFO (name);

                if (name == "its kits")
                {
                    while (! playback->kitsLoaded (std::chrono::milliseconds (20)))
                    {
                    }
                }
                else if (const auto wait = stage(); wait > 0)
                {
                    runMessages (wait);
                }
            }
        }

        // Plays the device's blocks at their own pace while the message loop runs.
        void playFor (int ms)
        {
            for (int played = 0; played < ms; played += 10)
            {
                if (auto* open = dynamic_cast<TestDevice*> (output->engine().getDeviceManager().deviceManager.getCurrentAudioDevice()))
                    open->playBlock();

                runMessages (10);
            }
        }

        std::size_t countSaid (const std::string& start) const
        {
            return static_cast<std::size_t> (std::ranges::count_if (said.lines, [&start] (const auto& line) { return line.starts_with (start); }));
        }
    };

    // What the start says, but for how long the kit took and where the token file is.
    Lines startLines (Lines lines)
    {
        for (auto& line : lines)
        {
            line = std::regex_replace (line, std::regex (" in [0-9]+ ms$"), " in <n> ms");
            line = std::regex_replace (line, std::regex (" \\(token in .*\\)$"), " (token in <file>)");
        }

        return lines;
    }

    const Lines wholeStart {
        "said: Opening Test: Interface ...",
        "said: Playing on Test: Interface, 48000 Hz, 480 samples (10.0 ms)",
        "said: Master level 0dB (--master-volume <dB> changes it)",
        "said: Loading kit 'electronic'",
        "said: Loaded kit 'electronic' in <n> ms",
        "said: API: ws://127.0.0.1:46360 (token in <file>)",
    };
}

//==============================================================================
TEST_CASE ("start: every stage straight after the last, as --play does")
{
    const DemoSong song;

    {
        Session session (song, { offering ("Interface") });
        session.startAsPlay();
        CHECK (startLines (session.said.lines) == wholeStart);
        CHECK (session.type->createdDevices == std::vector<juce::String> { "Interface" });
        CHECK (session.type->openedDevices == std::vector<juce::String> { "Interface" });
        CHECK (session.bus().isPlaying() == true);
        CHECK (session.bus().meter() != nullptr);
        CHECK (api::readTokenFile (song.tokenFile)->port == testPort);
        session.playFor (300);
        REQUIRE (session.bus().execute (Stop {}, lee).ok);
    }

    CHECK_FALSE (std::filesystem::exists (song.tokenFile));
    CHECK (Instance::take (song.tokenFile).instance);
}

namespace
{
    // The start as a program with a window makes it: from a timer, in a
    // message loop that's running already, one stage each time it fires, going
    // back to the loop after each.
    struct StartFromTheLoop final : juce::Timer
    {
        explicit StartFromTheLoop (Session& toStart) : stages (toStart.stages()) { startTimer (1); }

        std::vector<std::pair<std::string, Session::Stage>> stages;
        std::vector<double> held; // each stage's longest hold of the message thread, ms
        std::size_t next = 0;

        bool done() const { return next == stages.size(); }

        void timerCallback() override
        {
            stopTimer();
            const auto began = juce::Time::getMillisecondCounterHiRes();
            const auto wait = stages[next].second();
            const auto took = juce::Time::getMillisecondCounterHiRes() - began;

            if (held.size() <= next)
                held.push_back (took);
            else
                held[next] = std::max (held[next], took);

            if (wait >= 0)
                ++next;

            if (! done())
                startTimer (wait > 0 ? wait : wait < 0 ? 10 : 1);
        }
    };

    // Anything else in the loop: a window drawing, say.
    struct Ticker final : juce::Timer
    {
        std::function<void()> tick;
        explicit Ticker (std::function<void()> onTick) : tick (std::move (onTick)) { startTimer (5); }
        void timerCallback() override { tick(); }
    };
}

TEST_CASE ("start: a stage at a time from a running message loop, as a window will, saying the same, the loop running while the kits load")
{
    const DemoSong song;
    Session session (song, { offering ("Interface") });
    int ticksWhileLoading = 0;

    {
        StartFromTheLoop start (session);
        const Ticker ticker ([&] { ticksWhileLoading += start.next < start.stages.size() && start.stages[start.next].first == "its kits" ? 1 : 0; });

        for (int waited = 0; ! start.done() && waited < 20000; waited += 20)
            runMessages (20);

        REQUIRE (start.done());

        for (std::size_t i = 0; i < start.stages.size(); ++i)
            MESSAGE (start.stages[i].first << ": held the message thread for " << juce::String (start.held[i], 1).toStdString() << " ms");
    }

    MESSAGE ("the loop ticked " << ticksWhileLoading << " times while the kit loaded: " << session.said.lines.at (4));
    CHECK (startLines (session.said.lines) == wholeStart);
    CHECK (ticksWhileLoading >= 3);
    CHECK (session.bus().isPlaying() == true);

    // It goes on as any session does.
    session.playFor (300);
    CHECK (session.bus().isPlaying() == true);
    CHECK (session.said.lines.size() == wholeStart.size());
}

TEST_CASE ("start: let go after any stage, as when a window is closed meanwhile, it leaves nothing behind")
{
    const DemoSong song;
    const auto before = filesIn (song.folder);
    const auto count = Session (song, {}).stages().size();

    for (std::size_t stages = 1; stages <= count; ++stages)
    {
        CAPTURE (stages);
        Lines said;

        {
            Session session (song, { offering ("Interface") });
            session.startAsPlay (stages);
            said = startLines (session.said.lines);
        }

        CHECK (said == Lines (wholeStart.begin(), wholeStart.begin() + static_cast<std::ptrdiff_t> (said.size())));
        CHECK_FALSE (std::filesystem::exists (song.tokenFile));
        CHECK (Instance::take (song.tokenFile).instance);
        CHECK_FALSE (song.hasRecoveryCopy());
        CHECK (filesIn (song.folder) == before);
    }

    // While the kit loads: one that's being built is waited for, and dropped.
    {
        Session session (song, { offering ("Interface") });
        session.startAsPlay (9);
        CHECK_FALSE (session.playback->kitsLoaded());
    }

    CHECK (Instance::take (song.tokenFile).instance);
}

TEST_CASE ("start: when a device isn't there, or won't open, another can be chosen in the same run")
{
    const DemoSong song;
    auto broken = offering ("Broken");
    broken.failsToOpen = "Device didn't start correctly";
    Session session (song, { broken, offering ("Interface") });
    session.makeOutput();
    auto& output = *session.output;

    CHECK (contains (output.choose ({ "Test", "Nope" }, session.said.say()), "'Nope'"));
    CHECK (session.said.lines.empty());

    CHECK (output.choose ({ "Test", "Broken" }, session.said.say()).empty());
    CHECK (session.type->createdDevices.empty()); // said before anything is made
    CHECK (contains (output.open(), "couldn't open Test device 'Broken': Device didn't start correctly"));

    CHECK (output.choose ({ "Test", "Interface" }, session.said.say()).empty());
    CHECK (output.open().empty());
    output.settle();
    runMessages (AudioOutput::settlingMs);
    output.ready (0.0, session.said.say());

    CHECK (session.said.lines == Lines { "said: Opening Test: Broken ...", "said: Opening Test: Interface ...",
                                         "said: Playing on Test: Interface, 48000 Hz, 480 samples (10.0 ms)",
                                         "said: Master level 0dB (--master-volume <dB> changes it)" });
    CHECK (session.type->createdDevices == std::vector<juce::String> { "Broken", "Interface" });

    // And the one that opened is the one kept for next time.
    session.output.reset();
    engine::PlayStorage reader ("Hocket", juce::File (juce::String::fromUTF8 (utf8FromPath (song.settings).c_str())));
    const auto saved = reader.getXmlProperty (tracktion::SettingID::audio_device_setup);
    REQUIRE (saved != nullptr);
    CHECK (saved->getStringAttribute ("audioOutputDeviceName") == "Interface");
}

//==============================================================================
namespace
{
    // The device changed to `device`, and playback stopped. Tracktion stops it
    // a moment after the change: a look between the two takes the new device
    // for the one that was playing, so it's then said to be Tracktion's device
    // lists (PROGRESS.md, Loose ends). Either, but no other.
    void checkStopSaid (const std::string& line, const std::string& device)
    {
        const std::string start = "problem: Playback stopped by itself: ";
        const auto named = line == start + "the audio device changed, and is now Test: " + device + ", 48000 Hz, 480 samples (10.0 ms). Play again.";
        const auto lists = line == start + "most likely Tracktion rebuilt its device lists, as it does when a MIDI or audio device is plugged in, unplugged, "
                                           "or reset by its driver. Play again.";
        INFO (line);
        CHECK ((named || lists));
    }
}

TEST_CASE ("upkeep: playback that stops by itself is said once, with why and what the person can do")
{
    const DemoSong song;

    SUBCASE ("the device changed")
    {
        Session session (song, { offering ("Interface"), offering ("Spare") });
        session.startAsPlay();
        session.playFor (200);
        REQUIRE (session.bus().isPlaying() == true);

        session.type->unplug ("Interface");
        session.playFor (400);
        CHECK (session.bus().isPlaying() == false);
        checkStopSaid (session.said.lines.back(), "Spare");
        CHECK (session.countSaid ("problem: Playback stopped by itself") == 1);

        // Played again, and stopped again: said again.
        REQUIRE (session.bus().execute (Play {}, lee).ok);
        session.playFor (200);
        session.type->plugIn (offering ("Interface"));
        session.type->unplug ("Spare");
        session.playFor (400);
        CHECK (session.countSaid ("problem: Playback stopped by itself") == 2);
        checkStopSaid (session.said.lines.back(), "Interface");
    }

    SUBCASE ("the last device went: playback carries on with none, and that's what is said")
    {
        Session session (song, { offering ("Interface") });
        session.startAsPlay();
        session.playFor (200);
        session.type->unplug ("Interface");
        session.playFor (2500);
        CHECK (session.output->device().description().empty());
        CHECK (session.bus().isPlaying() == true);
        CHECK (session.countSaid ("problem: ") == 1);
        CHECK (session.said.lines.back().starts_with ("problem: Playing, but audio isn't reaching the device: it has asked for none in 2 s (no device is open). "));
    }

    SUBCASE ("a stop someone asked for isn't")
    {
        Session session (song, { offering ("Interface") });
        session.startAsPlay();
        session.playFor (200);
        REQUIRE (session.bus().execute (Stop {}, lee).ok);
        session.playFor (200);
        CHECK (session.countSaid ("problem: ") == 0);
    }
}

TEST_CASE ("upkeep: playing with no audio reaching the device is said once, after 2 s")
{
    const DemoSong song;
    Session session (song, { offering ("Interface") });
    session.startAsPlay();
    session.playFor (200);
    REQUIRE (session.countSaid ("problem: ") == 0);

    runMessages (1500);
    CHECK (session.countSaid ("problem: ") == 0);
    runMessages (1200);
    CHECK (session.bus().isPlaying() == true);
    CHECK (session.countSaid ("problem: ") == 1);
    CHECK (session.said.lines.back() == "problem: Playing, but audio isn't reaching the device: it has asked for none in 2 s (Test: Interface, 48000 Hz, "
                                        "480 samples (10.0 ms)). Unplugged, or its driver stopped? Changes are kept, and play once it asks again; "
                                        "wait for it.");
}

TEST_CASE ("upkeep: in order: whether the program is ending, files saved outside, the program's input, then the recovery copy")
{
    const DemoSong song;
    auto unsaved = loaded (song.folder);
    unsaved.tempo = 99;
    REQUIRE (storage::RecoveryCopy (*song.places.recoveryFolder, song.folder).write (project::write (unsaved)).empty());

    Session session (song, { offering ("Interface") });
    session.recovery = RecoveryChoice::recover;
    session.watch = true;
    auto ending = false;
    auto save = false;
    auto saved = false;
    auto copyAtNextTick = std::optional<bool>();

    session.program.ending = [&]
    {
        if (saved && ! copyAtNextTick)
            copyAtNextTick = song.hasRecoveryCopy();

        session.said.lines.push_back ("tick");
        return ending;
    };

    session.program.input = [&]
    {
        session.said.lines.push_back ("input");

        if (save && ! saved)
        {
            saved = session.bus().save ({}, lee).ok;
            CHECK (saved);
            CHECK (song.hasRecoveryCopy());
        }
    };

    session.startAsPlay();
    REQUIRE (song.hasRecoveryCopy());

    // A clip file saved outside: taken in before the program's input.
    writeFile (song.folder / pathFromUtf8 ("clips/bass.notes"), "# by hand\n@length 1bar\n");
    session.playFor (600);
    const auto taken = std::ranges::find_if (session.said.lines, [] (const auto& line) { return line.find ("clips/bass.notes: ") != std::string::npos; });
    REQUIRE (taken != session.said.lines.end());
    CHECK (*(taken - 1) == "tick");
    CHECK (std::ranges::find (taken, session.said.lines.end(), "input") < std::ranges::find (taken, session.said.lines.end(), "tick"));

    // A save it makes is seen by the recovery copy's turn the same time round.
    save = true;
    session.playFor (200);
    REQUIRE (copyAtNextTick);
    CHECK_FALSE (*copyAtNextTick);

    // Once it's ending, nothing more, and the message loop still runs.
    ending = true;
    session.playFor (100);
    session.said.lines.clear();
    session.playFor (200);
    CHECK (session.said.lines.empty());
}

TEST_CASE ("upkeep: what the program's input throws is said, and the session goes on")
{
    const DemoSong song;
    Session session (song, { offering ("Interface") });
    int inputs = 0;
    session.program.input = [&] { if (++inputs == 1) throw std::runtime_error ("no console"); };
    session.startAsPlay();
    session.playFor (300);

    CHECK (session.countSaid ("problem: internal error: no console") == 1);
    CHECK (inputs > 1);
    CHECK (session.bus().isPlaying() == true);
}

//==============================================================================
namespace
{
    // A client's first two calls, from a thread of its own while the message loop runs.
    nlohmann::json overviewFrom (const std::filesystem::path& tokenFile, const std::string& name)
    {
        const auto info = api::readTokenFile (tokenFile);
        REQUIRE (info);

        auto asked = std::async (std::launch::async, [&]
        {
            using namespace std::chrono_literals;
            api::Client client;
            nlohmann::json replies = nlohmann::json::array();

            if (auto error = client.connect (info->port, 5s); ! error.empty())
                return nlohmann::json { error };

            replies.push_back (client.request ("hello", { { "token", info->token }, { "version", api::hocketVersion() }, { "fingerprint", api::buildFingerprint() },
                                                          { "client", name }, { "session", "s1" } }, 5s).message);
            replies.push_back (client.request ("tools/call", { { "name", "get_project_overview" }, { "arguments", nlohmann::json::object() } }, 5s).message);
            return replies;
        });

        for (int waited = 0; asked.wait_for (std::chrono::seconds (0)) != std::future_status::ready && waited < 15000; waited += 10)
            runMessages (10);

        return asked.get();
    }
}

TEST_CASE ("the API: a client finds it through the token file, and is told the program and the project")
{
    const DemoSong song;
    Session session (song, { offering ("Interface") });
    session.startAsPlay();
    const auto replies = overviewFrom (song.tokenFile, "Lee");
    REQUIRE (replies.size() == 2);
    INFO (replies.dump());
    CHECK (replies[0].at ("result").at ("server") == "tests");
    CHECK (replies[0].at ("result").at ("author") == "Lee (session 2)"); // the person at the DAW is Lee
    const auto overview = replies[1].at ("result").at ("content").at (0).at ("text").get<std::string>();
    CHECK (contains (overview, "Tempo 174 BPM, 4/4."));
    CHECK (contains (overview, "Installed kits: electronic (bundled"));
    CHECK (contains (overview, "Output since play started: ")); // it has the master's meter
    CHECK (session.countSaid ("said: API: Lee (session 2) connected (session s1)") == 1);
}

TEST_CASE ("the API: what stops it starting is said, and it leaves no token file")
{
    const DemoSong song;
    const auto instance = Instance::take (song.tokenFile);
    REQUIRE (instance.instance);
    CommandBus bus { project::Project {} };
    Said said;

    // The one port it may use is taken.
    const auto first = ApiService::start (bus, *instance.instance, "Lee", "tests", said.say(), { testPort, 1 });
    REQUIRE (first.api);
    const auto written = readTextFile (song.tokenFile);
    said.lines.clear();
    const auto second = ApiService::start (bus, *instance.instance, "Lee", "tests", said.say(), { testPort, 1 });
    CHECK (second.api == nullptr);
    CHECK (second.problem == "couldn't start the API: ports 46360 to 46360 are all in use");
    CHECK (said.lines.empty());
    CHECK (readTextFile (song.tokenFile) == written); // still the first one's

    // The token file's place is taken by a folder.
    TemporaryFolder other (unicodeName);
    const auto blocked = other.path / pathFromUtf8 ("api.json");
    const auto blockedInstance = Instance::take (blocked);
    REQUIRE (blockedInstance.instance);
    std::filesystem::create_directories (blocked / pathFromUtf8 ("in the way"));
    const auto third = ApiService::start (bus, *blockedInstance.instance, "Lee", "tests", said.say(), { testPort + 1, 1 });
    CHECK (third.api == nullptr);
    CHECK (third.problem.starts_with ("couldn't write the API's token file: "));
    CHECK (platform::isTcpPortFree (testPort + 1)); // and its server is stopped
}

//==============================================================================
// Step 2's window goes on when no device opens, where --play stops. What comes
// up then, as Lee asked (2026-12-22): found here, with nothing changed for it.
TEST_CASE ("no device open: the project, the Edit, its kits and the API come up all the same")
{
    const DemoSong song;
    auto broken = offering ("Broken");
    broken.failsToOpen = "Device didn't start correctly";
    std::vector<Offered> drivers;
    engine::DeviceChoice choice;

    SUBCASE ("the one named won't open")
    {
        drivers = { broken, offering ("Interface") };
        choice = { "Test", "Broken" };
    }

    SUBCASE ("the machine has none") {}

    Session session (song, drivers);
    session.instance = Instance::take (song.tokenFile).instance;
    session.opening = openProject (song.folder, RecoveryChoice::none, song.places, session.said.say());
    REQUIRE (session.opening.opened);
    session.makeOutput();
    REQUIRE (session.output->choose (choice, session.said.say()).empty());
    REQUIRE_FALSE (session.output->open().empty());
    session.output->settle();
    runMessages (AudioOutput::settlingMs);
    session.output->ready (0.0, session.said.say());
    CHECK (session.said.lines.at (1) == "said: Playing on "); // which a window wouldn't want said
    session.goLive();
    session.playback = std::make_unique<Playback> (*session.live.project, *session.output, session.said.say());

    while (! session.playback->kitsLoaded (std::chrono::milliseconds (20)))
    {
    }

    CHECK (session.countSaid ("said: Loaded kit 'electronic' in ") == 1);
    session.serve();
    session.keepUp();

    // The Edit has the song, and follows changes, playing or not.
    auto& edit = session.playback->sync().edit();
    CHECK (tracktion::getAudioTracks (edit).size() == 4);
    REQUIRE (session.bus().execute (SetTempo { 100 }, lee).ok);
    CHECK (edit.tempoSequence.getTempos()[0]->getBpm() == 100.0);

    const auto playBegan = juce::Time::getMillisecondCounterHiRes();
    CHECK (session.bus().execute (Play {}, lee).ok);
    MESSAGE ("play held the message thread for " << juce::String (juce::Time::getMillisecondCounterHiRes() - playBegan, 0).toStdString() << " ms");
    REQUIRE (session.bus().execute (SetTempo { 120 }, lee).ok);
    runMessages (2500);
    CHECK (edit.tempoSequence.getTempos()[0]->getBpm() == 120.0);
    CHECK (session.bus().isPlaying() == true);
    CHECK (session.countSaid ("problem: Playing, but audio isn't reaching the device: it has asked for none in 2 s (no device is open)") == 1);

    // Clients get their answers.
    const auto replies = overviewFrom (song.tokenFile, "Claude");
    REQUIRE (replies.size() == 2);
    const auto overview = replies[1].at ("result").at ("content").at (0).at ("text").get<std::string>();
    CHECK (contains (overview, "Tempo 120 BPM, 4/4."));
    CHECK (contains (overview, "But audio isn't reaching the device"));

    if (drivers.empty())
        return;

    // And one opened afterwards, with all of it up: playback stops, as it does
    // whenever the device changes, and plays on it once it's started again.
    session.said.lines.clear();
    REQUIRE (session.output->choose ({ "Test", "Interface" }, session.said.say()).empty());
    REQUIRE (session.output->open().empty());
    session.output->settle();
    session.playFor (300);
    CHECK (session.bus().isPlaying() == false);
    CHECK (session.countSaid ("problem: Playback stopped by itself: ") == 1);

    REQUIRE (session.bus().execute (Play {}, lee).ok);
    session.playFor (1500);
    CHECK (session.bus().isPlaying() == true);
    CHECK (session.bus().currentTransport()->playheadPosition() > 0);
    CHECK (session.output->master().peak() > 0.0f);
}
