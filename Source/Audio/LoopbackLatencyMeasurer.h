#pragma once

#include "Audio/AudioTypes.h"
#include "Audio/AudioEngine.h"
#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_core/juce_core.h>
#include <vector>

namespace dsd
{
    struct LoopbackDevicePair
    {
        juce::String label;
        juce::String renderDevice;
        juce::String captureDevice;
    };

    struct LoopbackMeasurementEntry
    {
        juce::String backendName;
        WasapiBackendMode backendMode{WasapiBackendMode::Shared};
        juce::String transportMode;      // "duplex", "bridge", "unavailable", "blocked"
        juce::String renderDevice;
        juce::String captureDevice;

        int requestedBlockSize{128};
        int actualOutputBlockSize{0};
        int actualInputBlockSize{0};
        double sampleRate{DEFAULT_SAMPLE_RATE};

        int reportedEngineSamples{0};
        double reportedEngineMs{0.0};

        bool succeeded{false};
        double measuredRoundTripSamples{0.0};
        double measuredRoundTripMs{0.0};
        float peakAmplitude{0.0f};
        double correlationConfidence{0.0}; // peak normalized cross-correlation [0..1]
        juce::String notes;
    };

    struct LoopbackMeasurementReport
    {
        std::vector<LoopbackMeasurementEntry> entries;

        juce::String toMarkdownTable() const;
        juce::String toJsonString() const;
    };

    class LoopbackLatencyMeasurer
    {
    public:
        // Generates a deterministic zero-mean MLS PRBS probe sequence (LFSR-7, 127 samples).
        static std::vector<float> generatePrbsProbe(float amplitude = 0.35f);

        // Computes sub-sample peak normalized cross-correlation lag of `probe` inside `captured`.
        // Returns true if correlationConfidence >= minConfidence and lag >= 0.
        static bool findCorrelationLag(const std::vector<float>& probe,
                                       const std::vector<float>& captured,
                                       double& outExactLagSamples,
                                       double& outConfidence,
                                       float& outPeakAmplitude,
                                       double minConfidence = 0.35);

        // Enumerates available virtual loopback render/capture device pairs for a given backend.
        static std::vector<LoopbackDevicePair> discoverVirtualLoopbackPairs(WasapiBackendMode mode);

        // Offline synthetic loopback verification across an AudioEngine instance (for deterministic tests).
        static LoopbackMeasurementEntry measureEngineInternal(AudioEngine& engine, int blockSize, double sampleRate);

        // Measures one backend at a requested block size across a virtual loopback device pair.
        static LoopbackMeasurementEntry measureWasapiBackend(WasapiBackendMode mode,
                                                             int requestedBlockSize,
                                                             double targetSampleRate = DEFAULT_SAMPLE_RATE,
                                                             const juce::String& preferredRender = {},
                                                             const juce::String& preferredCapture = {});

        // Sweeps Shared, LowLatency (IAudioClient3), Exclusive, and ASIO at 64, 128, and 256 samples.
        static LoopbackMeasurementReport measureAllBackends(
            const std::vector<int>& blockSizes = { 64, 128, 256 },
            double targetSampleRate = DEFAULT_SAMPLE_RATE,
            const juce::String& preferredRender = {},
            const juce::String& preferredCapture = {});
    };
} // namespace dsd
