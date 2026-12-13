#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <vector>

namespace dsd
{
    /**
     * RT-safe broadcast audio delay (0..30 s) with click-free DUMP and
     * pitch-preserving WSOLA time-stretch catch-up (<= 4 % speedup).
     *
     * All buffers are preallocated in prepare() and released in releaseResources().
     * No heap allocation, lock, logging, or I/O ever happens on process().
     */
    class BroadcastDelay
    {
    public:
        static constexpr double kMaxDelaySeconds = 30.0;
        static constexpr double kMinDumpSeconds  = 0.5;
        static constexpr double kDefaultDumpSec  = 7.0;
        static constexpr double kMaxCatchupRate  = 0.04; // SPEC_BROADCAST 7: up to 4 %

        BroadcastDelay() = default;

        void prepare(double sampleRate, int maxBlockSize)
        {
            const double safeRate = (sampleRate >= 1000.0 && sampleRate <= 192000.0) ? sampleRate : 48000.0;
            sr = safeRate;

            maxDelaySamples = static_cast<int64_t>(std::llround(kMaxDelaySeconds * safeRate));
            const int64_t guardSamples = std::max<int64_t>(8192, static_cast<int64_t>(maxBlockSize) * 4);
            capSamples = maxDelaySamples + guardSamples;

            ringL.assign(static_cast<size_t>(capSamples), 0.0f);
            ringR.assign(static_cast<size_t>(capSamples), 0.0f);

            // 50 ms Hann grain -> 25 ms synthesis hop (Hs). 4 % of Hs >= 48 samples @ 48 kHz.
            hopSamples = std::clamp(static_cast<int>(std::llround(0.025 * safeRate)), 256, 4096);
            searchRadius = std::clamp(static_cast<int>(std::llround(0.002 * safeRate)), 32, hopSamples / 2);
            corrWindowLen = std::clamp(hopSamples / 2, 128, 1024);
            dumpFadeLen = std::max(64, static_cast<int>(std::llround(0.015 * safeRate)));

            hannRise.resize(static_cast<size_t>(hopSamples));
            constexpr double kPi = 3.14159265358979323846;
            for (int k = 0; k < hopSamples; ++k)
                hannRise[static_cast<size_t>(k)] = 0.5f * (1.0f - static_cast<float>(std::cos(kPi * static_cast<double>(k) / static_cast<double>(hopSamples))));

            resetState();
            prepared = true;
        }

        void releaseResources()
        {
            prepared = false;
            std::vector<float>().swap(ringL);
            std::vector<float>().swap(ringR);
            std::vector<float>().swap(hannRise);
            capSamples = 0;
            resetState();
        }

        void resetState() noexcept
        {
            if (!ringL.empty()) std::fill(ringL.begin(), ringL.end(), 0.0f);
            if (!ringR.empty()) std::fill(ringR.begin(), ringR.end(), 0.0f);
            totalWritten = 0;
            const double targetS = std::clamp(targetSec.load(std::memory_order_relaxed), 0.0f, static_cast<float>(kMaxDelaySeconds));
            targetSamples = static_cast<int64_t>(std::llround(targetS * sr));
            currentDelaySamples = targetSamples;
            readCursor = static_cast<double>(totalWritten - currentDelaySamples);
            fadeSamplesLeft = 0;
            fadeOldCursor = readCursor;
            wsolaActive = false;
            hopPos = 0;
            prevGrainStart = totalWritten - currentDelaySamples;
            nextGrainStart = prevGrainStart;
            lastAppliedTargetGen = targetWriteGen.load(std::memory_order_relaxed);
            lastAppliedDumpGen = dumpGen.load(std::memory_order_relaxed);
            currentSecOut.store(targetS, std::memory_order_relaxed);
            catchingUpOut.store(false, std::memory_order_relaxed);
        }

        void setTargetSeconds(float seconds) noexcept
        {
            const float clamped = std::clamp(seconds, 0.0f, static_cast<float>(kMaxDelaySeconds));
            targetSec.store(clamped, std::memory_order_relaxed);
            targetWriteGen.fetch_add(1, std::memory_order_release);
        }

        float getTargetSeconds() const noexcept
        {
            return targetSec.load(std::memory_order_relaxed);
        }

        void setDefaultDumpSeconds(float seconds) noexcept
        {
            defaultDumpSec.store(std::clamp(seconds, static_cast<float>(kMinDumpSeconds), static_cast<float>(kMaxDelaySeconds)),
                                 std::memory_order_relaxed);
        }

        float getDefaultDumpSeconds() const noexcept
        {
            return defaultDumpSec.load(std::memory_order_relaxed);
        }

        void triggerDump(float overrideSeconds = -1.0f) noexcept
        {
            if (overrideSeconds > 0.0f)
            {
                pendingDumpSec.store(std::clamp(overrideSeconds, static_cast<float>(kMinDumpSeconds), static_cast<float>(kMaxDelaySeconds)),
                                     std::memory_order_relaxed);
            }
            else
            {
                pendingDumpSec.store(-1.0f, std::memory_order_relaxed);
            }
            dumpGen.fetch_add(1, std::memory_order_release);
        }

        float getCurrentDelaySeconds() const noexcept
        {
            return currentSecOut.load(std::memory_order_relaxed);
        }

        bool isCatchingUp() const noexcept
        {
            return catchingUpOut.load(std::memory_order_relaxed);
        }

        void process(float* l, float* r, int numSamples) noexcept
        {
            if (!prepared || capSamples <= 0 || l == nullptr || r == nullptr || numSamples <= 0)
                return;

            // Apply pending target changes (configured delay set before/while running).
            const uint32_t tGen = targetWriteGen.load(std::memory_order_acquire);
            if (tGen != lastAppliedTargetGen)
            {
                lastAppliedTargetGen = tGen;
                const float reqSec = std::clamp(targetSec.load(std::memory_order_relaxed),
                                                0.0f,
                                                static_cast<float>(kMaxDelaySeconds));
                const int64_t newTarget = static_cast<int64_t>(std::llround(static_cast<double>(reqSec) * sr));
                if (newTarget != targetSamples)
                {
                    fadeOldCursor = readCursor;
                    fadeSamplesLeft = dumpFadeLen;
                    targetSamples = newTarget;
                    currentDelaySamples = newTarget;
                    readCursor = static_cast<double>(totalWritten - currentDelaySamples);
                    wsolaActive = false;
                    hopPos = 0;
                }
            }

            // Apply pending DUMP request (drops N seconds from the delayed buffer & engages catch-up).
            const uint32_t dGen = dumpGen.load(std::memory_order_acquire);
            if (dGen != lastAppliedDumpGen)
            {
                lastAppliedDumpGen = dGen;
                const float rawDump = pendingDumpSec.load(std::memory_order_relaxed);
                const float dSec = (rawDump > 0.0f)
                                     ? rawDump
                                     : defaultDumpSec.load(std::memory_order_relaxed);
                const int64_t dropReq = static_cast<int64_t>(std::llround(static_cast<double>(dSec) * sr));
                const int64_t curDelay = std::max<int64_t>(0, totalWritten - static_cast<int64_t>(std::llround(readCursor)));
                const int64_t drop = std::min(dropReq, curDelay);
                if (drop > 0)
                {
                    fadeOldCursor = readCursor;
                    fadeSamplesLeft = dumpFadeLen;
                    readCursor += static_cast<double>(drop);
                    currentDelaySamples = std::max<int64_t>(0, curDelay - drop);
                    hopPos = 0;
                    prevGrainStart = static_cast<int64_t>(std::llround(readCursor)) - hopSamples;
                    nextGrainStart = static_cast<int64_t>(std::llround(readCursor));
                    wsolaActive = (targetSamples > currentDelaySamples + 2);
                }
            }

            // Fast bypass if delay is completely off and not catching up / crossfading.
            if (targetSamples <= 0 && currentDelaySamples <= 0 && !wsolaActive && fadeSamplesLeft <= 0)
            {
                for (int i = 0; i < numSamples; ++i)
                {
                    const size_t wIdx = ringIndex(totalWritten);
                    ringL[wIdx] = l[i];
                    ringR[wIdx] = r[i];
                    ++totalWritten;
                }
                readCursor = static_cast<double>(totalWritten);
                currentDelaySamples = 0;
                currentSecOut.store(0.0f, std::memory_order_relaxed);
                catchingUpOut.store(false, std::memory_order_relaxed);
                return;
            }

            for (int i = 0; i < numSamples; ++i)
            {
                const size_t wIdx = ringIndex(totalWritten);
                ringL[wIdx] = l[i];
                ringR[wIdx] = r[i];
                ++totalWritten;

                float outL = 0.0f;
                float outR = 0.0f;
                const int64_t deficit = targetSamples - static_cast<int64_t>(std::llround(static_cast<double>(totalWritten) - readCursor));

                if (wsolaActive && deficit > 1)
                {
                    const int64_t causalHeadroom = (totalWritten - 1) - static_cast<int64_t>(std::llround(readCursor));
                    if (causalHeadroom >= static_cast<int64_t>(hopSamples) * 2 + 4)
                    {
                        if (hopPos == 0)
                            chooseNextWsolaGrain(deficit);

                        const float wr = hannRise[static_cast<size_t>(hopPos)];
                        const float wf = 1.0f - wr;
                        const int64_t idxFall = prevGrainStart + hopSamples + hopPos;
                        const int64_t idxRise = nextGrainStart + hopPos;

                        outL = wf * readRing(ringL, idxFall) + wr * readRing(ringL, idxRise);
                        outR = wf * readRing(ringR, idxFall) + wr * readRing(ringR, idxRise);

                        readCursor = static_cast<double>(nextGrainStart + hopPos + 1);
                        ++hopPos;
                        if (hopPos >= hopSamples)
                        {
                            hopPos = 0;
                            prevGrainStart = nextGrainStart;
                        }
                    }
                    else
                    {
                        // Very low headroom immediately after a 100 % full buffer dump:
                        // advance cursor cleanly at <= 4 % slower until 2*Hs headroom exists for WSOLA.
                        sampleLinear(readCursor, outL, outR);
                        readCursor += (1.0 - kMaxCatchupRate * 0.95);
                    }

                    const double newDelay = static_cast<double>(totalWritten) - readCursor;
                    if (newDelay >= static_cast<double>(targetSamples) - 0.5)
                    {
                        fadeOldCursor = readCursor;
                        fadeSamplesLeft = dumpFadeLen;
                        wsolaActive = false;
                        hopPos = 0;
                        readCursor = static_cast<double>(totalWritten - targetSamples);
                    }
                }
                else
                {
                    wsolaActive = false;
                    readCursor = static_cast<double>(totalWritten - targetSamples);
                    const int64_t rMono = totalWritten - targetSamples;
                    outL = readRing(ringL, rMono);
                    outR = readRing(ringR, rMono);
                }

                if (fadeSamplesLeft > 0)
                {
                    float oldL = 0.0f, oldR = 0.0f;
                    sampleLinear(fadeOldCursor, oldL, oldR);
                    fadeOldCursor += 1.0;

                    const float t = static_cast<float>(dumpFadeLen - fadeSamplesLeft + 1) / static_cast<float>(dumpFadeLen);
                    const float fadeNew = t;
                    const float fadeOld = 1.0f - t;
                    outL = oldL * fadeOld + outL * fadeNew;
                    outR = oldR * fadeOld + outR * fadeNew;
                    --fadeSamplesLeft;
                }

                l[i] = outL;
                r[i] = outR;
            }

            const int64_t finalDelay = std::clamp<int64_t>(
                totalWritten - static_cast<int64_t>(std::llround(readCursor)),
                0,
                maxDelaySamples);
            currentDelaySamples = finalDelay;
            currentSecOut.store(static_cast<float>(static_cast<double>(finalDelay) / sr), std::memory_order_relaxed);
            catchingUpOut.store(wsolaActive && (finalDelay + 2 < targetSamples), std::memory_order_relaxed);
        }

    private:
        inline size_t ringIndex(int64_t monoSample) const noexcept
        {
            const int64_t rem = monoSample % capSamples;
            return static_cast<size_t>(rem < 0 ? (rem + capSamples) : rem);
        }

        inline float readRing(const std::vector<float>& buf, int64_t monoSample) const noexcept
        {
            if (monoSample < 0 || monoSample >= totalWritten)
                return 0.0f;
            if ((totalWritten - monoSample) > capSamples)
                return 0.0f;
            return buf[ringIndex(monoSample)];
        }

        inline void sampleLinear(double pos, float& outL, float& outR) const noexcept
        {
            const int64_t i0 = static_cast<int64_t>(std::floor(pos));
            const float frac = static_cast<float>(pos - static_cast<double>(i0));
            const float aL = readRing(ringL, i0);
            const float bL = readRing(ringL, i0 + 1);
            const float aR = readRing(ringR, i0);
            const float bR = readRing(ringR, i0 + 1);
            outL = aL + (bL - aL) * frac;
            outR = aR + (bR - aR) * frac;
        }

        void chooseNextWsolaGrain(int64_t deficit) noexcept
        {
            // Target <= 3.85 % speedup (strictly <= 4 %): advance by ~0.9615 * hopSamples per hop.
            const int64_t desiredStepDown = std::min<int64_t>(
                deficit,
                std::max<int64_t>(1, static_cast<int64_t>(std::llround(static_cast<double>(hopSamples) * 0.0385))));
            const int64_t minAllowedAdvance = static_cast<int64_t>(std::ceil(static_cast<double>(hopSamples) * (1.0 - kMaxCatchupRate)));
            const int64_t maxAllowedAdvance = hopSamples;
            const int64_t nominalNext = prevGrainStart + std::clamp(hopSamples - desiredStepDown, minAllowedAdvance, maxAllowedAdvance);

            const int64_t tailStart = prevGrainStart + hopSamples;
            const int64_t maxCausalStart = (totalWritten - 1) - static_cast<int64_t>(hopSamples);
            const int64_t lowCand  = std::max<int64_t>(prevGrainStart + minAllowedAdvance, nominalNext - searchRadius);
            const int64_t highCand = std::min<int64_t>({ prevGrainStart + maxAllowedAdvance, nominalNext + searchRadius, maxCausalStart });

            if (highCand <= lowCand)
            {
                nextGrainStart = std::min(nominalNext, maxCausalStart);
                return;
            }

            // Compute template energy over first corrWindowLen (decimated by 2 for O(1) RT cost).
            double bestScore = -1.0e30;
            int64_t bestCand = std::clamp(nominalNext, lowCand, highCand);

            for (int64_t cand = lowCand; cand <= highCand; cand += 2)
            {
                double dot = 0.0;
                double norm = 1.0e-12;
                for (int k = 0; k < corrWindowLen; k += 2)
                {
                    const double t = 0.5 * (static_cast<double>(readRing(ringL, tailStart + k))
                                          + static_cast<double>(readRing(ringR, tailStart + k)));
                    const double c = 0.5 * (static_cast<double>(readRing(ringL, cand + k))
                                          + static_cast<double>(readRing(ringR, cand + k)));
                    dot += t * c;
                    norm += c * c;
                }
                const double normScore = dot / std::sqrt(norm);
                // Slight bias toward nominal advance so DC/silence tracks nominal 3.85 % rate.
                const double distPenalty = 1.0e-6 * static_cast<double>(std::abs(cand - nominalNext));
                const double score = normScore - distPenalty;
                if (score > bestScore)
                {
                    bestScore = score;
                    bestCand = cand;
                }
            }

            // Fine +/- 1 sample refinement around best coarse match.
            const int64_t rLo = std::max(lowCand, bestCand - 1);
            const int64_t rHi = std::min(highCand, bestCand + 1);
            bestScore = -1.0e30;
            for (int64_t cand = rLo; cand <= rHi; ++cand)
            {
                double dot = 0.0;
                double norm = 1.0e-12;
                for (int k = 0; k < corrWindowLen; ++k)
                {
                    const double t = 0.5 * (static_cast<double>(readRing(ringL, tailStart + k))
                                          + static_cast<double>(readRing(ringR, tailStart + k)));
                    const double c = 0.5 * (static_cast<double>(readRing(ringL, cand + k))
                                          + static_cast<double>(readRing(ringR, cand + k)));
                    dot += t * c;
                    norm += c * c;
                }
                const double normScore = dot / std::sqrt(norm);
                const double distPenalty = 1.0e-6 * static_cast<double>(std::abs(cand - nominalNext));
                const double score = normScore - distPenalty;
                if (score > bestScore)
                {
                    bestScore = score;
                    bestCand = cand;
                }
            }

            nextGrainStart = bestCand;
        }

        double sr{48000.0};
        int64_t maxDelaySamples{1440000};
        int64_t capSamples{0};
        int hopSamples{1200};
        int searchRadius{96};
        int corrWindowLen{600};
        int dumpFadeLen{720};
        bool prepared{false};

        std::vector<float> ringL;
        std::vector<float> ringR;
        std::vector<float> hannRise;

        int64_t totalWritten{0};
        int64_t targetSamples{0};
        int64_t currentDelaySamples{0};
        double readCursor{0.0};
        int fadeSamplesLeft{0};
        double fadeOldCursor{0.0};
        bool wsolaActive{false};
        int hopPos{0};
        int64_t prevGrainStart{0};
        int64_t nextGrainStart{0};

        std::atomic<float> targetSec{0.0f};
        std::atomic<float> defaultDumpSec{static_cast<float>(kDefaultDumpSec)};
        std::atomic<float> pendingDumpSec{-1.0f};
        std::atomic<uint32_t> targetWriteGen{0};
        std::atomic<uint32_t> dumpGen{0};
        uint32_t lastAppliedTargetGen{0};
        uint32_t lastAppliedDumpGen{0};

        std::atomic<float> currentSecOut{0.0f};
        std::atomic<bool> catchingUpOut{false};
    };
} // namespace dsd
