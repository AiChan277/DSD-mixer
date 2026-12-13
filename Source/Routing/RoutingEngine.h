#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include "Audio/AudioTypes.h"
#include "Channel/ChannelManager.h"
#include "Output/OutputManager.h"
#include "DSP/LinearSwitchRamp.h"
#include <vector>

namespace dsd
{
    class RoutingEngine
    {
    public:
        RoutingEngine();
        ~RoutingEngine() = default;

        void prepare(double sampleRate, int maxBlockSize);
        void releaseResources();

        // Routes all 16 channels to the 4 customizable output buses via the 16x4 matrix
        void routeChannelsToOutputs(const ChannelManager& channelManager,
                                    OutputManager& outputManager,
                                    int numSamples,
                                    bool sipAllowed = false);

        // Thread-safe per-output routing pass (writes exclusively to outputIdx's buffer & sendState).
        void routeChannelsToSingleOutput(const ChannelManager& channelManager,
                                         OutputManager& outputManager,
                                         int outputIdx,
                                         bool anySolo,
                                         bool anyPfl,
                                         bool anyDirectMonitor,
                                         int numSamples,
                                         bool sipAllowed = false);

        // Matrix Cell access
        bool isRouteEnabled(int channelIdx, int outputIdx) const noexcept;
        void setRouteEnabled(int channelIdx, int outputIdx, bool enabled) noexcept;

        float getRouteGainDb(int channelIdx, int outputIdx) const noexcept;
        void setRouteGainDb(int channelIdx, int outputIdx, float gainDb) noexcept;

        float getRoutePan(int channelIdx, int outputIdx) const noexcept;

        // 0 dB center cosine stereo balance pan law (SPEC_BROADCAST 2):
        // pan in [-1.0, +1.0] -> pan=0 gives (1,1), pan=-1 gives (1,0), pan=+1 gives (0,1).
        static void computeSendPanGains(float pan, float& outGainL, float& outGainR) noexcept;

        // PRE: send taken after the inserts, before fader and pan (independent
        // of the channel fader, ideal for monitor/IFB mixes). POST: default.
        bool isRoutePreFader(int channelIdx, int outputIdx) const noexcept;
        void setRoutePreFader(int channelIdx, int outputIdx, bool preFader) noexcept;
        void setRoutePan(int channelIdx, int outputIdx, float pan) noexcept;

        RouteMatrixCell* getRouteCellPtr(int channelIdx, int outputIdx) noexcept
        {
            if (channelIdx >= 0 && channelIdx < NUM_CHANNELS_LEVEL1 &&
                outputIdx >= 0 && outputIdx < NUM_OUTPUT_BUSES_LEVEL1)
                return &matrix[channelIdx][outputIdx];
            return nullptr;
        }

        const RouteMatrixCell* getRouteCellPtr(int channelIdx, int outputIdx) const noexcept
        {
            if (channelIdx >= 0 && channelIdx < NUM_CHANNELS_LEVEL1 &&
                outputIdx >= 0 && outputIdx < NUM_OUTPUT_BUSES_LEVEL1)
                return &matrix[channelIdx][outputIdx];
            return nullptr;
        }

    private:
        RouteMatrixCell matrix[NUM_CHANNELS_LEVEL1][NUM_OUTPUT_BUSES_LEVEL1];

        // Audio-thread-only smoothing state for each send. Level and pan changes ramp
        // linearly across one block; channel ON/OFF and PRE-fader mute crossfade over 3 ms
        // (ARCH RT-3); solo and matrix route enable keep immediate transitions.
        struct SendSmoothingState
        {
            float appliedGainL{0.0f};
            float appliedGainR{0.0f};
            bool activeLastBlock{false};
            bool preFaderLastBlock{false};
            LinearSwitchRamp onOffRamp;
            LinearSwitchRamp preMuteRamp;
        };
        SendSmoothingState sendState[NUM_CHANNELS_LEVEL1][NUM_OUTPUT_BUSES_LEVEL1];
        double preparedSampleRate{DEFAULT_SAMPLE_RATE};
    };
} // namespace dsd
