// --play's device at its start (engine::openPlayDevice), through Tracktion's
// own device manager, with fake drivers named as on Lee's laptop and the
// settings file in a temporary folder (step 11, part 6: the hang's fix and its
// cold review). A program of its own: the engine tests share one Engine, and
// each test here makes its own.

#include "engine/FakeDrivers.h"
#include "common/TemporaryFolder.h"
#include "core/Paths.h"
#include "engine/PlayDevice.h"

#include <doctest/doctest.h>

#include <string>
#include <vector>

using namespace hocket;
using namespace hocket::testing;

namespace
{
    // As --play makes its Engine: nothing opened as it's made, and no inputs.
    struct PlayBehaviour final : tracktion::EngineBehaviour
    {
        bool shouldOpenAudioInputByDefault() override { return false; }
        bool autoInitialiseDeviceManager() override { return false; }
    };

    // Each device offers both rates and four sizes, in ascending order as real
    // drivers list them, and has its own defaults, which differ from what's
    // saved, so the tests can tell a saved rate and size asked for from a
    // device's own.
    Offered offering (const juce::String& name, double defaultRate, int defaultSize)
    {
        Offered offered { name };
        offered.sampleRates = { 44100.0, 48000.0 };
        offered.bufferSizes = { 256, 480, 512, 1024 };
        offered.defaultRate = defaultRate;
        offered.defaultSize = defaultSize;
        return offered;
    }

    // The laptop's drivers, the first device each driver's default: JUCE's
    // ASIO list puts ASIO4ALL first (juce_ASIO_windows.cpp, getDefaultDeviceIndex).
    struct Laptop
    {
        std::vector<Offered> windows { offering ("Speakers", 48000.0, 480), offering ("ASUS Output", 48000.0, 480) };
        std::vector<Offered> asio { offering ("ASIO4ALL v2", 44100.0, 512), offering ("FL Studio ASIO", 44100.0, 256), offering ("Realtek ASIO", 44100.0, 512) };
    };

    // A saved setup as Tracktion keeps it (JUCE's createStateXml).
    std::unique_ptr<juce::XmlElement> saved (const juce::String& type, const juce::String& device, double rate, int size)
    {
        auto xml = std::make_unique<juce::XmlElement> ("DEVICESETUP");
        xml->setAttribute ("deviceType", type);
        xml->setAttribute ("audioOutputDeviceName", device);
        xml->setAttribute ("audioInputDeviceName", "");
        xml->setAttribute ("audioDeviceRate", rate);
        xml->setAttribute ("audioDeviceBufferSize", size);
        xml->setAttribute ("audioDeviceOutChans", "11");
        return xml;
    }

    struct Started
    {
        std::string error;                    // what openPlayDevice returned
        std::string said;                     // the line it said
        bool madeBeforeSaying = false;        // a device was made before it said it
        juce::String playing;                 // "Windows Audio: ASUS Output", or empty
        double rate = 0.0;
        int size = 0;
        std::vector<juce::String> made;       // every device made, as "<driver>: <device>", in order
        std::vector<juce::String> opened;     // every successful open, the same way
        std::unique_ptr<juce::XmlElement> savedAfter; // Settings.xml's device setup afterwards
        bool midiOpened = false;              // a real MIDI device was touched: never
    };

    // --play's start, as hocket-headless runs it, up to "Playing on ...".
    Started start (const engine::DeviceChoice& choice, const juce::XmlElement* savedSetup, const Laptop& laptop = {})
    {
        const TemporaryFolder folder ("hocket-device-start " + unicodeName);
        const juce::File prefs (juce::String::fromUTF8 (utf8FromPath (folder.path).c_str()));
        Started started;

        if (savedSetup != nullptr)
        {
            engine::PlayStorage writer ("Hocket tests", prefs);
            writer.setXmlProperty (tracktion::SettingID::audio_device_setup, *savedSetup);
        }

        {
            auto storage = std::make_unique<engine::PlayStorage> ("Hocket tests", prefs);
            auto& playStorage = *storage;
            tracktion::Engine tracktionEngine { std::move (storage), nullptr, std::make_unique<PlayBehaviour>() };
            auto& devices = tracktionEngine.getDeviceManager().deviceManager;
            auto& windows = addTestDevices (devices, laptop.windows, "Windows Audio");
            auto& asio = addTestDevices (devices, laptop.asio, "ASIO");
            REQUIRE (devices.getAvailableDeviceTypes().size() == 2); // the fakes only: no real driver

            const auto record = [&]
            {
                started.made.clear();
                started.opened.clear();

                for (auto* type : { &windows, &asio })
                {
                    for (const auto& name : type->createdDevices)
                        started.made.push_back (type->getTypeName() + ": " + name);

                    for (const auto& name : type->openedDevices)
                        started.opened.push_back (type->getTypeName() + ": " + name);
                }
            };

            started.error = engine::openPlayDevice (tracktionEngine, playStorage, choice, [&] (const std::string& line)
            {
                started.said = line;
                started.madeBeforeSaying = ! windows.createdDevices.empty() || ! asio.createdDevices.empty();
            });

            if (started.error.empty())
            {
                // As --play does next: Tracktion catches up with the device.
                devices.dispatchPendingMessages();
                tracktionEngine.getDeviceManager().dispatchPendingUpdates();

                if (auto* device = devices.getCurrentAudioDevice())
                {
                    started.playing = device->getTypeName() + ": " + device->getName();
                    started.rate = device->getCurrentSampleRate();
                    started.size = device->getCurrentBufferSizeSamples();
                }
            }

            record();
            started.midiOpened = tracktionEngine.getDeviceManager().getNumMidiOutDevices() > 0
                              || tracktionEngine.getDeviceManager().getNumMidiInDevices() > 0;
        }

        engine::PlayStorage reader ("Hocket tests", prefs);
        started.savedAfter = reader.getXmlProperty (tracktion::SettingID::audio_device_setup);
        return started;
    }

    juce::String savedDevice (const Started& started)
    {
        if (started.savedAfter == nullptr)
            return "(nothing)";

        return started.savedAfter->getStringAttribute ("deviceType") + ": " + started.savedAfter->getStringAttribute ("audioOutputDeviceName") + ", "
             + juce::String (started.savedAfter->getDoubleAttribute ("audioDeviceRate"), 0) + " Hz, "
             + juce::String (started.savedAfter->getIntAttribute ("audioDeviceBufferSize")) + " samples";
    }

    using Names = std::vector<juce::String>;
}

//==============================================================================
// The cold review's table: what rate and size each start opens at. Saved: the
// ASUS output at 44100 Hz and 1024 samples, where its own are 48000 and 480.
TEST_CASE ("--play naming the device used last time opens it at the saved rate and size, and saves them again" * doctest::should_fail()) // the cold review's finding 1
{
    const auto asus = saved ("Windows Audio", "ASUS Output", 44100.0, 1024);
    const auto started = start ({ "Windows Audio", "ASUS Output" }, asus.get());

    REQUIRE (started.error.empty());
    CHECK (started.said == "Opening Windows Audio: ASUS Output ...");
    CHECK (started.playing == "Windows Audio: ASUS Output");
    CHECK (started.rate == 44100.0);
    CHECK (started.size == 1024);
    CHECK (savedDevice (started) == "Windows Audio: ASUS Output, 44100 Hz, 1024 samples");
    CHECK_FALSE (started.midiOpened);
}

TEST_CASE ("--play naming another of the same driver's devices asks it for the saved rate and size" * doctest::should_fail()) // the cold review's finding 1
{
    const auto asus = saved ("Windows Audio", "ASUS Output", 44100.0, 1024);
    const auto started = start ({ "Windows Audio", "Speakers" }, asus.get());

    REQUIRE (started.error.empty());
    CHECK (started.playing == "Windows Audio: Speakers");
    CHECK (started.rate == 44100.0);
    CHECK (started.size == 1024);
    CHECK (started.made == Names { "Windows Audio: Speakers" });
}

TEST_CASE ("--play naming another driver's device asks it for the saved rate and size too, and makes no other" * doctest::should_fail()) // the cold review's finding 1
{
    // Before the fix, the switch to ASIO made ASIO4ALL, the driver's default,
    // first, and FL Studio ASIO then got ASIO4ALL's size; now it's asked for
    // the saved ones, as a device of the same driver is.
    const auto asus = saved ("Windows Audio", "ASUS Output", 44100.0, 1024);
    const auto started = start ({ "ASIO", "FL Studio ASIO" }, asus.get());

    REQUIRE (started.error.empty());
    CHECK (started.playing == "ASIO: FL Studio ASIO");
    CHECK (started.rate == 44100.0);
    CHECK (started.size == 1024);
    CHECK (started.made == Names { "ASIO: FL Studio ASIO" });
}

TEST_CASE ("--play with no device named opens the one used last time at its saved rate and size")
{
    const auto asus = saved ("Windows Audio", "ASUS Output", 44100.0, 1024);
    const auto started = start ({}, asus.get());

    REQUIRE (started.error.empty());
    CHECK (started.said == "Opening Windows Audio: ASUS Output (the device used last time) ...");
    CHECK (started.playing == "Windows Audio: ASUS Output");
    CHECK (started.rate == 44100.0);
    CHECK (started.size == 1024);
}

TEST_CASE ("--play with only --buffer-size opens the device used last time, then sets that size")
{
    const auto asus = saved ("Windows Audio", "ASUS Output", 44100.0, 1024);
    const auto started = start ({ {}, {}, 0, 512 }, asus.get());

    REQUIRE (started.error.empty());
    CHECK (started.playing == "Windows Audio: ASUS Output");
    CHECK (started.rate == 44100.0);
    CHECK (started.size == 512);
}

TEST_CASE ("--play naming ASIO4ALL, saved at 1024 samples, keeps 1024 (it buzzes at its own 512 on the Magni)" * doctest::should_fail()) // the cold review's finding 1
{
    const auto asio4all = saved ("ASIO", "ASIO4ALL v2", 44100.0, 1024);
    const auto started = start ({ "ASIO", "ASIO4ALL v2" }, asio4all.get());

    REQUIRE (started.error.empty());
    CHECK (started.playing == "ASIO: ASIO4ALL v2");
    CHECK (started.size == 1024);
    CHECK (savedDevice (started) == "ASIO: ASIO4ALL v2, 44100 Hz, 1024 samples");
}

//==============================================================================
TEST_CASE ("--play makes a working device named once, opens it once, and says so before making anything")
{
    const auto fl = saved ("ASIO", "FL Studio ASIO", 44100.0, 256);
    const auto started = start ({ "Windows Audio", "ASUS Output" }, fl.get());

    REQUIRE (started.error.empty());
    CHECK_FALSE (started.madeBeforeSaying);
    CHECK (started.made == Names { "Windows Audio: ASUS Output" });
    CHECK (started.opened == Names { "Windows Audio: ASUS Output" });
    CHECK_FALSE (started.midiOpened);
}

TEST_CASE ("--play's device named that fails to open: its error, nothing else made, and Settings.xml as it was" * doctest::should_fail()) // the cold review's finding 2
{
    // An ASIO driver whose device is missing: the fallback to the driver's
    // default would load ASIO4ALL, another driver.
    Laptop laptop;
    laptop.asio[1].failsToOpen = "Device didn't start correctly";
    const auto asus = saved ("Windows Audio", "ASUS Output", 48000.0, 480);
    const auto started = start ({ "ASIO", "FL Studio ASIO" }, asus.get(), laptop);

    CHECK (started.said == "Opening ASIO: FL Studio ASIO ...");
    CHECK (started.error.starts_with ("couldn't open ASIO device 'FL Studio ASIO': Device didn't start correctly."));
    CHECK (started.made == Names { "ASIO: FL Studio ASIO" });
    CHECK (started.opened.empty());
    CHECK (savedDevice (started) == "Windows Audio: ASUS Output, 48000 Hz, 480 samples");
    CHECK_FALSE (started.midiOpened);

    // The same on Windows Audio, whose fallback would be the system default.
    Laptop windowsFails;
    windowsFails.windows[1].failsToOpen = "Couldn't open the output device!";
    const auto fl = saved ("ASIO", "FL Studio ASIO", 44100.0, 256);
    const auto failed = start ({ "Windows Audio", "ASUS Output" }, fl.get(), windowsFails);

    CHECK (failed.error.starts_with ("couldn't open Windows Audio device 'ASUS Output'"));
    CHECK (failed.made == Names { "Windows Audio: ASUS Output" });
    CHECK (failed.opened.empty());
    CHECK (savedDevice (failed) == "ASIO: FL Studio ASIO, 44100 Hz, 256 samples");
}

TEST_CASE ("--play refuses a device named that isn't there, having made nothing and said nothing")
{
    const auto fl = saved ("ASIO", "FL Studio ASIO", 44100.0, 256);
    const auto started = start ({ "Windows Audio", "Magni" }, fl.get());

    CHECK (started.error.find ("'Magni'") != std::string::npos);
    CHECK (started.said.empty());
    CHECK (started.made.empty());
    CHECK (savedDevice (started) == "ASIO: FL Studio ASIO, 44100 Hz, 256 samples");
}

TEST_CASE ("--play with nothing saved and nothing named opens the system's default, and says so")
{
    const auto started = start ({}, nullptr);

    REQUIRE (started.error.empty());
    CHECK (started.said == "Opening the system's default output device ...");
    CHECK_FALSE (started.playing.isEmpty());
}
