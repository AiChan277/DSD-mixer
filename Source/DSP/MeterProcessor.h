#pragma once

#include "Audio/AudioTypes.h"
#include "DSP/TruePeakDetector.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>

namespace dsd
{
    // Broadcast meter ballistics modes (SPEC_BROADCAST_FEATURES section 4.3).
    enum class MeterMode : uint8_t
    {
        SamplePeak = 0, // IEC 60268-18: instant attack, 20 dB / 1.7 s fall, 2 s peak hold (default)
        TruePeak   = 1, // BS.1770-5 annex: 4x oversampled true peak, 20 dB / 1.7 s fall, 2 s hold
        PpmEbu     = 2, // IEC 60268-10 / EBU Tech 3205 Type IIa: 10 ms integration, 24 dB / 2.8 s fall
        PpmNordic  = 3, // IEC 60268-10 Type I: 5 ms integration, 20 dB / 1.7 s fall
        PpmBbc     = 4, // IEC 60268-10 Type IIa / BBC scale 1..7: 10 ms integration, 24 dB / 2.8 s fall
        Vu         = 5, // IEC 60268-17: 300 ms symmetric rise and fall, 0 VU = -18 dBFS (adjustable)
        KMeter12   = 6, // K-12: 600 ms AES17 RMS with sample-peak overlay
        KMeter14   = 7, // K-14: 600 ms AES17 RMS with sample-peak overlay
        KMeter20   = 8  // K-20: 600 ms AES17 RMS with sample-peak overlay
    };

    inline constexpr int kMinMeterModeInt = 0;
    inline constexpr int kMaxMeterModeInt = static_cast<int>(MeterMode::KMeter20);

    inline const char* toString(MeterMode mode) noexcept
    {
        switch (mode)
        {
            case MeterMode::SamplePeak: return "sample_peak";
            case MeterMode::TruePeak:   return "true_peak";
            case MeterMode::PpmEbu:     return "ppm_ebu";
            case MeterMode::PpmNordic:  return "ppm_nordic";
            case MeterMode::PpmBbc:     return "ppm_bbc";
            case MeterMode::Vu:         return "vu";
            case MeterMode::KMeter12:   return "k_12";
            case MeterMode::KMeter14:   return "k_14";
            case MeterMode::KMeter20:   return "k_20";
            default:                    return "sample_peak";
        }
    }

    inline bool isPpmMode(MeterMode mode) noexcept
    {
        return mode == MeterMode::PpmEbu
            || mode == MeterMode::PpmNordic
            || mode == MeterMode::PpmBbc;
    }

    inline bool isKMeterMode(MeterMode mode) noexcept
    {
        return mode == MeterMode::KMeter12
            || mode == MeterMode::KMeter14
            || mode == MeterMode::KMeter20;
    }

    inline float kMeterReferenceOffsetDb(MeterMode mode) noexcept
    {
        switch (mode)
        {
            case MeterMode::KMeter12: return 12.0f;
            case MeterMode::KMeter14: return 14.0f;
            case MeterMode::KMeter20: return 20.0f;
            default:                  return 0.0f;
        }
    }

    // BBC PPM scale 1..7 (IEC 60268-10 Type IIa: 4 dB/mark, PPM 4 = -18 dBFS, PPM 6 = -10 dBFS, PPM 7 = -6 dBFS).
    inline float dbfsToBbcPpmScale(float dbfs) noexcept
    {
        return std::clamp((dbfs + 34.0f) * 0.25f, 0.0f, 7.0f);
    }

    // VU readout relative to 0 VU reference (default -18 dBFS).
    inline float dbfsToVu(float dbfs, float vuRefDbfs = -18.0f) noexcept
    {
        return dbfs - vuRefDbfs;
    }

    std::optional<MeterMode> parseMeterMode(const std::string& raw);

    // Real-time-safe multi-standard broadcast meter processor (no heap allocation or locks in processBlock).
    class MeterProcessor
    {
    public:
        MeterProcessor() = default;

        void prepare(double sampleRate) noexcept;
        void reset() noexcept;

        // Sets both effective mode directly (useful for standalone unit tests & single-meter mode changes).
        void setMode(MeterMode newMode) noexcept
        {
            overrideModeInt.store(static_cast<int>(newMode), std::memory_order_relaxed);
        }
        void clearModeOverride() noexcept
        {
            overrideModeInt.store(-1, std::memory_order_relaxed);
        }
        void setGlobalMode(MeterMode newGlobalMode) noexcept
        {
            globalModeInt.store(static_cast<int>(newGlobalMode), std::memory_order_relaxed);
        }
        MeterMode getGlobalMode() const noexcept
        {
            return static_cast<MeterMode>(std::clamp(globalModeInt.load(std::memory_order_relaxed),
                                                     kMinMeterModeInt, kMaxMeterModeInt));
        }
        void setModeOverride(int modeOrInherit) noexcept
        {
            const int v = (modeOrInherit < 0)
                        ? -1
                        : std::clamp(modeOrInherit, kMinMeterModeInt, kMaxMeterModeInt);
            overrideModeInt.store(v, std::memory_order_relaxed);
        }
        int getModeOverride() const noexcept { return overrideModeInt.load(std::memory_order_relaxed); }
        MeterMode getEffectiveMode() const noexcept
        {
            const int ov = overrideModeInt.load(std::memory_order_relaxed);
            const int raw = (ov >= 0) ? ov : globalModeInt.load(std::memory_order_relaxed);
            return static_cast<MeterMode>(std::clamp(raw, kMinMeterModeInt, kMaxMeterModeInt));
        }

        void setVuReferenceDb(float refDbfs) noexcept
        {
            vuRefDbfs.store(std::clamp(refDbfs, -24.0f, -12.0f), std::memory_order_relaxed);
        }
        float getVuReferenceDb() const noexcept { return vuRefDbfs.load(std::memory_order_relaxed); }

        void processBlock(const float* left, const float* right, int numSamples, MeterValues& outValues) noexcept;

    private:
        template <MeterMode ActiveMode>
        void processSamplePair(double sL, double sR, bool hasInput, bool& blockClipped) noexcept;

        template <MeterMode ActiveMode>
        void processBlockTyped(const float* left, const float* right, int numSamples, MeterValues& outValues) noexcept;

        double currentSampleRate{48000.0};

        // Time-based constants precomputed in prepare() (ARCH RT-4, BCAST 4.3, B8).
        static constexpr double kPeakHoldSec        = 2.0;
        static constexpr double kRmsTimeConstantSec = 0.300;
        static constexpr double kSilenceFloor       = 1.0e-12;

        double decay20in1_7{0.999971784};        // 20 dB / 1.7 s (SamplePeak, TruePeak, PpmNordic, K overlay)
        double decay24in2_8{0.999979424};        // 24 dB / 2.8 s (PpmEbu, PpmBbc)
        double rectHoldSamplesMax{28.8};         // 0.6 ms half-cycle peak hold for PPM rectifier
        double rectHoldDecay{0.9592};            // 0.5 ms tail decay after burst ends
        double ppmEbuAttackAlpha{0.00461};       // 10 ms integration (-1 dB burst response)
        double ppmNordicAttackAlpha{0.00920};    // 5 ms integration (-1 dB burst response)
        double vuAlpha{0.000069442};             // 300 ms symmetric VU rise & fall
        double rmsAlpha{0.000069442};            // 300 ms RMS (IEC default)
        double rms600Alpha{0.000034722};         // 600 ms RMS (K-meter body)
        double holdSamplesMax{96000.0};          // 2.0 s @ 48 kHz

        std::atomic<int> globalModeInt{0};
        std::atomic<int> overrideModeInt{-1};    // -1 = inherit global mode
        std::atomic<float> vuRefDbfs{-18.0f};

        TruePeakDetector tpL;
        TruePeakDetector tpR;

        double envPeakL{0.0};
        double envPeakR{0.0};
        double rmsSqL{0.0};
        double rmsSqR{0.0};
        double rms600SqL{0.0};
        double rms600SqR{0.0};
        double rectL{0.0};
        double rectR{0.0};
        double rectHoldRemainingL{0.0};
        double rectHoldRemainingR{0.0};
        double ppmEnvL{0.0};
        double ppmEnvR{0.0};
        double vuEnvL{0.0};
        double vuEnvR{0.0};

        double holdSamplesRemainingL{0.0};
        double holdSamplesRemainingR{0.0};
        double peakHoldL{0.0};
        double peakHoldR{0.0};

        int warmupSamplesRemaining{0}; // Startup transient suppression (250 ms)
    };
} // namespace dsd
