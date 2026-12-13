#include "Audio/AudioDeviceManager.h"

namespace dsd
{
    AudioDeviceManager::AudioDeviceManager()
    {
    }

    AudioDeviceManager::~AudioDeviceManager()
    {
        shutdown();
    }

    int AudioDeviceManager::selectPreferredDefaultBufferSize(const juce::Array<int>& availableSizes,
                                                             int targetSize) noexcept
    {
        if (availableSizes.isEmpty())
            return targetSize;

        if (availableSizes.contains(targetSize))
            return targetSize;

        int smallestAtOrAbove = 0;
        int largestBelow = 0;
        for (const int size : availableSizes)
        {
            if (size <= 0)
                continue;

            if (size >= targetSize)
            {
                if (smallestAtOrAbove == 0 || size < smallestAtOrAbove)
                    smallestAtOrAbove = size;
            }
            else if (size > largestBelow)
            {
                largestBelow = size;
            }
        }

        if (smallestAtOrAbove > 0)
            return smallestAtOrAbove;

        return (largestBelow > 0) ? largestBelow : targetSize;
    }

    bool AudioDeviceManager::initialize(int numInputChannels,
                                        int numOutputChannels,
                                        const juce::XmlElement* savedStateXml)
    {
        juce::AudioDeviceManager::AudioDeviceSetup setup;
        setup.sampleRate = DEFAULT_SAMPLE_RATE;
        setup.bufferSize = DEFAULT_BUFFER_SIZE;

        const bool hasSavedSetup = (savedStateXml != nullptr && savedStateXml->hasTagName("DEVICESETUP"));
        juce::String err = juceDeviceManager.initialise(numInputChannels,
                                                       numOutputChannels,
                                                       hasSavedSetup ? savedStateXml : nullptr,
                                                       true, // select default device on failure
                                                       {},
                                                       hasSavedSetup ? nullptr : &setup);

        if (err.isNotEmpty())
        {
            // Fallback with default system settings if preferred setup could not open
            err = juceDeviceManager.initialiseWithDefaultDevices(numInputChannels, numOutputChannels);
        }

        if (!hasSavedSetup)
        {
            if (auto* device = juceDeviceManager.getCurrentAudioDevice())
            {
                const int preferredSize = selectPreferredDefaultBufferSize(
                    device->getAvailableBufferSizes(), DEFAULT_BUFFER_SIZE);
                if (preferredSize > 0 && device->getCurrentBufferSizeSamples() != preferredSize)
                {
                    auto adjustedSetup = juceDeviceManager.getAudioDeviceSetup();
                    adjustedSetup.bufferSize = preferredSize;
                    const juce::String adjustErr = juceDeviceManager.setAudioDeviceSetup(adjustedSetup, false);
                    if (adjustErr.isNotEmpty())
                        juceDeviceManager.initialiseWithDefaultDevices(numInputChannels, numOutputChannels);
                }
            }
        }

        return err.isEmpty() || juceDeviceManager.getCurrentAudioDevice() != nullptr;
    }

    std::unique_ptr<juce::XmlElement> AudioDeviceManager::createStateXml() const
    {
        return juceDeviceManager.createStateXml();
    }

    void AudioDeviceManager::shutdown()
    {
        juceDeviceManager.closeAudioDevice();
    }

    void AudioDeviceManager::addAudioCallback(juce::AudioIODeviceCallback* callback)
    {
        juceDeviceManager.addAudioCallback(callback);
    }

    void AudioDeviceManager::removeAudioCallback(juce::AudioIODeviceCallback* callback)
    {
        juceDeviceManager.removeAudioCallback(callback);
    }

    double AudioDeviceManager::getCurrentSampleRate() const
    {
        if (auto* device = juceDeviceManager.getCurrentAudioDevice())
            return device->getCurrentSampleRate();
        return DEFAULT_SAMPLE_RATE;
    }

    int AudioDeviceManager::getCurrentBufferSize() const
    {
        if (auto* device = juceDeviceManager.getCurrentAudioDevice())
            return device->getCurrentBufferSizeSamples();
        return DEFAULT_BUFFER_SIZE;
    }

    std::string AudioDeviceManager::getCurrentOutputDeviceName() const
    {
        if (auto* device = juceDeviceManager.getCurrentAudioDevice())
            return device->getName().toStdString();
        return "Default Output";
    }

    std::string AudioDeviceManager::getCurrentInputDeviceName() const
    {
        if (auto* device = juceDeviceManager.getCurrentAudioDevice())
        {
            auto activeInputs = device->getActiveInputChannels();
            if (activeInputs.countNumberOfSetBits() > 0)
                return device->getName().toStdString();
        }
        return "Default Input";
    }
} // namespace dsd
