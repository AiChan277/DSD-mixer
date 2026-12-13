#pragma once

#include <algorithm>
#include <array>
#include <cmath>

namespace dsd
{
    // Variable Butterworth High-Pass Filter (6, 12, 18, 24 dB/oct; 20..400 Hz).
    // Default cutoff: 80 Hz, default slope: 12 dB/oct (2nd-order). Stereo Direct Form II Transposed.
    class BiquadFilter
    {
    public:
        static constexpr double kMinCutoffHz = 20.0;
        static constexpr double kMaxCutoffHz = 400.0;
        static constexpr double kDefaultCutoffHz = 80.0;
        static constexpr int kDefaultSlopeDbPerOct = 12;

        static int snapSlopeDbPerOct(int slope) noexcept
        {
            if (slope <= 9)  return 6;
            if (slope <= 15) return 12;
            if (slope <= 21) return 18;
            return 24;
        }

        BiquadFilter() = default;

        void prepare(double sampleRate) noexcept
        {
            currentSampleRate = (sampleRate > 100.0) ? sampleRate : 48000.0;
            recalculateCoefficients();
            reset();
        }

        void setCutoffHz(double hz) noexcept
        {
            const double clamped = std::clamp(hz, kMinCutoffHz, kMaxCutoffHz);
            if (std::abs(clamped - cutoffHz) > 1.0e-6)
            {
                cutoffHz = clamped;
                recalculateCoefficients();
            }
        }

        double getCutoffHz() const noexcept { return cutoffHz; }

        void setSlopeDbPerOct(int slope) noexcept
        {
            const int snapped = snapSlopeDbPerOct(slope);
            if (snapped != slopeDbPerOct)
            {
                const int prevStages = numActiveStages;
                slopeDbPerOct = snapped;
                recalculateCoefficients();
                if (prevStages < 2 && numActiveStages >= 2)
                    stages[1].reset();
            }
        }

        int getSlopeDbPerOct() const noexcept { return slopeDbPerOct; }

        void setBypassed(bool bypass) noexcept { bypassed = bypass; }
        bool isBypassed() const noexcept { return bypassed; }

        void reset() noexcept
        {
            for (auto& st : stages)
                st.reset();
        }

        void processBlock(float* left, float* right, int numSamples) noexcept
        {
            if (bypassed || left == nullptr || right == nullptr || numSamples <= 0)
                return;

            for (int stIdx = 0; stIdx < numActiveStages; ++stIdx)
                stages[static_cast<size_t>(stIdx)].processBlock(left, right, numSamples);
        }

    private:
        struct BiquadSection
        {
            double b0{1.0}, b1{0.0}, b2{0.0};
            double a1{0.0}, a2{0.0};
            double z1L{0.0}, z2L{0.0};
            double z1R{0.0}, z2R{0.0};

            void reset() noexcept
            {
                z1L = z2L = z1R = z2R = 0.0;
            }

            void processBlock(float* left, float* right, int numSamples) noexcept
            {
                for (int i = 0; i < numSamples; ++i)
                {
                    {
                        const double x = static_cast<double>(left[i]);
                        const double y = b0 * x + z1L;
                        z1L = b1 * x - a1 * y + z2L;
                        z2L = b2 * x - a2 * y;
                        left[i] = static_cast<float>(y);
                    }
                    {
                        const double x = static_cast<double>(right[i]);
                        const double y = b0 * x + z1R;
                        z1R = b1 * x - a1 * y + z2R;
                        z2R = b2 * x - a2 * y;
                        right[i] = static_cast<float>(y);
                    }
                }
            }
        };

        static void configureFirstOrderHpf(BiquadSection& s, double k) noexcept
        {
            const double inv = 1.0 / (1.0 + k);
            s.b0 = inv;
            s.b1 = -inv;
            s.b2 = 0.0;
            s.a1 = (k - 1.0) * inv;
            s.a2 = 0.0;
        }

        static void configureSecondOrderHpf(BiquadSection& s, double k, double q) noexcept
        {
            const double k2 = k * k;
            const double kOverQ = k / q;
            const double inv = 1.0 / (1.0 + kOverQ + k2);
            s.b0 = inv;
            s.b1 = -2.0 * inv;
            s.b2 = inv;
            s.a1 = 2.0 * (k2 - 1.0) * inv;
            s.a2 = (1.0 - kOverQ + k2) * inv;
        }

        void recalculateCoefficients() noexcept
        {
            constexpr double kPi = 3.14159265358979323846;
            const double safeRate = (currentSampleRate > 100.0) ? currentSampleRate : 48000.0;
            const double safeCutoff = std::clamp(cutoffHz, kMinCutoffHz, std::min(kMaxCutoffHz, safeRate * 0.45));
            const double k = std::tan(kPi * safeCutoff / safeRate);

            switch (slopeDbPerOct)
            {
                case 6:
                    numActiveStages = 1;
                    configureFirstOrderHpf(stages[0], k);
                    break;
                case 18:
                    numActiveStages = 2;
                    configureFirstOrderHpf(stages[0], k);
                    configureSecondOrderHpf(stages[1], k, 1.0);
                    break;
                case 24:
                {
                    numActiveStages = 2;
                    const double q1 = 1.0 / (2.0 * std::cos(kPi / 8.0));
                    const double q2 = 1.0 / (2.0 * std::cos(3.0 * kPi / 8.0));
                    configureSecondOrderHpf(stages[0], k, q1);
                    configureSecondOrderHpf(stages[1], k, q2);
                    break;
                }
                case 12:
                default:
                    numActiveStages = 1;
                    configureSecondOrderHpf(stages[0], k, 0.7071067811865476);
                    break;
            }
        }

        double currentSampleRate{48000.0};
        double cutoffHz{kDefaultCutoffHz};
        int slopeDbPerOct{kDefaultSlopeDbPerOct};
        int numActiveStages{1};
        bool bypassed{true};

        std::array<BiquadSection, 2> stages{};
    };
} // namespace dsd
