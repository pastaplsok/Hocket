#include "engine/PlayDevice.h"

namespace hocket::engine
{
PlayStorage::PlayStorage (const juce::String& appName, const juce::File& folderToUse)
    : PropertyStorage (appName), folder (folderToUse)
{
}

juce::File PlayStorage::getAppPrefsFolder()
{
    return folder == juce::File() ? PropertyStorage::getAppPrefsFolder() : folder;
}

juce::File PlayStorage::getAppCacheFolder()
{
    return folder == juce::File() ? PropertyStorage::getAppCacheFolder() : folder;
}

std::unique_ptr<juce::XmlElement> PlayStorage::getXmlProperty (tracktion::SettingID setting)
{
    if (setting == tracktion::SettingID::audio_device_setup && startingSetup != nullptr)
        return std::move (startingSetup);

    return PropertyStorage::getXmlProperty (setting);
}

void PlayStorage::setXmlProperty (tracktion::SettingID setting, const juce::XmlElement& xml)
{
    if (setting == tracktion::SettingID::audio_device_setup && holdingDeviceSetup)
        return;

    PropertyStorage::setXmlProperty (setting, xml);
}

StartingDevice choosePlayDevice (tracktion::Engine& engine, PlayStorage& storage, const DeviceChoice& choice)
{
    const auto saved = storage.getXmlProperty (tracktion::SettingID::audio_device_setup);
    return startingDevice (engine.getDeviceManager().deviceManager, choice, saved.get());
}

std::string openingLine (const StartingDevice& starting)
{
    return "Opening " + starting.description + " ...";
}

std::string openPlayDevice (tracktion::Engine& engine, PlayStorage& storage, const DeviceChoice& choice,
                            const std::function<void (const std::string&)>& say)
{
    auto starting = choosePlayDevice (engine, storage, choice);

    if (! starting.error.empty())
        return starting.error;

    say (openingLine (starting));
    return openChosenDevice (engine, storage, starting, choice);
}

std::string openChosenDevice (tracktion::Engine& engine, PlayStorage& storage, StartingDevice& starting, const DeviceChoice& choice)
{
    auto& devices = engine.getDeviceManager().deviceManager;

    // With a device named, Tracktion initialises on its driver with no device,
    // which it would save, so its saves of the setup are held until the device
    // named is open; if it doesn't open, they stay held, and Settings.xml
    // keeps what it had. Without one, Tracktion opens the saved setup (or the
    // default), as before.
    const auto named = starting.device.isNotEmpty();
    storage.startingSetup = std::move (starting.setup);
    storage.holdingDeviceSetup = named;
    engine.getDeviceManager().initialise (0, tracktion::DeviceManager::defaultNumChannelsToOpen);

    if (const auto error = openStartingDevice (devices, starting); ! error.empty())
        return error;

    // With a device named, Tracktion's list of outputs was made with none open,
    // so it's empty: made again now from the layout stored for this driver
    // (which outputs are on, and how they're paired), before its next save
    // would write the empty one over it (the second cold review). Without one,
    // the list is already the open device's, and this changes nothing.
    engine.getDeviceManager().rescanWaveDeviceList();

    storage.holdingDeviceSetup = false;

    // Then the rate and size asked for by --sample-rate and --buffer-size.
    return openDevice (devices, choice);
}
}
