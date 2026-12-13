#include "DSP/MeterProcessor.h"
#include <cctype>

namespace dsd
{
    std::optional<MeterMode> parseMeterMode(const std::string& raw)
    {
        std::string s;
        s.reserve(raw.size());
        for (const unsigned char uc : raw)
        {
            if (!std::isspace(uc))
                s.push_back(static_cast<char>(std::tolower(uc)));
        }

        if (s == "sample_peak" || s == "samplepeak" || s == "pk" || s == "peak")
            return MeterMode::SamplePeak;
        if (s == "true_peak" || s == "truepeak" || s == "tp" || s == "bs1770")
            return MeterMode::TruePeak;
        if (s == "ppm_ebu" || s == "ppm" || s == "ebu" || s == "type2a" || s == "iia")
            return MeterMode::PpmEbu;
        if (s == "ppm_nordic" || s == "nordic" || s == "nrd" || s == "type1")
            return MeterMode::PpmNordic;
        if (s == "ppm_bbc" || s == "bbc")
            return MeterMode::PpmBbc;
        if (s == "vu")
            return MeterMode::Vu;
        if (s == "k_12" || s == "k-12" || s == "k12")
            return MeterMode::KMeter12;
        if (s == "k_14" || s == "k-14" || s == "k14" || s == "k" || s == "kmeter" || s == "k_meter")
            return MeterMode::KMeter14;
        if (s == "k_20" || s == "k-20" || s == "k20")
            return MeterMode::KMeter20;
        return std::nullopt;
    }

    void MeterProcessor::prepare(double sampleRate) noexcept
    {
        currentSampleRate = (sampleRate > 1000.0) ? sampleRate : 48000.0;
        holdSamplesMax = currentSampleRate * kPeakHoldSec;

        decay20in1_7 = std::pow(10.0, -20.0 / (20.0 * 1.7 * currentSampleRate));
        decay24in2_8 = std::pow(10.0, -24.0 / (20.0 * 2.8 * currentSampleRate));
        rectHoldSamplesMax = currentSampleRate * 0.0006;
        rectHoldDecay = std::exp(-1.0 / (currentSampleRate * 0.0005));

        // IEC 60268-10 quasi-peak integration constants (-1.0 dB at 10 ms EBU / 5 ms Nordic).
        ppmEbuAttackAlpha = 1.0 - std::exp(-1.0 / (currentSampleRate * 0.004507));
        ppmNordicAttackAlpha = 1.0 - std::exp(-1.0 / (currentSampleRate * 0.002253));

        // IEC 60268-17 300 ms symmetric VU ballistics, 300 ms IEC RMS, and 600 ms K-system RMS.
        vuAlpha = 1.0 - std::exp(-1.0 / (currentSampleRate * 0.300));
        rmsAlpha = 1.0 - std::exp(-1.0 / (currentSampleRate * kRmsTimeConstantSec));
        rms600Alpha = 1.0 - std::exp(-1.0 / (currentSampleRate * 0.600));

        tpL.reset();
        tpR.reset();
        reset();
    }

    void MeterProcessor::reset() noexcept
    {
        envPeakL = 0.0;
        envPeakR = 0.0;
        rmsSqL = 0.0;
        rmsSqR = 0.0;
        rms600SqL = 0.0;
        rms600SqR = 0.0;
        rectL = 0.0;
        rectR = 0.0;
        rectHoldRemainingL = 0.0;
        rectHoldRemainingR = 0.0;
        ppmEnvL = 0.0;
        ppmEnvR = 0.0;
        vuEnvL = 0.0;
        vuEnvR = 0.0;
        holdSamplesRemainingL = 0.0;
        holdSamplesRemainingR = 0.0;
        peakHoldL = 0.0;
        peakHoldR = 0.0;
        tpL.reset();
        tpR.reset();
        warmupSamplesRemaining = static_cast<int>(currentSampleRate * 0.25);
    }

    template <MeterMode ActiveMode>
    inline void MeterProcessor::processSamplePair(double sL, double sR, bool hasInput, bool& blockClipped) noexcept
    {
        constexpr double kHalfPi = 1.57079632679489661923;
        const double absL = hasInput ? std::abs(sL) : 0.0;
        const double absR = hasInput ? std::abs(sR) : 0.0;

        auto updatePeakHold = [&](double detL, double detR, double holdDecay) noexcept
        {
            if (detL >= peakHoldL)
            {
                peakHoldL = detL;
                holdSamplesRemainingL = holdSamplesMax;
            }
            else if (holdSamplesRemainingL > 0.0)
            {
                holdSamplesRemainingL -= 1.0;
            }
            else
            {
                peakHoldL *= holdDecay;
            }

            if (detR >= peakHoldR)
            {
                peakHoldR = detR;
                holdSamplesRemainingR = holdSamplesMax;
            }
            else if (holdSamplesRemainingR > 0.0)
            {
                holdSamplesRemainingR -= 1.0;
            }
            else
            {
                peakHoldR *= holdDecay;
            }
        };

        auto updatePpmRect = [&](double& rect, double& holdRem, double absIn) noexcept
        {
            if (absIn >= rect)
            {
                rect = absIn;
                holdRem = rectHoldSamplesMax;
            }
            else if (holdRem > 0.0)
            {
                holdRem -= 1.0;
            }
            else
            {
                rect *= rectHoldDecay;
            }
        };

        if constexpr (ActiveMode == MeterMode::SamplePeak)
        {
            envPeakL = (absL >= envPeakL) ? absL : envPeakL * decay20in1_7;
            envPeakR = (absR >= envPeakR) ? absR : envPeakR * decay20in1_7;
            rmsSqL += rmsAlpha * (absL * absL - rmsSqL);
            rmsSqR += rmsAlpha * (absR * absR - rmsSqR);
            updatePeakHold(absL, absR, decay20in1_7);
        }
        else if constexpr (ActiveMode == MeterMode::TruePeak)
        {
            const double tpValL = static_cast<double>(tpL.push(hasInput ? static_cast<float>(sL) : 0.0f));
            const double tpValR = static_cast<double>(tpR.push(hasInput ? static_cast<float>(sR) : 0.0f));
            envPeakL = (tpValL >= envPeakL) ? tpValL : envPeakL * decay20in1_7;
            envPeakR = (tpValR >= envPeakR) ? tpValR : envPeakR * decay20in1_7;
            rmsSqL += rmsAlpha * (absL * absL - rmsSqL);
            rmsSqR += rmsAlpha * (absR * absR - rmsSqR);
            updatePeakHold(tpValL, tpValR, decay20in1_7);
        }
        else if constexpr (ActiveMode == MeterMode::PpmEbu || ActiveMode == MeterMode::PpmBbc)
        {
            updatePpmRect(rectL, rectHoldRemainingL, absL);
            updatePpmRect(rectR, rectHoldRemainingR, absR);
            if (rectL > ppmEnvL)
                ppmEnvL += ppmEbuAttackAlpha * (rectL - ppmEnvL);
            else
                ppmEnvL *= decay24in2_8;

            if (rectR > ppmEnvR)
                ppmEnvR += ppmEbuAttackAlpha * (rectR - ppmEnvR);
            else
                ppmEnvR *= decay24in2_8;

            rmsSqL += rmsAlpha * (absL * absL - rmsSqL);
            rmsSqR += rmsAlpha * (absR * absR - rmsSqR);
            updatePeakHold(ppmEnvL, ppmEnvR, decay24in2_8);
        }
        else if constexpr (ActiveMode == MeterMode::PpmNordic)
        {
            updatePpmRect(rectL, rectHoldRemainingL, absL);
            updatePpmRect(rectR, rectHoldRemainingR, absR);
            if (rectL > ppmEnvL)
                ppmEnvL += ppmNordicAttackAlpha * (rectL - ppmEnvL);
            else
                ppmEnvL *= decay20in1_7;

            if (rectR > ppmEnvR)
                ppmEnvR += ppmNordicAttackAlpha * (rectR - ppmEnvR);
            else
                ppmEnvR *= decay20in1_7;

            rmsSqL += rmsAlpha * (absL * absL - rmsSqL);
            rmsSqR += rmsAlpha * (absR * absR - rmsSqR);
            updatePeakHold(ppmEnvL, ppmEnvR, decay20in1_7);
        }
        else if constexpr (ActiveMode == MeterMode::Vu)
        {
            // Symmetric first-order 300 ms rise & fall on full-wave rectified sine-normalized amplitude.
            vuEnvL += vuAlpha * (absL * kHalfPi - vuEnvL);
            vuEnvR += vuAlpha * (absR * kHalfPi - vuEnvR);
            peakHoldL = vuEnvL;
            peakHoldR = vuEnvR;
        }
        else // KMeter12 / KMeter14 / KMeter20: 600 ms AES17 RMS (+3 dB sine norm) + sample-peak overlay
        {
            rms600SqL += rms600Alpha * (2.0 * absL * absL - rms600SqL);
            rms600SqR += rms600Alpha * (2.0 * absR * absR - rms600SqR);
            envPeakL = (absL >= envPeakL) ? absL : envPeakL * decay20in1_7;
            envPeakR = (absR >= envPeakR) ? absR : envPeakR * decay20in1_7;
            updatePeakHold(absL, absR, decay20in1_7);
        }

        if (warmupSamplesRemaining > 0)
            --warmupSamplesRemaining;
        else if (hasInput && (absL >= 1.0 || absR >= 1.0))
            blockClipped = true;
    }

    template <MeterMode ActiveMode>
    void MeterProcessor::processBlockTyped(const float* left, const float* right, int numSamples, MeterValues& outValues) noexcept
    {
        bool blockClipped = false;

        if (left != nullptr && right != nullptr)
        {
            for (int i = 0; i < numSamples; ++i)
                processSamplePair<ActiveMode>(static_cast<double>(left[i]), static_cast<double>(right[i]), true, blockClipped);
        }
        else if (left != nullptr)
        {
            for (int i = 0; i < numSamples; ++i)
            {
                const double s = static_cast<double>(left[i]);
                processSamplePair<ActiveMode>(s, s, true, blockClipped);
            }
        }
        else
        {
            for (int i = 0; i < numSamples; ++i)
                processSamplePair<ActiveMode>(0.0, 0.0, false, blockClipped);
        }

        auto clampFloor = [](double& v) noexcept
        {
            if (v < kSilenceFloor)
                v = 0.0;
        };
        clampFloor(envPeakL);
        clampFloor(envPeakR);
        clampFloor(ppmEnvL);
        clampFloor(ppmEnvR);
        clampFloor(vuEnvL);
        clampFloor(vuEnvR);
        clampFloor(rectL);
        clampFloor(rectR);
        clampFloor(peakHoldL);
        clampFloor(peakHoldR);
        if (rmsSqL < kSilenceFloor * kSilenceFloor) rmsSqL = 0.0;
        if (rmsSqR < kSilenceFloor * kSilenceFloor) rmsSqR = 0.0;
        if (rms600SqL < kSilenceFloor * kSilenceFloor) rms600SqL = 0.0;
        if (rms600SqR < kSilenceFloor * kSilenceFloor) rms600SqR = 0.0;

        double pubPeakL = envPeakL;
        double pubPeakR = envPeakR;
        double pubRmsL  = std::sqrt(rmsSqL);
        double pubRmsR  = std::sqrt(rmsSqR);

        if constexpr (ActiveMode == MeterMode::PpmEbu || ActiveMode == MeterMode::PpmBbc || ActiveMode == MeterMode::PpmNordic)
        {
            pubPeakL = ppmEnvL;
            pubPeakR = ppmEnvR;
        }
        else if constexpr (ActiveMode == MeterMode::Vu)
        {
            pubPeakL = vuEnvL;
            pubPeakR = vuEnvR;
            pubRmsL  = vuEnvL;
            pubRmsR  = vuEnvR;
        }
        else if constexpr (ActiveMode == MeterMode::KMeter12 || ActiveMode == MeterMode::KMeter14 || ActiveMode == MeterMode::KMeter20)
        {
            pubRmsL = std::sqrt(rms600SqL);
            pubRmsR = std::sqrt(rms600SqR);
        }

        outValues.peakL.store(static_cast<float>(pubPeakL), std::memory_order_relaxed);
        outValues.peakR.store(static_cast<float>(pubPeakR), std::memory_order_relaxed);
        outValues.rmsL.store(static_cast<float>(pubRmsL), std::memory_order_relaxed);
        outValues.rmsR.store(static_cast<float>(pubRmsR), std::memory_order_relaxed);
        outValues.peakHoldL.store(static_cast<float>(peakHoldL), std::memory_order_relaxed);
        outValues.peakHoldR.store(static_cast<float>(peakHoldR), std::memory_order_relaxed);

        if (blockClipped)
            outValues.clipped.store(true, std::memory_order_relaxed);
    }

    void MeterProcessor::processBlock(const float* left, const float* right, int numSamples, MeterValues& outValues) noexcept
    {
        if (numSamples <= 0)
            return;

        switch (getEffectiveMode())
        {
            case MeterMode::TruePeak:   processBlockTyped<MeterMode::TruePeak>(left, right, numSamples, outValues); break;
            case MeterMode::PpmEbu:     processBlockTyped<MeterMode::PpmEbu>(left, right, numSamples, outValues); break;
            case MeterMode::PpmNordic:  processBlockTyped<MeterMode::PpmNordic>(left, right, numSamples, outValues); break;
            case MeterMode::PpmBbc:     processBlockTyped<MeterMode::PpmBbc>(left, right, numSamples, outValues); break;
            case MeterMode::Vu:         processBlockTyped<MeterMode::Vu>(left, right, numSamples, outValues); break;
            case MeterMode::KMeter12:   processBlockTyped<MeterMode::KMeter12>(left, right, numSamples, outValues); break;
            case MeterMode::KMeter14:   processBlockTyped<MeterMode::KMeter14>(left, right, numSamples, outValues); break;
            case MeterMode::KMeter20:   processBlockTyped<MeterMode::KMeter20>(left, right, numSamples, outValues); break;
            case MeterMode::SamplePeak:
            default:                    processBlockTyped<MeterMode::SamplePeak>(left, right, numSamples, outValues); break;
        }
    }
} // namespace dsd
