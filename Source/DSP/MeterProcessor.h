#pragma once

#include "Audio/AudioTypes.h"
#include <algorithm>
#include <cmath>

namespace dsd
{
    class MeterProcessor
    {
    public:
        MeterProcessor() = default;

        void prepare(double sampleRate) noexcept;
        void reset() noexcept;

        void processBlock(const float* left, const float* right, int numSamples, MeterValues& outValues) noexcept;

    private:
        double currentSampleRate{48000.0};

        // Time-based IEC 60268-18 sample-peak & 300 ms RMS ballistics (ARCH RT-4, BCAST 4.3, B8)
        static constexpr double kFallDbPerWindow = 20.0;
        static constexpr double kFallWindowSec = 1.7;
        static constexpr double kPeakHoldSec = 2.0;
        static constexpr double kRmsTimeConstantSec = 0.300;
        static constexpr double kSilenceFloor = 1.0e-12;

        double samplePeakDecayCoeff{0.999971784};
        double rmsAlpha{0.000069442};
        double holdSamplesMax{96000.0}; // 2.0 seconds @ 48 kHz

        double envPeakL{0.0};
        double envPeakR{0.0};
        double rmsSqL{0.0};
        double rmsSqR{0.0};

        double holdSamplesRemainingL{0.0};
        double holdSamplesRemainingR{0.0};
        double peakHoldL{0.0};
        double peakHoldR{0.0};

        int warmupSamplesRemaining{0}; // Startup transient suppression (250 ms)
    };
} // namespace dsd
