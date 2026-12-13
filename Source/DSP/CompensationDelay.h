#pragma once

#include <algorithm>
#include <vector>

namespace dsd
{
    // Stereo delay line used for both plugin delay compensation (PDC) and
    // per-channel lip-sync delay (0..500 ms).
    //
    // Storage is allocated in prepare(); process() never allocates or locks.
    // When the requested delay changes, the output fades to silence over 3 ms,
    // switches the read offset cleanly at zero gain, and fades back in over 3 ms.
    class CompensationDelay
    {
    public:
        static constexpr int kMaxDelaySamples = 16383;

        void prepare(double sampleRate, int minMaxDelaySamples = kMaxDelaySamples)
        {
            int cap = 16384;
            const int needed = std::max(16384, minMaxDelaySamples + 1);
            while (cap < needed && cap < (1 << 20))
                cap <<= 1;

            ringFrames = cap;
            ringMask = cap - 1;
            maxDelaySamples = cap - 1;

            ring.assign(static_cast<size_t>(ringFrames) * 2, 0.0f);
            writePos = 0;
            currentDelay = 0;
            gain = 1.0f;
            stage = Stage::Steady;
            const double fadeSamples = std::max(16.0, sampleRate * 0.003); // 3 ms each way
            fadeStep = static_cast<float>(1.0 / fadeSamples);
        }

        int getMaxDelaySamples() const noexcept { return maxDelaySamples; }
        int getCurrentDelay() const noexcept { return currentDelay; }
        bool isTransitioning() const noexcept { return stage != Stage::Steady; }

        void process(float* left, float* right, int numSamples, int targetDelay) noexcept
        {
            if (ring.empty() || left == nullptr || right == nullptr)
                return;

            targetDelay = std::clamp(targetDelay, 0, maxDelaySamples);

            if (stage == Stage::Steady && targetDelay != currentDelay)
                stage = Stage::FadeOut;
            else if (stage == Stage::FadeIn && targetDelay != currentDelay)
                stage = Stage::FadeOut;

            for (int i = 0; i < numSamples; ++i)
            {
                // Always record the input so a later delay increase reads real audio.
                const size_t w = static_cast<size_t>(writePos) * 2;
                ring[w] = left[i];
                ring[w + 1] = right[i];

                if (stage == Stage::FadeOut)
                {
                    gain -= fadeStep;
                    if (gain <= 0.0f)
                    {
                        gain = 0.0f;
                        currentDelay = targetDelay;
                        stage = Stage::FadeIn;
                    }
                }
                else if (stage == Stage::FadeIn)
                {
                    gain += fadeStep;
                    if (gain >= 1.0f)
                    {
                        gain = 1.0f;
                        stage = Stage::Steady;
                    }
                }

                const size_t r = static_cast<size_t>((writePos - currentDelay) & ringMask) * 2;
                left[i] = ring[r] * gain;
                right[i] = ring[r + 1] * gain;

                writePos = (writePos + 1) & ringMask;
            }
        }

    private:
        enum class Stage { Steady, FadeOut, FadeIn };

        int ringFrames{16384};
        int ringMask{16383};
        int maxDelaySamples{kMaxDelaySamples};
        std::vector<float> ring;
        int writePos{0};
        int currentDelay{0};
        float gain{1.0f};
        float fadeStep{1.0f / 144.0f};
        Stage stage{Stage::Steady};
    };
} // namespace dsd
