#include "FakeDrivers.h"
#include "engine/PlaybackDevice.h"

#include <doctest/doctest.h>

#include <utility>
#include <vector>

using namespace hocket;
using namespace hocket::testing;

namespace
{
    std::string pick (juce::AudioDeviceManager& devices, const std::string& driver, const std::string& device, int sampleRate = 0, int bufferSize = 0)
    {
        return engine::openDevice (devices, { driver, device, sampleRate, bufferSize });
    }

    juce::Array<int> evenSizes (int from, int to, int step)
    {
        juce::Array<int> sizes;

        for (int size = from; size <= to; size += step)
            sizes.add (size);

        return sizes;
    }

    // A saved setup as Tracktion keeps it (JUCE's createStateXml), with a MIDI
    // input, which opening another device keeps.
    std::unique_ptr<juce::XmlElement> savedSetup (const juce::String& type, const juce::String& device)
    {
        auto xml = std::make_unique<juce::XmlElement> ("DEVICESETUP");
        xml->setAttribute ("deviceType", type);
        xml->setAttribute ("audioOutputDeviceName", device);
        xml->setAttribute ("audioInputDeviceName", "");
        xml->setAttribute ("audioDeviceRate", 44100.0);
        xml->setAttribute ("audioDeviceBufferSize", 512);
        xml->createNewChildElement ("MIDIINPUT")->setAttribute ("name", "Piano");
        return xml;
    }

    // As on Lee's laptop in step 11: FL Studio ASIO saved, the ASUS output named.
    struct TwoDrivers
    {
        juce::AudioDeviceManager devices;
        TestDeviceType& asio = addTestDevices (devices, { { "FL Studio ASIO" } }, "ASIO");
        TestDeviceType& windows = addTestDevices (devices, { { "Speakers" }, { "ASUS Output" } }, "Windows Audio");
        std::unique_ptr<juce::XmlElement> saved = savedSetup ("ASIO", "FL Studio ASIO");
    };

    // Takes longer than its block, every time.
    struct SlowCallback final : juce::AudioIODeviceCallback
    {
        void audioDeviceIOCallbackWithContext (const float* const*, int, float* const*, int, int, const juce::AudioIODeviceCallbackContext&) override
        {
            juce::Thread::sleep (20); // a block is 5.8 ms
        }

        void audioDeviceAboutToStart (juce::AudioIODevice*) override {}
        void audioDeviceStopped() override {}
    };
}

TEST_CASE ("the playback device's report is about the device open at the time, even after the first was unplugged")
{
    juce::AudioDeviceManager devices;
    auto& type = addTestDevices (devices, { { "Interface", 4 }, { "Speakers", 1 } });

    REQUIRE (pick (devices, "Test", "Interface").empty());
    const engine::PlaybackDevice playing (devices);
    CHECK (playing.description() == "Test: Interface, 44100 Hz, 256 samples (5.8 ms)");

    // The device manager deletes the unplugged device and opens the default.
    type.unplug ("Interface");
    REQUIRE (devices.getCurrentAudioDevice() != nullptr);
    REQUIRE (devices.getCurrentAudioDevice()->getName() == "Speakers");
    REQUIRE (type.deletedDevices == std::vector<juce::String> { "Interface" });

    CHECK (playing.description() == "Test: Speakers, 44100 Hz, 256 samples (5.8 ms)");
    CHECK (playing.xrunReport() == "the driver reported 1 xrun, and no audio callback took longer than its block");
}

TEST_CASE ("the xrun report counts audio callbacks that took longer than their block, even when the driver counts none")
{
    juce::AudioDeviceManager devices;
    addTestDevices (devices, { { "Speakers", -1 } });
    REQUIRE (pick (devices, "Test", "Speakers").empty());

    const engine::PlaybackDevice playing (devices);
    CHECK (playing.xrunReport() == "this driver doesn't report xruns, and no audio callback took longer than its block");

    SlowCallback slow;
    devices.addAudioCallback (&slow);
    auto* device = dynamic_cast<TestDevice*> (devices.getCurrentAudioDevice());
    REQUIRE (device != nullptr);
    device->playBlock();
    device->playBlock();
    devices.removeAudioCallback (&slow);

    CHECK (playing.xrunReport() == "this driver doesn't report xruns, and 2 audio callbacks took longer than their block");
}

TEST_CASE ("drivers that may bypass the Windows volume slider come with a warning to turn the device down")
{
    const auto warning = engine::volumeWarning ("ASIO");
    CHECK (warning == "Warning: ASIO drivers may bypass the Windows volume slider, so the device's own volume control is what sets the level. "
                      "If it isn't down already, turn it down now, and bring it up once you hear the music.");
    CHECK (engine::volumeWarning ("Windows Audio (Exclusive Mode)").starts_with ("Warning: Windows Audio in exclusive mode may bypass"));

    CHECK (engine::volumeWarning ("Windows Audio").empty());
    CHECK (engine::volumeWarning ("Windows Audio (Low Latency Mode)").empty());
    CHECK (engine::volumeWarning ("DirectSound").empty());

    // The device open now: a test device, so none; and none with no device.
    juce::AudioDeviceManager devices;
    auto& type = addTestDevices (devices, { { "Interface", 0 } });
    REQUIRE (pick (devices, "Test", "Interface").empty());
    const engine::PlaybackDevice playing (devices);
    CHECK (playing.volumeWarning().empty());

    type.unplug ("Interface");
    CHECK (playing.volumeWarning().empty());
}

TEST_CASE ("the xrun report says when no device is open")
{
    juce::AudioDeviceManager devices;
    auto& type = addTestDevices (devices, { { "Interface", 0 } });
    REQUIRE (pick (devices, "Test", "Interface").empty());
    const engine::PlaybackDevice playing (devices);

    type.unplug ("Interface");
    REQUIRE (devices.getCurrentAudioDevice() == nullptr);

    CHECK (playing.description().empty());
    CHECK (playing.xrunReport() == "no audio device is open now, so there's no xrun count");
}

TEST_CASE ("opening a device names what's there when the one asked for isn't")
{
    juce::AudioDeviceManager devices;
    addTestDevices (devices, { { "Interface", 0 }, { "Speakers", 0 } });

    CHECK (pick (devices, "ASIO", "") == "there's no driver called 'ASIO'; the drivers are 'Test'");
    CHECK (pick (devices, "", "Headphones") == "no driver has an output device called 'Headphones'; --list-devices lists them");
    CHECK (pick (devices, "Test", "Headphones") == "Test has no output device called 'Headphones'; its output devices are 'Interface', 'Speakers'");

    // A driver alone opens its default device.
    CHECK (pick (devices, "Test", "").empty());
    REQUIRE (devices.getCurrentAudioDevice() != nullptr);
    CHECK (devices.getCurrentAudioDevice()->getName() == "Interface");
}

TEST_CASE ("opening a device says when the driver has none at all")
{
    juce::AudioDeviceManager devices;
    addTestDevices (devices, {});

    CHECK (pick (devices, "Test", "") == "Test has no output devices; --list-devices lists the drivers and their devices");
    CHECK (devices.getCurrentAudioDevice() == nullptr);
}

TEST_CASE ("opening a device suggests the name meant, when only one contains what was given")
{
    juce::AudioDeviceManager devices;
    addTestDevices (devices, { { "Speakers (Magni Mesh Dac)" }, { "Realtek Speakers" } });

    CHECK (pick (devices, "", "Magni Mesh Dac")
           == "no driver has an output device called 'Magni Mesh Dac'; did you mean 'Speakers (Magni Mesh Dac)'? --list-devices lists them");
    CHECK (pick (devices, "Test", "magni")
           == "Test has no output device called 'magni'; did you mean 'Speakers (Magni Mesh Dac)'? Its output devices are "
              "'Speakers (Magni Mesh Dac)', 'Realtek Speakers'");
    CHECK (pick (devices, "test", "") == "there's no driver called 'test'; did you mean 'Test'? The drivers are 'Test'");

    // Both names contain "Speakers", so neither is suggested.
    CHECK (pick (devices, "", "Speakers") == "no driver has an output device called 'Speakers'; --list-devices lists them");
    CHECK (devices.getCurrentAudioDevice() == nullptr);
}

TEST_CASE ("opening a device sets the sample rate and buffer size asked for")
{
    juce::AudioDeviceManager devices;
    addTestDevices (devices, { { "Interface", 0, { 44100.0, 48000.0 }, { 128, 256, 512 } } });
    const engine::PlaybackDevice playing (devices);

    REQUIRE (pick (devices, "Test", "Interface", 48000, 512) == "");
    CHECK (playing.description() == "Test: Interface, 48000 Hz, 512 samples (10.7 ms)");

    // On the device that's open, either one alone.
    REQUIRE (pick (devices, "", "", 44100) == "");
    CHECK (playing.description() == "Test: Interface, 44100 Hz, 512 samples (11.6 ms)");
    REQUIRE (pick (devices, "", "", 0, 128) == "");
    CHECK (playing.description() == "Test: Interface, 44100 Hz, 128 samples (2.9 ms)");
}

TEST_CASE ("a sample rate or buffer size the device doesn't offer is refused, and changes nothing")
{
    juce::AudioDeviceManager devices;
    addTestDevices (devices, { { "Interface", 0, { 44100.0, 48000.0 }, evenSizes (64, 2048, 32) } });
    const engine::PlaybackDevice playing (devices);
    REQUIRE (pick (devices, "Test", "Interface", 48000, 256) == "");

    CHECK (pick (devices, "", "", 96000) == "Test device 'Interface' doesn't offer 96000 Hz; it offers 44100, 48000 Hz");
    CHECK (pick (devices, "", "", 0, 100)
           == "Test device 'Interface' doesn't offer a buffer of 100 samples; it offers 64 to 2048 in steps of 32 samples");
    CHECK (playing.description() == "Test: Interface, 48000 Hz, 256 samples (5.3 ms)");
}

TEST_CASE ("a driver that carries on as it was, though it offers what was asked for, is caught")
{
    juce::AudioDeviceManager devices;
    Offered stubborn { "Interface", 0, { 44100.0, 48000.0 }, { 256, 512 } };
    stubborn.followsRequests = false;
    addTestDevices (devices, { stubborn });

    CHECK (pick (devices, "Test", "Interface", 48000)
           == "Test device 'Interface' is running at 44100 Hz: its driver didn't switch to the 48000 Hz asked for");
    CHECK (pick (devices, "", "", 0, 512) == "Test device 'Interface' is using a buffer of 256 samples: its driver didn't switch to the 512 asked for");
}

TEST_CASE ("a device whose driver won't start lists the driver's other outputs, and the options that pick each")
{
    juce::AudioDeviceManager devices;
    Offered broken { "Speakers (Realtek(R) Audio)" };
    broken.failsToOpen = "Couldn't open the output device!"; // as WASAPI says it
    addTestDevices (devices, { broken, { "AI Noise-cancelling Output (ASUS Utility)" }, { "Interface" } });

    CHECK (pick (devices, "Test", "Speakers (Realtek(R) Audio)")
           == "couldn't open Test device 'Speakers (Realtek(R) Audio)': Couldn't open the output device. Another program may be holding it.\n"
              "To play on another of Test's outputs, add one of these to --play:\n"
              "  --driver Test --device \"AI Noise-cancelling Output (ASUS Utility)\"\n"
              "  --driver Test --device Interface\n"
              "--list-devices lists the other drivers' outputs.");

    // A driver alone tries its default, the broken one, and says the same.
    CHECK (pick (devices, "Test", "").starts_with ("couldn't open Test device 'Speakers (Realtek(R) Audio)'"));
    CHECK (devices.getCurrentAudioDevice() == nullptr);

    // Another of its devices still opens.
    CHECK (pick (devices, "Test", "Interface").empty());
}

TEST_CASE ("a device that won't start, on a driver with no other outputs, says so")
{
    juce::AudioDeviceManager devices;
    Offered broken { "Interface" };
    broken.failsToOpen = "Can't open the audio device!\n\nThis may be because another application is using it"; // JUCE's, on two lines
    addTestDevices (devices, { broken });

    CHECK (pick (devices, "Test", "Interface")
           == "couldn't open Test device 'Interface': Can't open the audio device! This may be because another application is using it. "
              "Another program may be holding it.\n"
              "Test has no other outputs; --list-devices lists the other drivers' outputs");
}

TEST_CASE ("when no device opens by itself, the driver's outputs are listed with the options that pick each")
{
    juce::AudioDeviceManager devices;
    Offered broken { "Speakers" };
    broken.failsToOpen = "Couldn't open the output device!";
    addTestDevices (devices, { broken, { "Headphones (USB)" } });

    // As Tracktion starts the device manager when it has no saved device: the default, which won't open.
    devices.initialise (0, 2, nullptr, true);
    REQUIRE (devices.getCurrentAudioDevice() == nullptr);

    const auto expected = "no audio device would open (--play tries the one used last time, then its driver's default).\n"
                          "To play on one of Test's outputs, add one of these to --play:\n"
                          "  --driver Test --device Speakers\n"
                          "  --driver Test --device \"Headphones (USB)\"\n"
                          "--list-devices lists the other drivers' outputs.";
    CHECK (engine::noDeviceOpened (devices) == expected);

    // Nor is there one to set the sample rate of.
    CHECK (pick (devices, "", "", 48000) == expected);
}

TEST_CASE ("--play opens a device named without loading the one used last time, which can hang")
{
    // FL Studio ASIO without the Magni hung --play's start, before it got to
    // the ASUS output it was asked for (step 11, after the demo song).
    TwoDrivers drivers;
    auto starting = engine::startingDevice (drivers.devices, { "Windows Audio", "ASUS Output" }, drivers.saved.get());

    REQUIRE (starting.error.empty());
    CHECK (starting.description == "Windows Audio: ASUS Output");
    CHECK (starting.driver == "Windows Audio");
    CHECK (starting.device == "ASUS Output");
    CHECK (starting.sampleRate == 44100.0); // the saved rate and size, asked of it
    CHECK (starting.bufferSize == 512);

    // The setup for Tracktion: the saved one, on the named driver, with no device in it.
    REQUIRE (starting.setup != nullptr);
    CHECK (starting.setup->getStringAttribute ("deviceType") == "Windows Audio");
    CHECK (starting.setup->getStringAttribute ("audioOutputDeviceName").isEmpty());
    CHECK (starting.setup->getChildByName ("MIDIINPUT") != nullptr); // the rest of the saved setup is kept
    CHECK (drivers.asio.createdDevices.empty());
    CHECK (drivers.windows.createdDevices.empty()); // deciding opens nothing

    // Tracktion's device manager, given it, opens nothing; then the device named is opened, once.
    CHECK (drivers.devices.initialise (0, 2, starting.setup.get(), true).isEmpty());
    CHECK (drivers.devices.getCurrentAudioDevice() == nullptr);
    CHECK (drivers.windows.createdDevices.empty());
    CHECK (engine::openStartingDevice (drivers.devices, starting).empty());
    REQUIRE (drivers.devices.getCurrentAudioDevice() != nullptr);
    CHECK (drivers.devices.getCurrentAudioDevice()->getName() == "ASUS Output");
    CHECK (pick (drivers.devices, "Windows Audio", "ASUS Output").empty());
    CHECK (drivers.asio.createdDevices.empty());
    CHECK (drivers.windows.createdDevices == std::vector<juce::String> { "ASUS Output" });
    CHECK (drivers.windows.openedDevices == std::vector<juce::String> { "ASUS Output" });
}

TEST_CASE ("--play's old way, the saved setup opened before switching to the device named, loads the saved device first")
{
    // What the test above guards against, so the fake drivers can tell.
    TwoDrivers drivers;
    CHECK (drivers.devices.initialise (0, 2, drivers.saved.get(), true).isEmpty());
    CHECK (pick (drivers.devices, "Windows Audio", "ASUS Output").empty());
    CHECK (drivers.asio.createdDevices == std::vector<juce::String> { "FL Studio ASIO" });
}

TEST_CASE ("--play opens the device used last time when none is named, or else the system's default, and says which")
{
    TwoDrivers drivers;
    const auto starting = engine::startingDevice (drivers.devices, {}, drivers.saved.get());
    CHECK (starting.error.empty());
    CHECK (starting.setup == nullptr);
    CHECK (starting.description == "ASIO: FL Studio ASIO (the device used last time)");

    // A rate or size alone names no device.
    CHECK (engine::startingDevice (drivers.devices, { {}, {}, 48000, 480 }, drivers.saved.get()).description == "ASIO: FL Studio ASIO (the device used last time)");

    const auto nothingSaved = engine::startingDevice (drivers.devices, {}, nullptr);
    CHECK (nothingSaved.error.empty());
    CHECK (nothingSaved.setup == nullptr);
    CHECK (nothingSaved.description == "the system's default output device");

    CHECK (drivers.asio.createdDevices.empty());
    CHECK (drivers.windows.createdDevices.empty());
}

TEST_CASE ("--play names a device by its driver alone, or by its name alone, as openDevice does")
{
    TwoDrivers drivers;
    CHECK (engine::startingDevice (drivers.devices, { "Windows Audio", {} }, drivers.saved.get()).description == "Windows Audio: Speakers");
    CHECK (engine::startingDevice (drivers.devices, { {}, "ASUS Output" }, drivers.saved.get()).description == "Windows Audio: ASUS Output");
    CHECK (engine::startingDevice (drivers.devices, { "ASIO", "FL Studio ASIO" }, nullptr).description == "ASIO: FL Studio ASIO");
    CHECK (drivers.asio.createdDevices.empty());
    CHECK (drivers.windows.createdDevices.empty());
}

TEST_CASE ("--play's device named that fails to open gives its error, and no other device is made")
{
    // Initialised as Tracktion would, a failed device would bring its
    // driver's default; opened on its own, it brings nothing.
    juce::AudioDeviceManager devices;
    auto& asio = addTestDevices (devices, { { "ASIO4ALL v2" }, { "FL Studio ASIO", 0, { 44100.0 }, { 256 }, true, "Device didn't start correctly" } }, "ASIO");
    const auto saved = savedSetup ("ASIO", "ASIO4ALL v2");

    const auto starting = engine::startingDevice (devices, { "ASIO", "FL Studio ASIO" }, saved.get());
    REQUIRE (starting.error.empty());
    CHECK (devices.initialise (0, 2, starting.setup.get(), true).isEmpty());

    const auto error = engine::openStartingDevice (devices, starting);
    CHECK (error.starts_with ("couldn't open ASIO device 'FL Studio ASIO': Device didn't start correctly."));
    CHECK (asio.createdDevices == std::vector<juce::String> { "FL Studio ASIO" });
    CHECK (asio.openedDevices.empty());
    CHECK (devices.getCurrentAudioDevice() == nullptr);

    // With none named, there's nothing for it to open.
    CHECK (engine::openStartingDevice (devices, engine::startingDevice (devices, {}, saved.get())).empty());
    CHECK (asio.createdDevices.size() == 1);
}

TEST_CASE ("--play refuses a device named that isn't there before it opens anything")
{
    TwoDrivers drivers;
    const auto missing = engine::startingDevice (drivers.devices, { "Windows Audio", "Magni" }, drivers.saved.get());
    CHECK (missing.setup == nullptr);
    CHECK (missing.error.find ("'Magni'") != std::string::npos);
    CHECK (missing.error.find ("ASUS Output") != std::string::npos); // names what's there

    CHECK_FALSE (engine::startingDevice (drivers.devices, { "CoreAudio", {} }, drivers.saved.get()).error.empty());
    CHECK_FALSE (engine::startingDevice (drivers.devices, { {}, "Magni" }, drivers.saved.get()).error.empty());
    CHECK (drivers.asio.createdDevices.empty());
    CHECK (drivers.windows.createdDevices.empty());
}

TEST_CASE ("lists of numbers are written with evenly spaced runs as ranges")
{
    CHECK (engine::formatNumbers ({}) == "none");
    CHECK (engine::formatNumbers ({ 48000, 44100, 48000 }) == "44100, 48000");
    CHECK (engine::formatNumbers ({ 64, 128, 256, 512, 1024 }) == "64, 128, 256, 512, 1024");
    CHECK (engine::formatNumbers ({ 1, 2, 3 }) == "1, 2, 3");
    CHECK (engine::formatNumbers ({ 1, 2, 3, 4, 10 }) == "1 to 4 in steps of 1, 10");

    // As JUCE lists an ASIO driver's buffer sizes: evenly spaced, plus the driver's preferred one.
    const auto even = evenSizes (64, 2048, 32);
    std::vector<int> sizes (even.begin(), even.end());
    sizes.push_back (1000);
    CHECK (engine::formatNumbers (sizes) == "64 to 992 in steps of 32, 1000, 1024 to 2048 in steps of 32");
}

TEST_CASE ("the device list names every device, and describes those of a driver or device asked about")
{
    juce::AudioDeviceManager devices;
    addTestDevices (devices, { { "Interface", 0, { 44100.0, 48000.0 }, evenSizes (64, 2048, 32) }, { "Speakers" } });

    const auto plain = engine::listDevices (devices, "", "");
    CHECK (plain.error == "");
    CHECK (plain.text == "Test\n  outputs:\n    Interface\n    Speakers\n  inputs:\n    (none)\n");

    const auto driver = engine::listDevices (devices, "Test", "");
    CHECK (driver.error == "");
    CHECK (driver.text
           == "Test\n"
              "  outputs:\n"
              "    Interface\n"
              "      sample rates: 44100, 48000 Hz (now 44100)\n"
              "      buffer sizes: 64 to 2048 in steps of 32 samples (default 64)\n"
              "    Speakers\n"
              "      sample rates: 44100 Hz (now 44100)\n"
              "      buffer sizes: 256 samples (default 256)\n");

    const auto device = engine::listDevices (devices, "", "Speakers");
    CHECK (device.text == "Test\n  outputs:\n    Speakers\n      sample rates: 44100 Hz (now 44100)\n      buffer sizes: 256 samples (default 256)\n");

    CHECK (engine::listDevices (devices, "ASIO", "").error == "there's no driver called 'ASIO'; the drivers are 'Test'");
    CHECK (engine::listDevices (devices, "Test", "Inter").error
           == "Test has no output device called 'Inter'; did you mean 'Interface'? Its output devices are 'Interface', 'Speakers'");
    CHECK (engine::listDevices (devices, "", "Phones").error == "no driver has an output device called 'Phones'; --list-devices lists them");

    // Asking what a device offers doesn't open it.
    CHECK (devices.getCurrentAudioDevice() == nullptr);
}
