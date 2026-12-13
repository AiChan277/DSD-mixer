#pragma once

#include "DSP/TruePeakDetector.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace dsd
{
    // EBU Mode gate / measurement states (SPEC_BROADCAST 3.3, EBU Tech 3341, fixes COMPATIBILITY H7).
    enum class LoudnessGateState : uint8_t
    {
        Running  = 0,
        Paused   = 1,
        GatedOut = 2
    };

    inline const char* toString(LoudnessGateState s) noexcept
    {
        switch (s)
        {
            case LoudnessGateState::Running:  return "running";
            case LoudnessGateState::Paused:   return "paused";
            case LoudnessGateState::GatedOut: return "gated_out";
            default:                          return "running";
        }
    }

    // EBU Tech 3341 bargraph scale ranges (+9: [-18, +9] LU; +18: [-36, +18] LU).
    enum class EbuScale : uint8_t
    {
        Plus9  = 0,
        Plus18 = 1
    };

    inline const char* toString(EbuScale scale) noexcept
    {
        return scale == EbuScale::Plus18 ? "plus18" : "plus9";
    }

    // ITU-R BS.1770-5 / EBU R128 loudness & EBU Tech 3341/3342 LRA meter for a stereo bus.
    //   * K-weighting (pre-filter shelf + RLB high-pass), any sample rate
    //   * Momentary (400 ms), Short-term (3 s), Integrated (gated: -70 LUFS abs, -10 LU rel)
    //   * Loudness Range LRA (EBU Tech 3342: 3 s sliding blocks, -70 LUFS abs, -20 LU rel, P95 - P10)
    //   * EBU Mode start / pause / reset and 10 s silent gate-out indicator (H7)
    //   * Maximum 4x oversampled true peak and 10-minute 1 Hz short-term history ring buffer
    // process() runs on the audio thread (zero allocation, zero locks).
    class LoudnessMeter
    {
    public:
        static constexpr size_t kHistorySeconds = 600; // 10 minutes at 1 Hz (BCAST 3.5)

        void prepare(double sampleRate) noexcept
        {
            sr = sampleRate > 1000.0 ? sampleRate : 48000.0;
            designFilters();
            segmentLength = std::max(1, static_cast<int>(std::lround(sr * 0.1))); // 100 ms segment
            resetAll();
        }

        void resetAll() noexcept
        {
            for (auto& s : state)
                s = {};
            segmentAccum = 0.0;
            segmentCount = 0;
            segments.fill(0.0);
            segmentsWritten = 0;
            segmentsBelowGate = 0;
            subSecondSegmentCounter = 0;

            for (auto& h : histogram)
                h.store(0, std::memory_order_relaxed);
            for (auto& h : lraHistogram)
                h.store(0, std::memory_order_relaxed);
            for (auto& pt : history1Hz)
                pt.store(-200.0f, std::memory_order_relaxed);
            historyWriteCount.store(0, std::memory_order_relaxed);

            momentary.store(-200.0f, std::memory_order_relaxed);
            shortTerm.store(-200.0f, std::memory_order_relaxed);
            truePeakMax.store(0.0f, std::memory_order_relaxed);
            blockTruePeak.store(0.0f, std::memory_order_relaxed);
            tpL.reset();
            tpR.reset();
            gateState.store(paused.load(std::memory_order_relaxed)
                                ? LoudnessGateState::Paused
                                : LoudnessGateState::Running,
                            std::memory_order_relaxed);
            resetRequested.store(false, std::memory_order_relaxed);
        }

        // Any thread: clears integrated, LRA, history and max true peak at the next block (or immediately when offline).
        void requestReset() noexcept { resetRequested.store(true, std::memory_order_relaxed); }

        void startMeasurement() noexcept
        {
            paused.store(false, std::memory_order_relaxed);
            gateState.store(segmentsBelowGate >= 100 ? LoudnessGateState::GatedOut : LoudnessGateState::Running,
                            std::memory_order_relaxed);
        }

        void pauseMeasurement() noexcept
        {
            paused.store(true, std::memory_order_relaxed);
            gateState.store(LoudnessGateState::Paused, std::memory_order_relaxed);
        }

        void setPaused(bool shouldPause) noexcept
        {
            if (shouldPause)
                pauseMeasurement();
            else
                startMeasurement();
        }

        bool isPaused() const noexcept { return paused.load(std::memory_order_relaxed); }

        void setEbuScale(EbuScale s) noexcept { ebuScale.store(s, std::memory_order_relaxed); }
        EbuScale getEbuScale() const noexcept { return ebuScale.load(std::memory_order_relaxed); }

        void setRelativeMode(bool rel) noexcept { relativeMode.store(rel, std::memory_order_relaxed); }
        bool isRelativeMode() const noexcept { return relativeMode.load(std::memory_order_relaxed); }

        LoudnessGateState getGateState() const noexcept
        {
            return gateState.load(std::memory_order_relaxed);
        }

        void process(const float* l, const float* r, int n) noexcept
        {
            if (resetRequested.load(std::memory_order_relaxed))
                resetAll();

            if (paused.load(std::memory_order_relaxed))
            {
                gateState.store(LoudnessGateState::Paused, std::memory_order_relaxed);
                return;
            }

            if (l == nullptr || r == nullptr || n <= 0)
                return;

            float tpMax = truePeakMax.load(std::memory_order_relaxed);
            float blkTp = 0.0f;
            for (int i = 0; i < n; ++i)
            {
                const float sampleTp = std::max(tpL.push(l[i]), tpR.push(r[i]));
                blkTp = std::max(blkTp, sampleTp);
                tpMax = std::max(tpMax, sampleTp);

                const double kl = kWeight(0, l[i]);
                const double kr = kWeight(1, r[i]);
                segmentAccum += kl * kl + kr * kr;

                if (++segmentCount >= segmentLength)
                    finishSegment();
            }
            blockTruePeak.store(blkTp, std::memory_order_relaxed);
            truePeakMax.store(tpMax, std::memory_order_relaxed);
        }

        float getMomentaryLufs() const noexcept { return momentary.load(std::memory_order_relaxed); }
        float getShortTermLufs() const noexcept { return shortTerm.load(std::memory_order_relaxed); }

        float getTruePeakMaxDb() const noexcept
        {
            const float tp = truePeakMax.load(std::memory_order_relaxed);
            return tp > 1.0e-9f ? 20.0f * std::log10(tp) : -200.0f;
        }
        float getBlockTruePeakDb() const noexcept
        {
            const float tp = blockTruePeak.load(std::memory_order_relaxed);
            return tp > 1.0e-9f ? 20.0f * std::log10(tp) : -200.0f;
        }

        // ITU-R BS.1770-5 gated integrated loudness (LUFS): -70 LUFS absolute, -10 LU relative.
        float getIntegratedLufs() const noexcept
        {
            double energy = 0.0;
            uint64_t count = 0;
            for (int b = 0; b < kBins; ++b)
            {
                const uint64_t c = histogram[static_cast<size_t>(b)].load(std::memory_order_relaxed);
                if (c == 0)
                    continue;
                energy += static_cast<double>(c) * binEnergy(b);
                count += c;
            }
            if (count == 0)
                return -200.0f;

            const double relGate = energyToLufs(energy / static_cast<double>(count)) - 10.0;

            energy = 0.0;
            count = 0;
            for (int b = 0; b < kBins; ++b)
            {
                if (binLufs(b) < relGate)
                    continue;
                const uint64_t c = histogram[static_cast<size_t>(b)].load(std::memory_order_relaxed);
                if (c == 0)
                    continue;
                energy += static_cast<double>(c) * binEnergy(b);
                count += c;
            }
            return count == 0 ? -200.0f : static_cast<float>(energyToLufs(energy / static_cast<double>(count)));
        }

        // EBU Tech 3342 (2023) Loudness Range (LRA) in LU:
        // 3 s sliding short-term blocks, -70 LUFS abs gate, -20 LU rel gate, P95 - P10.
        float getLoudnessRangeLu() const noexcept
        {
            double energy = 0.0;
            uint64_t count = 0;
            for (int b = 0; b < kBins; ++b)
            {
                const uint64_t c = lraHistogram[static_cast<size_t>(b)].load(std::memory_order_relaxed);
                if (c == 0)
                    continue;
                energy += static_cast<double>(c) * binEnergy(b);
                count += c;
            }
            if (count == 0)
                return 0.0f;

            const double relGate = energyToLufs(energy / static_cast<double>(count)) - 20.0;

            uint64_t totalGated = 0;
            for (int b = 0; b < kBins; ++b)
            {
                if (binLufs(b) < relGate)
                    continue;
                totalGated += lraHistogram[static_cast<size_t>(b)].load(std::memory_order_relaxed);
            }
            if (totalGated < 2)
                return 0.0f;

            auto percentile = [&](double p) noexcept -> double
            {
                const double targetRank = p * static_cast<double>(totalGated);
                uint64_t cum = 0;
                for (int b = 0; b < kBins; ++b)
                {
                    if (binLufs(b) < relGate)
                        continue;
                    const uint64_t c = lraHistogram[static_cast<size_t>(b)].load(std::memory_order_relaxed);
                    if (c == 0)
                        continue;
                    if (static_cast<double>(cum + c) >= targetRank)
                    {
                        const double low = kBinMin + static_cast<double>(b) * kBinWidth;
                        const double frac = (targetRank - static_cast<double>(cum)) / static_cast<double>(c);
                        return low + std::clamp(frac, 0.0, 1.0) * kBinWidth;
                    }
                    cum += c;
                }
                return kBinMin + static_cast<double>(kBins) * kBinWidth;
            };

            const double lowP10  = percentile(0.10);
            const double highP95 = percentile(0.95);
            return static_cast<float>(std::max(0.0, highP95 - lowP10));
        }

        // UI / telemetry thread helper: copies up to maxCount newest 1 Hz Short-Term values (chronological order).
        size_t copyRecentShortTermHistory(float* dst, size_t maxCount) const noexcept
        {
            if (dst == nullptr || maxCount == 0)
                return 0;
            const uint32_t total = historyWriteCount.load(std::memory_order_acquire);
            const size_t avail = std::min<size_t>({ static_cast<size_t>(total), kHistorySeconds, maxCount });
            const uint32_t start = total - static_cast<uint32_t>(avail);
            for (size_t i = 0; i < avail; ++i)
            {
                const size_t slot = static_cast<size_t>((start + static_cast<uint32_t>(i)) % kHistorySeconds);
                dst[i] = history1Hz[slot].load(std::memory_order_relaxed);
            }
            return avail;
        }

        static float toRelativeLu(float lufs, float targetLufs) noexcept
        {
            return lufs <= -190.0f ? -200.0f : (lufs - targetLufs);
        }

        static void getEbuScaleBounds(EbuScale scale, float& minLu, float& maxLu) noexcept
        {
            if (scale == EbuScale::Plus18)
            {
                minLu = -36.0f;
                maxLu = 18.0f;
            }
            else
            {
                minLu = -18.0f;
                maxLu = 9.0f;
            }
        }

        // Formats a single CSV line matching SPEC_BROADCAST 3.5 (`timestamp,bus,M,S,I,LRA,TPmax`).
        static std::string formatCsvRow(const std::string& timestamp,
                                        const std::string& busName,
                                        float mLufs,
                                        float sLufs,
                                        float iLufs,
                                        float lraLu,
                                        float tpMaxDb)
        {
            char buf[256]{};
            std::snprintf(buf, sizeof(buf),
                          "%s,%s,%.2f,%.2f,%.2f,%.2f,%.2f",
                          timestamp.c_str(), busName.c_str(),
                          mLufs, sLufs, iLufs, lraLu, tpMaxDb);
            return std::string(buf);
        }

        static double energyToLufs(double meanSquare) noexcept
        {
            return meanSquare > 1.0e-20 ? -0.691 + 10.0 * std::log10(meanSquare) : -200.0;
        }

    private:
        struct Biquad { double b0, b1, b2, a1, a2; };
        struct State { double z1[2]{}, z2[2]{}; };

        // 0.05 LU bins from -70.0 LUFS (absolute gate) to +5.0 LUFS (1500 atomic bins).
        static constexpr int kBins = 1500;
        static constexpr double kBinMin = -70.0, kBinWidth = 0.05;
        static double binLufs(int b) noexcept { return kBinMin + (static_cast<double>(b) + 0.5) * kBinWidth; }
        static double binEnergy(int b) noexcept { return std::pow(10.0, (binLufs(b) + 0.691) / 10.0); }

        void designFilters() noexcept
        {
            const double pi = 3.14159265358979323846;
            {   // Stage 1: ITU-R BS.1770-5 high-shelf pre-filter
                const double f0 = 1681.974450955533, G = 3.999843853973347, Q = 0.7071752369554196;
                const double K = std::tan(pi * f0 / sr);
                const double Vh = std::pow(10.0, G / 20.0);
                const double Vb = std::pow(Vh, 0.4996667741545416);
                const double a0 = 1.0 + K / Q + K * K;
                stage[0] = { (Vh + Vb * K / Q + K * K) / a0, 2.0 * (K * K - Vh) / a0,
                             (Vh - Vb * K / Q + K * K) / a0, 2.0 * (K * K - 1.0) / a0,
                             (1.0 - K / Q + K * K) / a0 };
            }
            {   // Stage 2: ITU-R BS.1770-5 RLB high-pass weighting filter
                const double f0 = 38.13547087602444, Q = 0.5003270373238773;
                const double K = std::tan(pi * f0 / sr);
                const double a0 = 1.0 + K / Q + K * K;
                stage[1] = { 1.0 / a0, -2.0 / a0, 1.0 / a0,
                             2.0 * (K * K - 1.0) / a0, (1.0 - K / Q + K * K) / a0 };
            }
        }

        inline double kWeight(int ch, float x) noexcept
        {
            double v = x;
            for (int s = 0; s < 2; ++s)
            {
                const auto& c = stage[s];
                auto& st = state[static_cast<size_t>(ch)];
                const double out = c.b0 * v + st.z1[s];
                st.z1[s] = c.b1 * v - c.a1 * out + st.z2[s];
                st.z2[s] = c.b2 * v - c.a2 * out;
                v = out;
            }
            return v;
        }

        void finishSegment() noexcept
        {
            const double ms = segmentAccum / static_cast<double>(segmentCount);
            segments[static_cast<size_t>(segmentsWritten % kSegments)] = ms;
            ++segmentsWritten;
            segmentAccum = 0.0;
            segmentCount = 0;

            auto sumOfLast = [this](int count) noexcept {
                const int avail = static_cast<int>(std::min<uint64_t>(segmentsWritten, static_cast<uint64_t>(count)));
                double sum = 0.0;
                for (int k = 0; k < avail; ++k)
                    sum += segments[static_cast<size_t>((segmentsWritten - 1 - static_cast<uint64_t>(k)) % kSegments)];
                return sum;
            };

            const double m = energyToLufs(sumOfLast(4) / 4.0);
            const double s = energyToLufs(sumOfLast(30) / 30.0);
            momentary.store(static_cast<float>(m), std::memory_order_relaxed);
            shortTerm.store(static_cast<float>(s), std::memory_order_relaxed);

            // Every 100 ms: new 400 ms gating block (75 % overlap) for BS.1770-5 integrated loudness.
            if (segmentsWritten >= 4 && m >= kBinMin)
            {
                const int bin = std::clamp(static_cast<int>((m - kBinMin) / kBinWidth), 0, kBins - 1);
                histogram[static_cast<size_t>(bin)].fetch_add(1, std::memory_order_relaxed);
            }

            // Every 100 ms once >= 3.0 s accumulated: record 3 s sliding block for EBU Tech 3342 LRA.
            if (segmentsWritten >= 30 && s >= kBinMin)
            {
                const int bin = std::clamp(static_cast<int>((s - kBinMin) / kBinWidth), 0, kBins - 1);
                lraHistogram[static_cast<size_t>(bin)].fetch_add(1, std::memory_order_relaxed);
            }

            // Gate-out tracking (COMPATIBILITY H7): 10.0 s (100 segments) without programme >= -70 LUFS.
            if (segmentsWritten >= 4)
            {
                if (m >= kBinMin)
                    segmentsBelowGate = 0;
                else
                    segmentsBelowGate = std::min<uint64_t>(segmentsBelowGate + 1, 10000);

                const LoudnessGateState gs = paused.load(std::memory_order_relaxed)
                    ? LoudnessGateState::Paused
                    : (segmentsBelowGate >= 100 ? LoudnessGateState::GatedOut : LoudnessGateState::Running);
                gateState.store(gs, std::memory_order_relaxed);
            }

            // 1 Hz Short-Term history log for 10-minute rolling display (BCAST 3.5).
            if (++subSecondSegmentCounter >= 10)
            {
                subSecondSegmentCounter = 0;
                const uint32_t idx = historyWriteCount.load(std::memory_order_relaxed);
                history1Hz[static_cast<size_t>(idx % kHistorySeconds)].store(static_cast<float>(s), std::memory_order_relaxed);
                historyWriteCount.store(idx + 1, std::memory_order_release);
            }
        }

        static constexpr int kSegments = 32;

        double sr{48000.0};
        Biquad stage[2]{};
        std::array<State, 2> state{};
        int segmentLength{4800};
        double segmentAccum{0.0};
        int segmentCount{0};
        std::array<double, kSegments> segments{};
        uint64_t segmentsWritten{0};
        uint64_t segmentsBelowGate{0};
        int subSecondSegmentCounter{0};
        TruePeakDetector tpL, tpR;

        std::array<std::atomic<uint64_t>, kBins> histogram{};
        std::array<std::atomic<uint64_t>, kBins> lraHistogram{};
        std::array<std::atomic<float>, kHistorySeconds> history1Hz{};
        std::atomic<uint32_t> historyWriteCount{0};
        std::atomic<float> momentary{-200.0f};
        std::atomic<float> shortTerm{-200.0f};
        std::atomic<float> truePeakMax{0.0f};
        std::atomic<float> blockTruePeak{0.0f};
        std::atomic<bool> paused{false};
        std::atomic<LoudnessGateState> gateState{LoudnessGateState::Running};
        std::atomic<EbuScale> ebuScale{EbuScale::Plus9};
        std::atomic<bool> relativeMode{false};
        std::atomic<bool> resetRequested{false};
    };
} // namespace dsd
