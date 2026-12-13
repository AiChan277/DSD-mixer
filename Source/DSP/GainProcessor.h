#pragma once

#include "DSP/FaderTaper.h"
#include <atomic>
#include <cmath>
#include <algorithm>
#include <cstdint>

namespace dsd
{
    struct AtomicRampTarget
    {
        std::atomic<float> value{0.0f};
        std::atomic<float> rampMs{-1.0f};
        std::atomic<bool> dbDomain{false};
        std::atomic<uint32_t> writeGen{0};

        void store(float v, float ms = -1.0f, bool inDb = false) noexcept
        {
            value.store(v, std::memory_order_relaxed);
            rampMs.store(ms, std::memory_order_relaxed);
            dbDomain.store(inDb, std::memory_order_relaxed);
            writeGen.fetch_add(1, std::memory_order_release);
        }
    };

    class GainProcessor
    {
    public:
        static constexpr double kDefaultRampMs = 5.0; // BCAST 4.2 default ramp time

        GainProcessor() = default;

        static inline float dbToLinear(float db) noexcept
        {
            return FaderTaper::dbToLinear(db);
        }

        static inline float linearToDb(float linear) noexcept
        {
            if (linear <= 0.000001f)
                return -60.0f;
            return FaderTaper::linearToDb(linear);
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

            dbDomainRamping = false;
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

        void setTargetGainDb(float gainDb, double rampMs = -1.0, bool rampInDbDomain = false) noexcept
        {
            if (!rampInDbDomain)
            {
                setTargetGainLinear(dbToLinear(gainDb), rampMs);
                return;
            }

            const float linTarget = dbToLinear(gainDb);
            const int n = getRampSamples(rampMs);
            if (n <= 0 || std::abs(currentGain - linTarget) < 1.0e-7f)
            {
                dbDomainRamping = false;
                targetGain = linTarget;
                currentGain = linTarget;
                currentDb = gainDb;
                targetDb = gainDb;
                remaining = 0;
                stepPerSample = 0.0f;
                return;
            }

            const float startDb = (currentGain <= 0.000001f)
                                      ? -60.0f
                                      : std::clamp(linearToDb(currentGain), -60.0f, 36.0f);
            if (std::abs(startDb - gainDb) < 1.0e-4f)
            {
                dbDomainRamping = false;
                targetGain = linTarget;
                currentGain = linTarget;
                currentDb = gainDb;
                targetDb = gainDb;
                remaining = 0;
                stepPerSample = 0.0f;
                return;
            }

            dbDomainRamping = true;
            currentDb = startDb;
            targetDb = gainDb;
            targetGain = linTarget;
            remaining = n;
            stepDb = (targetDb - currentDb) / static_cast<float>(n);
        }

        void reset(float initialGain = 1.0f) noexcept
        {
            dbDomainRamping = false;
            currentGain = initialGain;
            targetGain = initialGain;
            currentDb = linearToDb(initialGain);
            targetDb = currentDb;
            stepDb = 0.0f;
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

            // Sample-accurate ramp reaching exact targetGain at sample N-1.
            for (int i = 0; i < numSamples; ++i)
            {
                if (remaining > 0)
                {
                    --remaining;
                    if (remaining == 0)
                    {
                        currentGain = targetGain;
                        dbDomainRamping = false;
                    }
                    else if (dbDomainRamping)
                    {
                        currentDb += stepDb;
                        currentGain = dbToLinear(currentDb);
                    }
                    else
                    {
                        currentGain += stepPerSample;
                    }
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
        float currentDb{0.0f};
        float targetDb{0.0f};
        float stepDb{0.0f};
        bool dbDomainRamping{false};
        int remaining{0};
    };
} // namespace dsd
