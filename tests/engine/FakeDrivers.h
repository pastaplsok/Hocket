#pragma once

// Fake audio drivers for the device tests: a driver type a test names and
// fills with devices it describes, which never make a sound, record each
// device made (where a real ASIO driver loads), opened and deleted, and can
// be unplugged. Added to a device manager, they're the only drivers it has, so
// no real device is ever touched. Used by the engine tests and the device
// start tests (tests/devices).

#include <juce_audio_devices/juce_audio_devices.h>

#include <memory>
#include <utility>
#include <vector>

namespace hocket::testing
{
    class TestDeviceType;

    // What a test device is like.
    struct Offered
    {
        juce::String name;
        int xruns = 0; // what it reports; -1: it doesn't report any, like WASAPI
        juce::Array<double> sampleRates { 44100.0 };
        juce::Array<int> bufferSizes { 256 };
        bool followsRequests = true; // false: it opens at its first rate and size, whatever it's asked for
        juce::String failsToOpen;    // the error it opens with, if any
        double defaultRate = 0.0;    // what it runs at before it's asked; 0: the first rate offered
        int defaultSize = 0;         // its preferred buffer size; 0: the first size offered
        juce::StringArray outputs { "Left", "Right" }; // its output channels' names
    };

    // A device that never makes a sound, and plays a block when a test asks.
    class TestDevice final : public juce::AudioIODevice
    {
    public:
        TestDevice (const Offered& offeredAs, const juce::String& typeName, std::vector<juce::String>& deletedNames, std::vector<juce::String>& openedNames)
            : AudioIODevice (offeredAs.name, typeName), offered (offeredAs), deleted (deletedNames), openings (openedNames)
        {
        }

        ~TestDevice() override
        {
            close();
            deleted.push_back (getName());
        }

        juce::StringArray getOutputChannelNames() override { return offered.outputs; }
        juce::StringArray getInputChannelNames() override { return {}; }
        juce::Array<double> getAvailableSampleRates() override { return offered.sampleRates; }
        juce::Array<int> getAvailableBufferSizes() override { return offered.bufferSizes; }
        int getDefaultBufferSize() override { return offered.defaultSize > 0 ? offered.defaultSize : offered.bufferSizes.getFirst(); }

        juce::String open (const juce::BigInteger&, const juce::BigInteger& outputs, double rate, int size) override
        {
            if (offered.failsToOpen.isNotEmpty())
                return offered.failsToOpen;

            opened = true;
            openings.push_back (getName());

            // Only the channels it has, as real drivers do: Tracktion asks for
            // up to 512, and JUCE makes a channel for each one reported.
            activeOutputs = outputs;
            activeOutputs.setRange (offered.outputs.size(), juce::jmax (0, outputs.getHighestBit() + 1 - offered.outputs.size()), false);

            if (offered.followsRequests && offered.sampleRates.contains (rate))
                sampleRate = rate;

            if (offered.followsRequests && offered.bufferSizes.contains (size))
                blockSize = size;

            return {};
        }

        void close() override
        {
            stop();
            opened = false;
        }

        bool isOpen() override { return opened; }

        void start (juce::AudioIODeviceCallback* newCallback) override
        {
            if (newCallback == nullptr)
                return;

            newCallback->audioDeviceAboutToStart (this);
            callback = newCallback;
        }

        void stop() override
        {
            if (auto* stopping = std::exchange (callback, nullptr))
                stopping->audioDeviceStopped();
        }

        bool isPlaying() override { return callback != nullptr; }
        juce::String getLastError() override { return {}; }
        int getCurrentBufferSizeSamples() override { return blockSize; }
        double getCurrentSampleRate() override { return sampleRate; }
        int getCurrentBitDepth() override { return 32; }
        juce::BigInteger getActiveOutputChannels() const override { return activeOutputs; }
        juce::BigInteger getActiveInputChannels() const override { return {}; }
        int getOutputLatencyInSamples() override { return 0; }
        int getInputLatencyInSamples() override { return 0; }
        int getXRunCount() const noexcept override { return offered.xruns; }

        // One block through whatever the device manager has started on it.
        void playBlock()
        {
            juce::AudioBuffer<float> buffer (offered.outputs.size(), blockSize);
            buffer.clear();

            if (callback != nullptr)
                callback->audioDeviceIOCallbackWithContext (nullptr, 0, buffer.getArrayOfWritePointers(), buffer.getNumChannels(), blockSize, {});
        }

    private:
        Offered offered;
        std::vector<juce::String>& deleted;
        std::vector<juce::String>& openings;
        double sampleRate = offered.defaultRate > 0.0 ? offered.defaultRate : offered.sampleRates.getFirst();
        int blockSize = offered.defaultSize > 0 ? offered.defaultSize : offered.bufferSizes.getFirst();
        bool opened = false;
        juce::BigInteger activeOutputs;
        juce::AudioIODeviceCallback* callback = nullptr;
    };

    // A driver whose devices a test can unplug. The first device is the default.
    class TestDeviceType final : public juce::AudioIODeviceType
    {
    public:
        explicit TestDeviceType (std::vector<Offered> devices, const juce::String& typeName = "Test")
            : AudioIODeviceType (typeName), offered (std::move (devices))
        {
        }

        void scanForDevices() override {}

        juce::StringArray getDeviceNames (bool wantInputNames) const override
        {
            juce::StringArray names;

            if (! wantInputNames)
                for (const auto& device : offered)
                    names.add (device.name);

            return names;
        }

        int getDefaultDeviceIndex (bool forInput) const override { return forInput || offered.empty() ? -1 : 0; }

        int getIndexOfDevice (juce::AudioIODevice* device, bool asInput) const override
        {
            return asInput || device == nullptr ? -1 : getDeviceNames (false).indexOf (device->getName());
        }

        bool hasSeparateInputsAndOutputs() const override { return false; }

        juce::AudioIODevice* createDevice (const juce::String& outputName, const juce::String&) override
        {
            for (const auto& device : offered)
            {
                if (device.name == outputName)
                {
                    createdDevices.push_back (outputName);
                    return new TestDevice (device, getTypeName(), deletedDevices, openedDevices);
                }
            }

            return nullptr;
        }

        // As when a USB interface is unplugged: the device manager hears of it at once.
        void unplug (const juce::String& name)
        {
            std::erase_if (offered, [&name] (const auto& device) { return device.name == name; });
            callDeviceChangeListeners();
        }

        void plugIn (const Offered& device)
        {
            offered.push_back (device);
            callDeviceChangeListeners();
        }

        std::vector<juce::String> deletedDevices; // names, in the order they went
        std::vector<juce::String> createdDevices; // names, in the order they were made: a real ASIO driver loads then
        std::vector<juce::String> openedDevices;  // names, each time one opened

    private:
        std::vector<Offered> offered;
    };

    // Only test devices: with a device type of its own, the manager never
    // creates the real ones (WASAPI, ASIO).
    inline TestDeviceType& addTestDevices (juce::AudioDeviceManager& devices, std::vector<Offered> offered, const juce::String& typeName = "Test")
    {
        auto type = std::make_unique<TestDeviceType> (std::move (offered), typeName);
        auto& added = *type;
        devices.addAudioDeviceType (std::move (type));
        return added;
    }
}
