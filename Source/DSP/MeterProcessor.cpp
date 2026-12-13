#include "DSP/MeterProcessor.h"

namespace dsd
{
    void MeterProcessor::prepare(double sampleRate) noexcept
    {
        currentSampleRate = (sampleRate > 1000.0) ? sampleRate : 48000.0;
        holdSamplesMax = currentSampleRate * kPeakHoldSec;
        // IEC 60268-18 sample peak decay: 20 dB per 1.7 s (multiplicative in linear amplitude)
        samplePeakDecayCoeff = std::pow(10.0, -kFallDbPerWindow / (20.0 * kFallWindowSec * currentSampleRate));
        // Time-based RMS integrator (300 ms time constant, independent of block size)
        rmsAlpha = 1.0 - std::exp(-1.0 / (currentSampleRate * kRmsTimeConstantSec));
        reset();
    }

    void MeterProcessor::reset() noexcept
    {
        envPeakL = 0.0;
        envPeakR = 0.0;
        rmsSqL = 0.0;
        rmsSqR = 0.0;
        holdSamplesRemainingL = 0.0;
        holdSamplesRemainingR = 0.0;
        peakHoldL = 0.0;
        peakHoldR = 0.0;
        warmupSamplesRemaining = static_cast<int>(currentSampleRate * 0.25); // 250ms startup warmup
    }

    void MeterProcessor::processBlock(const float* left, const float* right, int numSamples, MeterValues& outValues) noexcept
    {
        if (numSamples <= 0)
            return;

        bool blockClipped = false;

        if (left != nullptr && right != nullptr)
        {
            for (int i = 0; i < numSamples; ++i)
            {
                const double absL = std::abs(static_cast<double>(left[i]));
                const double absR = std::abs(static_cast<double>(right[i]));

                if (absL >= envPeakL)
                    envPeakL = absL;
                else
                    envPeakL *= samplePeakDecayCoeff;

                if (absR >= envPeakR)
                    envPeakR = absR;
                else
                    envPeakR *= samplePeakDecayCoeff;

                rmsSqL += rmsAlpha * (absL * absL - rmsSqL);
                rmsSqR += rmsAlpha * (absR * absR - rmsSqR);

                if (absL >= peakHoldL)
                {
                    peakHoldL = absL;
                    holdSamplesRemainingL = holdSamplesMax;
                }
                else if (holdSamplesRemainingL > 0.0)
                {
                    holdSamplesRemainingL -= 1.0;
                }
                else
                {
                    peakHoldL *= samplePeakDecayCoeff;
                }

                if (absR >= peakHoldR)
                {
                    peakHoldR = absR;
                    holdSamplesRemainingR = holdSamplesMax;
                }
                else if (holdSamplesRemainingR > 0.0)
                {
                    holdSamplesRemainingR -= 1.0;
                }
                else
                {
                    peakHoldR *= samplePeakDecayCoeff;
                }

                if (warmupSamplesRemaining > 0)
                    --warmupSamplesRemaining;
                else if (absL >= 1.0 || absR >= 1.0)
                    blockClipped = true;
            }
        }
        else if (left != nullptr)
        {
            for (int i = 0; i < numSamples; ++i)
            {
                const double absL = std::abs(static_cast<double>(left[i]));

                if (absL >= envPeakL)
                    envPeakL = absL;
                else
                    envPeakL *= samplePeakDecayCoeff;
                envPeakR = envPeakL;

                rmsSqL += rmsAlpha * (absL * absL - rmsSqL);
                rmsSqR = rmsSqL;

                if (absL >= peakHoldL)
                {
                    peakHoldL = absL;
                    holdSamplesRemainingL = holdSamplesMax;
                }
                else if (holdSamplesRemainingL > 0.0)
                {
                    holdSamplesRemainingL -= 1.0;
                }
                else
                {
                    peakHoldL *= samplePeakDecayCoeff;
                }
                peakHoldR = peakHoldL;
                holdSamplesRemainingR = holdSamplesRemainingL;

                if (warmupSamplesRemaining > 0)
                    --warmupSamplesRemaining;
                else if (absL >= 1.0)
                    blockClipped = true;
            }
        }
        else
        {
            for (int i = 0; i < numSamples; ++i)
            {
                envPeakL *= samplePeakDecayCoeff;
                envPeakR *= samplePeakDecayCoeff;
                rmsSqL += rmsAlpha * (0.0 - rmsSqL);
                rmsSqR += rmsAlpha * (0.0 - rmsSqR);

                if (holdSamplesRemainingL > 0.0) holdSamplesRemainingL -= 1.0;
                else peakHoldL *= samplePeakDecayCoeff;

                if (holdSamplesRemainingR > 0.0) holdSamplesRemainingR -= 1.0;
                else peakHoldR *= samplePeakDecayCoeff;

                if (warmupSamplesRemaining > 0)
                    --warmupSamplesRemaining;
            }
        }

        if (envPeakL < kSilenceFloor) envPeakL = 0.0;
        if (envPeakR < kSilenceFloor) envPeakR = 0.0;
        if (peakHoldL < kSilenceFloor) peakHoldL = 0.0;
        if (peakHoldR < kSilenceFloor) peakHoldR = 0.0;
        if (rmsSqL < kSilenceFloor * kSilenceFloor) rmsSqL = 0.0;
        if (rmsSqR < kSilenceFloor * kSilenceFloor) rmsSqR = 0.0;

        // Store to atomics for lock-free UI readout
        outValues.peakL.store(static_cast<float>(envPeakL), std::memory_order_relaxed);
        outValues.peakR.store(static_cast<float>(envPeakR), std::memory_order_relaxed);
        outValues.rmsL.store(static_cast<float>(std::sqrt(rmsSqL)), std::memory_order_relaxed);
        outValues.rmsR.store(static_cast<float>(std::sqrt(rmsSqR)), std::memory_order_relaxed);
        outValues.peakHoldL.store(static_cast<float>(peakHoldL), std::memory_order_relaxed);
        outValues.peakHoldR.store(static_cast<float>(peakHoldR), std::memory_order_relaxed);

        if (blockClipped)
        {
            outValues.clipped.store(true, std::memory_order_relaxed);
        }
    }
} // namespace dsd
