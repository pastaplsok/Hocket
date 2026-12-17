#pragma once

// The audio device that hocket-headless --play plays on: opening the one asked
// for, what --list-devices says about the devices there are, and what --play
// says about its device when it starts and when it stops.
//
// The device manager can replace its device during a run: when the one in use
// disappears (a USB interface unplugged, say), it closes it, which deletes it,
// and opens another. So nothing here keeps a pointer to a device: each call
// asks the manager for the one open now.

#include <juce_audio_devices/juce_audio_devices.h>

#include <memory>
#include <string>
#include <vector>

namespace hocket::engine
{
    // What --play asks for. Empty names and zeros keep what's open.
    struct DeviceChoice
    {
        std::string driver; // a driver type, as --list-devices prints it, e.g. "ASIO"
        std::string device; // an output device, as --list-devices prints it
        int sampleRate = 0; // Hz
        int bufferSize = 0; // samples
    };

    // Switches to the driver type and output device asked for, by the names
    // --list-devices prints: with only a driver, its default device; with only
    // a device, the first driver that lists it; with neither, it keeps what's
    // open. Then sets the sample rate and buffer size asked for, if the device
    // offers them; one it doesn't offer changes nothing. Tracktion saves what's
    // open for the next run. Returns an error, or an empty string. A device that
    // won't open gets the driver's other outputs, a line of options for each.
    std::string openDevice (juce::AudioDeviceManager& devices, const DeviceChoice& choice);

    // The device --play opens first (step 11, after the demo song): the one
    // named, by --driver or --device; or else the one used last time, as
    // Tracktion saved it (`saved`, its audio device setup); or else the
    // system's default. Worked out from the drivers' lists alone, so deciding
    // opens nothing and loads no driver. Tracktion used to open the saved
    // device before --play switched to the one named, and an ASIO driver
    // whose device is unplugged can hang there, before Ctrl+C is heard.
    struct StartingDevice
    {
        // For Tracktion's device manager to initialise with, in place of the
        // saved setup. With a device named: the saved setup (MIDI inputs and
        // all) with no device in it, on the named device's driver, so that
        // Tracktion opens nothing, and openStartingDevice opens the device
        // itself. Null: the saved setup as it is, or the default when nothing
        // was saved, which Tracktion opens.
        std::unique_ptr<juce::XmlElement> setup;

        // The device named, by --driver or --device; empty when none was.
        juce::String driver, device;

        // What the device named is asked for: the saved rate and size, as
        // --play asked a device it switched to before the fix (the cold
        // review's finding 1); 0 when nothing was saved, for the device's own.
        double sampleRate = 0.0;
        int bufferSize = 0;

        // For "Opening <description> ...": "ASIO: FL Studio ASIO", "ASIO:
        // FL Studio ASIO (the device used last time)", or "the system's
        // default output device".
        std::string description;

        // A device named that isn't there, as openDevice says it; then nothing is opened.
        std::string error;
    };

    StartingDevice startingDevice (juce::AudioDeviceManager& devices, const DeviceChoice& choice, const juce::XmlElement* saved);

    // Opens the device named in `starting`, on a device manager initialised
    // with its setup, at the rate and size it asks for or the nearest the
    // device offers. With no fallback: if it doesn't open, the error (as
    // openDevice gives it, with the driver's other outputs), and no other
    // device is made, so no other driver loaded (the cold review's finding 2).
    // Nothing to do, and no error, when no device was named.
    std::string openStartingDevice (juce::AudioDeviceManager& devices, const StartingDevice& starting);

    // For --play when no device opened by itself (the one used last time, then
    // its driver's default): what to try, the driver's outputs with a line of
    // options for each.
    std::string noDeviceOpened (juce::AudioDeviceManager& devices);

    struct DeviceList
    {
        std::string text;  // what --list-devices prints
        std::string error; // or why it can't
    };

    // Every driver type with its output and input devices, by name. With a
    // driver or device named, only those, and for each of their output devices,
    // the sample rates and buffer sizes it offers. Finding those out loads the
    // device's driver (without starting it), which could upset another program
    // using the same ASIO driver, so it's only done for the devices named.
    DeviceList listDevices (juce::AudioDeviceManager& devices, const std::string& driver, const std::string& device);

    // Sorted, with runs of four or more evenly spaced values written as a range:
    // "64 to 2048 in steps of 32", "44100, 48000". "none" when there are none.
    std::string formatNumbers (std::vector<int> values);

    // For a driver type that may bypass the Windows volume slider (ASIO, and
    // Windows Audio's exclusive mode), a warning that the device's own volume
    // control sets the level, so turn it down; empty for others. A loud
    // surprise through headphones is the worry (PROGRESS.md, Loose ends).
    std::string volumeWarning (const juce::String& driverType);

    class PlaybackDevice
    {
    public:
        explicit PlaybackDevice (juce::AudioDeviceManager& devices);

        // "Windows Audio: Speakers, 48000 Hz, 480 samples (10.0 ms)"; empty if no device is open.
        std::string description() const;

        // volumeWarning for the device open now.
        std::string volumeWarning() const;

        // The xruns since the device opened, for the end of a run: the driver's
        // count where it keeps one (many don't: WASAPI, ASIO4ALL and FL Studio
        // ASIO among them), and JUCE's count of audio callbacks that took longer
        // than their block.
        // "the driver reported 0 xruns, and no audio callback took longer than its block"
        std::string xrunReport() const;

    private:
        juce::AudioDeviceManager& devices;
    };
}
