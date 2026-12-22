#include "session/AudioOutput.h"

#include "core/Paths.h"
#include "core/units/Units.h"

namespace hocket::session
{
namespace
{
    // Hocket only plays, so far, so no inputs: opening one can ask for the
    // microphone. And it opens its device itself, once it has said which: left
    // to itself, Tracktion opens the device used last time as the Engine is
    // made, before a session can switch to one named, and an ASIO driver whose
    // device is unplugged can hang there, before Ctrl+C is heard.
    struct PlayBehaviour final : tracktion::EngineBehaviour
    {
        bool shouldOpenAudioInputByDefault() override { return false; }
        bool autoInitialiseDeviceManager() override { return false; }
    };

    juce::File fileFrom (const std::filesystem::path& path)
    {
        return path.empty() ? juce::File() : juce::File (juce::String::fromUTF8 (utf8FromPath (path).c_str()));
    }
}

AudioOutput::AudioOutput (const std::filesystem::path& settingsFolder)
    : AudioOutput (std::make_unique<engine::PlayStorage> ("Hocket", fileFrom (settingsFolder)))
{
}

AudioOutput::AudioOutput (std::unique_ptr<engine::PlayStorage> settings)
    : storage (*settings), tracktionEngine (std::move (settings), nullptr, std::make_unique<PlayBehaviour>()),
      playbackDevice (tracktionEngine.getDeviceManager().deviceManager)
{
}

std::string AudioOutput::choose (const engine::DeviceChoice& choice, const Say& say)
{
    chosen = choice;
    starting = engine::choosePlayDevice (tracktionEngine, storage, choice);

    if (starting.error.empty())
        say ({ engine::openingLine (starting) });

    return starting.error;
}

std::string AudioOutput::open()
{
    if (auto error = engine::openChosenDevice (tracktionEngine, storage, starting, chosen); ! error.empty())
        return error;

    auto& devices = tracktionEngine.getDeviceManager().deviceManager;
    return devices.getCurrentAudioDevice() == nullptr ? engine::noDeviceOpened (devices) : std::string();
}

void AudioOutput::settle()
{
    // Let Tracktion catch up with a device change before the Edit picks its outputs.
    auto& manager = tracktionEngine.getDeviceManager();
    manager.deviceManager.dispatchPendingMessages();
    manager.dispatchPendingUpdates();

    // Tracktion applies its first MIDI device scan on its 4-second rescan
    // timer (DeviceManager::initialise replaces the 5 ms one it starts), and
    // applying it rebuilds every playback context, which stops playback.
    // So get the scan done now, before there's anything to stop. A Tracktion
    // bug: every Tracktion update checks whether this is still needed
    // (DEPENDENCIES.md, "Updating Tracktion").
    manager.rescanMidiDeviceList();
}

void AudioOutput::ready (double masterVolume, const Say& say)
{
    say ({ "Playing on " + playbackDevice.description() });

    if (const auto warning = playbackDevice.volumeWarning(); ! warning.empty())
        say ({ warning, true });

    // Before anything plays.
    masterOutput = std::make_unique<engine::MasterOutput> (tracktionEngine.getDeviceManager(), masterVolume);
    say ({ "Master level " + units::format (masterOutput->volume(), units::volume()) + " (--master-volume <dB> changes it)" });
}
}
