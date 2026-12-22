#pragma once

// --play's audio device at its start (step 11, part 6): which device, said
// before anything is opened, then opened. Here rather than in hocket-headless,
// so that a test can run it through Tracktion's own device manager with fake
// drivers and a settings file of its own (tests/devices).

#include "engine/PlaybackDevice.h"

#include <tracktion_engine/tracktion_engine.h>

#include <functional>
#include <memory>
#include <string>

namespace hocket::engine
{
    // Tracktion's settings (Settings.xml in %APPDATA%\<app name>, or in
    // `folder`), through which --play hands Tracktion's device manager the
    // setup to start on. The Engine it's given to must be made with
    // EngineBehaviour::autoInitialiseDeviceManager() false, so that nothing
    // opens before openPlayDevice says what will.
    class PlayStorage final : public tracktion::PropertyStorage
    {
    public:
        explicit PlayStorage (const juce::String& appName, const juce::File& folder = {});

        juce::File getAppPrefsFolder() override;
        juce::File getAppCacheFolder() override;

        std::unique_ptr<juce::XmlElement> getXmlProperty (tracktion::SettingID) override;
        void setXmlProperty (tracktion::SettingID, const juce::XmlElement&) override;

        // Handed to the device manager in place of the saved setup, once.
        std::unique_ptr<juce::XmlElement> startingSetup;

        // While true, the device manager's saves of its setup are dropped.
        bool holdingDeviceSetup = false;

    private:
        juce::File folder;
    };

    // Which device --play opens on `engine`, whose settings are `storage`: the
    // one named by --driver or --device, or else the one used last time, or
    // else the system default (startingDevice). Nothing is opened, and no
    // driver loaded.
    StartingDevice choosePlayDevice (tracktion::Engine& engine, PlayStorage& storage, const DeviceChoice& choice);

    // "Opening ASIO: FL Studio ASIO ...", to say before openChosenDevice.
    std::string openingLine (const StartingDevice& starting);

    // Opens the device choosePlayDevice chose, then the sample rate and buffer
    // size asked for (openDevice). Returns an error, with nothing more opened;
    // or an empty string. Apart from the choosing, so that a window can draw
    // what's being opened before this, which a driver can hang in. `starting`
    // is used up. After an error, choose again, and open that.
    std::string openChosenDevice (tracktion::Engine& engine, PlayStorage& storage, StartingDevice& starting, const DeviceChoice& choice);

    // Both, one after the other. `say` gets "Opening <it> ..." before any
    // device is opened, so a driver that hangs there shows where.
    std::string openPlayDevice (tracktion::Engine& engine, PlayStorage& storage, const DeviceChoice& choice,
                                const std::function<void (const std::string&)>& say);
}
