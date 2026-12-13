#pragma once

#include <juce_audio_basics/juce_audio_basics.h>

namespace dsd
{
    /** Abstract destination sink for an OutputBus (secondary WASAPI device or test sink). */
    class OutputSink
    {
    public:
        virtual ~OutputSink() = default;

        virtual void prepare(double sampleRate, int maxBlockSize) = 0;
        virtual void releaseResources() = 0;
        virtual void writeBlock(const juce::AudioBuffer<float>& buffer, int numSamples) = 0;
    };
} // namespace dsd
