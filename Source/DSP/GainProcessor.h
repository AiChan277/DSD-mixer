#pragma once

#include <cmath>
#include <algorithm>

namespace dsd
{
    class GainProcessor
    {
    public:
        static constexpr double kDefaultRampMs = 5.0; // BCAST 4.2 default ramp time

        GainProcessor() = default;

        static inline float dbToLinear(float db) noexcept
        {
            if (db <= -60.0f)
                return 0.0f;
            return std::pow(10.0f, db / 20.0f);
        }

        static inline float linearToDb(float linear) noexcept
        {
            if (linear <= 0.000001f)
                return -60.0f;
            return 20.0f * std::log10(linear);
        }

        void prepare(double sampleRate, double defaultRampMs = kDefaultRampMs) noexcept
        {
            currentSampleRate = (sampleRate > 0.0) ? sampleRate : 48000.0;
            defaultRampDurationMs = (defaultRampMs >= 0.0) ? defaultRampMs : kDefaultRampMs;
        }

        int getRampSamples(double rampMs = -1.0) const noexcept
        {
            const double effectiveMs = (rampMs >= 0.0) ? rampMs : defaultRampDurationMs;
            if (effectiveMs <= 0.0)
                return 0;
            return std::max(1, static_cast<int>(std::llround(currentSampleRate * (effectiveMs / 1000.0))));
        }

        void setTargetGainLinear(float linearGain, double rampMs = -1.0) noexcept
        {
            if (linearGain == targetGain && rampMs < 0.0)
                return;
            if (linearGain == targetGain && remaining == 0)
                return;

            targetGain = linearGain;
            const int n = getRampSamples(rampMs);
            if (n <= 0 || currentGain == targetGain)
            {
                currentGain = targetGain;
                remaining = 0;
                stepPerSample = 0.0f;
                return;
            }

            remaining = n;
            stepPerSample = (targetGain - currentGain) / static_cast<float>(n);
        }

        void setTargetGainDb(float gainDb, double rampMs = -1.0) noexcept
        {
            setTargetGainLinear(dbToLinear(gainDb), rampMs);
        }

        void reset(float initialGain = 1.0f) noexcept
        {
            currentGain = initialGain;
            targetGain = initialGain;
            stepPerSample = 0.0f;
            remaining = 0;
        }

        float getCurrentGain() const noexcept { return currentGain; }
        float getTargetGain() const noexcept { return targetGain; }
        int getRemainingSamples() const noexcept { return remaining; }
        bool isRamping() const noexcept { return remaining > 0; }
        double getSampleRate() const noexcept { return currentSampleRate; }
        double getDefaultRampMs() const noexcept { return defaultRampDurationMs; }

        inline void processBlock(float* const* channelData, int numChannels, int numSamples) noexcept
        {
            if (numSamples <= 0)
                return;

            if (remaining <= 0)
            {
                currentGain = targetGain;
                if (currentGain <= 0.0f)
                {
                    for (int ch = 0; ch < numChannels; ++ch)
                    {
                        if (channelData[ch] != nullptr)
                            std::fill_n(channelData[ch], numSamples, 0.0f);
                    }
                    return;
                }
                if (currentGain == 1.0f)
                {
                    return; // unity gain, no-op
                }

                for (int ch = 0; ch < numChannels; ++ch)
                {
                    if (channelData[ch] != nullptr)
                    {
                        for (int i = 0; i < numSamples; ++i)
                            channelData[ch][i] *= currentGain;
                    }
                }
                return;
            }

            // Linear sample-accurate ramp reaching exact targetGain at sample N-1.
            for (int i = 0; i < numSamples; ++i)
            {
                if (remaining > 0)
                {
                    --remaining;
                    if (remaining == 0)
                        currentGain = targetGain;
                    else
                        currentGain += stepPerSample;
                }

                for (int ch = 0; ch < numChannels; ++ch)
                {
                    if (channelData[ch] != nullptr)
                        channelData[ch][i] *= currentGain;
                }
            }
        }

    private:
        double currentSampleRate{48000.0};
        double defaultRampDurationMs{kDefaultRampMs};
        float currentGain{1.0f};
        float targetGain{1.0f};
        float stepPerSample{0.0f};
        int remaining{0};
    };
} // namespace dsd
