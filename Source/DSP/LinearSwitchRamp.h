#pragma once

#include <algorithm>
#include <cmath>

namespace dsd
{
    /** Sample-accurate linear crossfade ramp for audible DSP switches (ARCH RT-3).
        Reaches the exact target value in durationSec (default 3 ms) with no tail. */
    class LinearSwitchRamp
    {
    public:
        static constexpr double kDefaultRampSec = 0.003; // 3 ms (144 samples @ 48 kHz)

        void prepare(double sampleRate, double rampDurationSec = kDefaultRampSec) noexcept
        {
            const double safeRate = (sampleRate > 0.0) ? sampleRate : 48000.0;
            const double safeSec = (rampDurationSec > 0.0) ? rampDurationSec : kDefaultRampSec;
            rampSamples = std::max(1, static_cast<int>(std::llround(safeRate * safeSec)));
            recomputeStep();
        }

        void reset(float value) noexcept
        {
            current = value;
            target = value;
            stepPerSample = 0.0f;
            remaining = 0;
        }

        void setTarget(float nextTarget) noexcept
        {
            if (nextTarget != target)
            {
                target = nextTarget;
                recomputeStep();
            }
        }

        bool isRamping() const noexcept { return remaining > 0; }
        bool isSettled() const noexcept { return remaining == 0 && current == target; }
        float getCurrent() const noexcept { return current; }
        float getTarget() const noexcept { return target; }
        int getRampLengthSamples() const noexcept { return rampSamples; }

        inline float nextSample() noexcept
        {
            if (remaining > 0)
            {
                --remaining;
                if (remaining == 0)
                    current = target;
                else
                    current += stepPerSample;
            }
            return current;
        }

    private:
        void recomputeStep() noexcept
        {
            if (current == target)
            {
                remaining = 0;
                stepPerSample = 0.0f;
            }
            else
            {
                remaining = rampSamples;
                stepPerSample = (target - current) / static_cast<float>(rampSamples);
            }
        }

        int rampSamples{144};
        float current{0.0f};
        float target{0.0f};
        float stepPerSample{0.0f};
        int remaining{0};
    };
} // namespace dsd
