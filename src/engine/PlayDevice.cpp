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

std::string openPlayDevice (tracktion::Engine& engine, PlayStorage& storage, const DeviceChoice& choice,
                            const std::function<void (const std::string&)>& say)
{
    auto& devices = engine.getDeviceManager().deviceManager;

    // Which device, found by name without opening any, and said first.
    const auto saved = storage.getXmlProperty (tracktion::SettingID::audio_device_setup);
    auto starting = startingDevice (devices, choice, saved.get());

    if (! starting.error.empty())
        return starting.error;

    say ("Opening " + starting.description + " ...");
    storage.startingSetup = std::move (starting.setup);
    engine.getDeviceManager().initialise (0, tracktion::DeviceManager::defaultNumChannelsToOpen);

    // Then the rate and size asked for; and a device named that didn't open
    // above (Tracktion opens the default instead) is tried again, for its error.
    return openDevice (devices, choice);
}
}
