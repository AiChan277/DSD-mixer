#pragma once

#include <juce_audio_devices/juce_audio_devices.h>
#include "Audio/AudioTypes.h"
#include <memory>
#include <string>

namespace dsd
{
    class AudioDeviceManager
    {
    public:
        AudioDeviceManager();
        ~AudioDeviceManager();

        bool initialize(int numInputChannels = 2,
                        int numOutputChannels = 2,
                        const juce::XmlElement* savedStateXml = nullptr);
        /** Initializes a fixed in-memory reference audio device for deterministic UI snapshots
            (48 kHz, 128 samples, independent of Windows default audio hardware). */
        bool initializeForSnapshot();
        void shutdown();

        /** Picks targetSize when supported, else the smallest supported size >= targetSize. */
        static int selectPreferredDefaultBufferSize(const juce::Array<int>& availableSizes,
                                                    int targetSize = DEFAULT_BUFFER_SIZE) noexcept;

        std::unique_ptr<juce::XmlElement> createStateXml() const;

        void addAudioCallback(juce::AudioIODeviceCallback* callback);
        void removeAudioCallback(juce::AudioIODeviceCallback* callback);

        juce::AudioDeviceManager& getJuceManager() noexcept { return juceDeviceManager; }

        double getCurrentSampleRate() const;
        int getCurrentBufferSize() const;
        int getPrimaryInputLatencySamples() const;
        int getPrimaryOutputLatencySamples() const;
        std::string getCurrentOutputDeviceName() const;
        std::string getCurrentInputDeviceName() const;

        WasapiBackendMode getCurrentBackendMode() const;
        std::string getCurrentBackendTypeName() const;
        bool setBackendMode(WasapiBackendMode mode, int preferredBufferSize = DEFAULT_BUFFER_SIZE);

    private:
        juce::AudioDeviceManager juceDeviceManager;
    };
} // namespace dsd
