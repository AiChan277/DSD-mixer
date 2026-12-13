#include "Audio/AudioDeviceManager.h"

namespace dsd
{
    namespace
    {
        class SnapshotAudioIODevice final : public juce::AudioIODevice
        {
        public:
            SnapshotAudioIODevice(const juce::String& devName, const juce::String& devTypeName)
                : juce::AudioIODevice(devName, devTypeName)
            {
            }

            juce::StringArray getOutputChannelNames() override { return { "Output channel 1", "Output channel 2" }; }
            juce::StringArray getInputChannelNames() override { return { "Input channel 1", "Input channel 2" }; }
            juce::Array<double> getAvailableSampleRates() override { return { DEFAULT_SAMPLE_RATE }; }
            juce::Array<int> getAvailableBufferSizes() override { return { DEFAULT_BUFFER_SIZE, 256, 512 }; }
            int getDefaultBufferSize() override { return DEFAULT_BUFFER_SIZE; }

            juce::String open(const juce::BigInteger& inputChannels,
                              const juce::BigInteger& outputChannels,
                              double sampleRate,
                              int bufferSizeSamples) override
            {
                activeInputs = inputChannels;
                activeOutputs = outputChannels;
                currentRate = (sampleRate > 0.0) ? sampleRate : DEFAULT_SAMPLE_RATE;
                currentBlockSize = (bufferSizeSamples > 0) ? bufferSizeSamples : DEFAULT_BUFFER_SIZE;
                opened = true;
                return {};
            }

            void close() override
            {
                stop();
                opened = false;
            }

            bool isOpen() override { return opened; }

            void start(juce::AudioIODeviceCallback* cb) override
            {
                activeCallback = cb;
                playing = true;
                if (activeCallback != nullptr)
                    activeCallback->audioDeviceAboutToStart(this);
            }

            void stop() override
            {
                playing = false;
                if (auto* cb = activeCallback)
                {
                    activeCallback = nullptr;
                    cb->audioDeviceStopped();
                }
            }

            bool isPlaying() override { return playing; }
            juce::String getLastError() override { return {}; }
            int getCurrentBufferSizeSamples() override { return currentBlockSize; }
            double getCurrentSampleRate() override { return currentRate; }
            int getCurrentBitDepth() override { return 32; }
            juce::BigInteger getActiveOutputChannels() const override { return activeOutputs; }
            juce::BigInteger getActiveInputChannels() const override { return activeInputs; }
            int getOutputLatencyInSamples() override { return currentBlockSize; }
            int getInputLatencyInSamples() override { return currentBlockSize; }

        private:
            juce::BigInteger activeInputs;
            juce::BigInteger activeOutputs;
            double currentRate{DEFAULT_SAMPLE_RATE};
            int currentBlockSize{DEFAULT_BUFFER_SIZE};
            bool opened{false};
            bool playing{false};
            juce::AudioIODeviceCallback* activeCallback{nullptr};
        };

        class SnapshotAudioIODeviceType final : public juce::AudioIODeviceType
        {
        public:
            SnapshotAudioIODeviceType() : juce::AudioIODeviceType("Reference Audio") {}

            void scanForDevices() override {}

            juce::StringArray getDeviceNames(bool wantInputNames) const override
            {
                return wantInputNames
                    ? juce::StringArray{ "Reference Input (Ch 1-2)" }
                    : juce::StringArray{ "Reference Output (Ch 1-2)" };
            }

            int getDefaultDeviceIndex(bool) const override { return 0; }
            int getIndexOfDevice(juce::AudioIODevice*, bool) const override { return 0; }
            bool hasSeparateInputsAndOutputs() const override { return true; }

            juce::AudioIODevice* createDevice(const juce::String& outputDeviceName,
                                              const juce::String& inputDeviceName) override
            {
                const juce::String chosenName = outputDeviceName.isNotEmpty()
                    ? outputDeviceName
                    : (inputDeviceName.isNotEmpty() ? inputDeviceName : juce::String("Reference Output (Ch 1-2)"));
                return new SnapshotAudioIODevice(chosenName, getTypeName());
            }
        };
    } // namespace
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

    bool AudioDeviceManager::initializeForSnapshot()
    {
        juceDeviceManager.closeAudioDevice();
        juceDeviceManager.addAudioDeviceType(std::make_unique<SnapshotAudioIODeviceType>());
        juceDeviceManager.setCurrentAudioDeviceType("Reference Audio", false);

        juce::AudioDeviceManager::AudioDeviceSetup setup;
        setup.inputDeviceName = "Reference Input (Ch 1-2)";
        setup.outputDeviceName = "Reference Output (Ch 1-2)";
        setup.sampleRate = DEFAULT_SAMPLE_RATE;
        setup.bufferSize = DEFAULT_BUFFER_SIZE;
        setup.useDefaultInputChannels = true;
        setup.useDefaultOutputChannels = true;

        const juce::String err = juceDeviceManager.initialise(2, 2, nullptr, false, {}, &setup);
        return err.isEmpty() && juceDeviceManager.getCurrentAudioDevice() != nullptr;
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

    int AudioDeviceManager::getPrimaryInputLatencySamples() const
    {
        if (auto* device = juceDeviceManager.getCurrentAudioDevice())
            return std::max(0, device->getInputLatencyInSamples());
        return 0;
    }

    int AudioDeviceManager::getPrimaryOutputLatencySamples() const
    {
        if (auto* device = juceDeviceManager.getCurrentAudioDevice())
            return std::max(0, device->getOutputLatencyInSamples());
        return DEFAULT_BUFFER_SIZE;
    }

    WasapiBackendMode AudioDeviceManager::getCurrentBackendMode() const
    {
        return wasapiBackendModeFromString(juceDeviceManager.getCurrentAudioDeviceType().toStdString());
    }

    std::string AudioDeviceManager::getCurrentBackendTypeName() const
    {
        return juceDeviceManager.getCurrentAudioDeviceType().toStdString();
    }

    bool AudioDeviceManager::setBackendMode(WasapiBackendMode mode, int preferredBufferSize)
    {
        const juce::String targetType(wasapiBackendModeToJuceTypeName(mode));
        bool hasType = false;
        for (auto* t : juceDeviceManager.getAvailableDeviceTypes())
        {
            if (t != nullptr && t->getTypeName() == targetType)
            {
                hasType = true;
                break;
            }
        }
        if (!hasType)
            return false;

        auto setup = juceDeviceManager.getAudioDeviceSetup();
        if (preferredBufferSize > 0)
            setup.bufferSize = preferredBufferSize;

        juceDeviceManager.setCurrentAudioDeviceType(targetType, true);
        if (auto* dev = juceDeviceManager.getCurrentAudioDevice())
        {
            const int chosen = selectPreferredDefaultBufferSize(
                dev->getAvailableBufferSizes(),
                preferredBufferSize > 0 ? preferredBufferSize : DEFAULT_BUFFER_SIZE);
            if (chosen > 0 && dev->getCurrentBufferSizeSamples() != chosen)
            {
                setup = juceDeviceManager.getAudioDeviceSetup();
                setup.bufferSize = chosen;
                juceDeviceManager.setAudioDeviceSetup(setup, true);
            }
            return true;
        }
        return false;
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
