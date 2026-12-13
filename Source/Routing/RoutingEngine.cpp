#include "Routing/RoutingEngine.h"
#include "DSP/GainProcessor.h"
#include <cmath>

namespace dsd
{
    RoutingEngine::RoutingEngine()
    {
        // Default routing setup: All channels route to OUT 01 (Studio Monitor) @ 0 dB
        for (int ch = 0; ch < NUM_CHANNELS_LEVEL1; ++ch)
        {
            matrix[ch][0].enabled.store(true, std::memory_order_relaxed);
            matrix[ch][0].sendGainDb.store(0.0f, std::memory_order_relaxed);
            matrix[ch][0].sendPan.store(0.0f, std::memory_order_relaxed);

            // Default disabled for other outputs until enabled by user
            for (int out = 1; out < NUM_OUTPUT_BUSES_LEVEL1; ++out)
            {
                matrix[ch][out].enabled.store(false, std::memory_order_relaxed);
                matrix[ch][out].sendGainDb.store(0.0f, std::memory_order_relaxed);
                matrix[ch][out].sendPan.store(0.0f, std::memory_order_relaxed);
            }
        }
        prepare(DEFAULT_SAMPLE_RATE, DEFAULT_BUFFER_SIZE);
    }

    bool RoutingEngine::isRoutePreFader(int channelIdx, int outputIdx) const noexcept
    {
        if (channelIdx >= 0 && channelIdx < NUM_CHANNELS_LEVEL1 &&
            outputIdx >= 0 && outputIdx < NUM_OUTPUT_BUSES_LEVEL1)
            return matrix[channelIdx][outputIdx].preFader.load(std::memory_order_relaxed);
        return false;
    }

    void RoutingEngine::setRoutePreFader(int channelIdx, int outputIdx, bool preFader) noexcept
    {
        if (channelIdx >= 0 && channelIdx < NUM_CHANNELS_LEVEL1 &&
            outputIdx >= 0 && outputIdx < NUM_OUTPUT_BUSES_LEVEL1)
            matrix[channelIdx][outputIdx].preFader.store(preFader, std::memory_order_relaxed);
    }

    void RoutingEngine::prepare(double sampleRate, int /*maxBlockSize*/)
    {
        preparedSampleRate = (sampleRate > 0.0) ? sampleRate : DEFAULT_SAMPLE_RATE;
        for (int chIdx = 0; chIdx < NUM_CHANNELS_LEVEL1; ++chIdx)
        {
            for (int outIdx = 0; outIdx < NUM_OUTPUT_BUSES_LEVEL1; ++outIdx)
            {
                auto& s = sendState[chIdx][outIdx];
                s.appliedGain = 0.0f;
                s.activeLastBlock = false;
                s.preFaderLastBlock = false;
                s.onOffRamp.prepare(preparedSampleRate, LinearSwitchRamp::kDefaultRampSec);
                s.onOffRamp.reset(1.0f);
                s.preMuteRamp.prepare(preparedSampleRate, LinearSwitchRamp::kDefaultRampSec);
                s.preMuteRamp.reset(1.0f);
            }
        }
    }

    void RoutingEngine::releaseResources()
    {
        prepare(preparedSampleRate, DEFAULT_BUFFER_SIZE);
    }

    bool RoutingEngine::isRouteEnabled(int channelIdx, int outputIdx) const noexcept
    {
        if (channelIdx >= 0 && channelIdx < NUM_CHANNELS_LEVEL1 &&
            outputIdx >= 0 && outputIdx < NUM_OUTPUT_BUSES_LEVEL1)
        {
            return matrix[channelIdx][outputIdx].enabled.load(std::memory_order_relaxed);
        }
        return false;
    }

    void RoutingEngine::setRouteEnabled(int channelIdx, int outputIdx, bool enabled) noexcept
    {
        if (channelIdx >= 0 && channelIdx < NUM_CHANNELS_LEVEL1 &&
            outputIdx >= 0 && outputIdx < NUM_OUTPUT_BUSES_LEVEL1)
        {
            matrix[channelIdx][outputIdx].enabled.store(enabled, std::memory_order_relaxed);
        }
    }

    float RoutingEngine::getRouteGainDb(int channelIdx, int outputIdx) const noexcept
    {
        if (channelIdx >= 0 && channelIdx < NUM_CHANNELS_LEVEL1 &&
            outputIdx >= 0 && outputIdx < NUM_OUTPUT_BUSES_LEVEL1)
        {
            return matrix[channelIdx][outputIdx].sendGainDb.load(std::memory_order_relaxed);
        }
        return 0.0f;
    }

    void RoutingEngine::setRouteGainDb(int channelIdx, int outputIdx, float gainDb) noexcept
    {
        if (channelIdx >= 0 && channelIdx < NUM_CHANNELS_LEVEL1 &&
            outputIdx >= 0 && outputIdx < NUM_OUTPUT_BUSES_LEVEL1)
        {
            matrix[channelIdx][outputIdx].sendGainDb.store(gainDb, std::memory_order_relaxed);
        }
    }

    float RoutingEngine::getRoutePan(int channelIdx, int outputIdx) const noexcept
    {
        if (channelIdx >= 0 && channelIdx < NUM_CHANNELS_LEVEL1 &&
            outputIdx >= 0 && outputIdx < NUM_OUTPUT_BUSES_LEVEL1)
        {
            return matrix[channelIdx][outputIdx].sendPan.load(std::memory_order_relaxed);
        }
        return 0.0f;
    }

    void RoutingEngine::setRoutePan(int channelIdx, int outputIdx, float pan) noexcept
    {
        if (channelIdx >= 0 && channelIdx < NUM_CHANNELS_LEVEL1 &&
            outputIdx >= 0 && outputIdx < NUM_OUTPUT_BUSES_LEVEL1)
        {
            matrix[channelIdx][outputIdx].sendPan.store(pan, std::memory_order_relaxed);
        }
    }

    void RoutingEngine::routeChannelsToOutputs(const ChannelManager& channelManager,
                                              OutputManager& outputManager,
                                              int numSamples)
    {
        if (numSamples <= 0)
            return;

        const int numOutputs = outputManager.getNumOutputs();
        const bool anySolo = channelManager.hasAnySoloChannel();
        const bool anyPfl = channelManager.hasAnyPflChannel();
        const bool anyDirectMonitor = channelManager.hasAnyDirectMonitorChannel();

        for (int outIdx = 0; outIdx < numOutputs; ++outIdx)
        {
            routeChannelsToSingleOutput(channelManager, outputManager, outIdx,
                                        anySolo, anyPfl, anyDirectMonitor, numSamples);
        }
    }

    void RoutingEngine::routeChannelsToSingleOutput(const ChannelManager& channelManager,
                                                    OutputManager& outputManager,
                                                    int outIdx,
                                                    bool anySolo,
                                                    bool anyPfl,
                                                    bool anyDirectMonitor,
                                                    int numSamples)
    {
        if (numSamples <= 0 || outIdx < 0 || outIdx >= NUM_OUTPUT_BUSES_LEVEL1)
            return;

        auto* outBus = outputManager.getOutput(outIdx);
        if (outBus == nullptr)
            return;

        outBus->getBuffer().clear(0, numSamples);
        const bool isMonitorBus = outBus->getMonitor();
        const int numChannels = channelManager.getNumChannels();

        for (int chIdx = 0; chIdx < numChannels; ++chIdx)
        {
            const auto* ch = channelManager.getChannel(chIdx);
            if (ch == nullptr)
                continue;

            if (chIdx < NUM_CHANNELS_LEVEL1)
            {
                    // Monitoring path:
                    // If any channel has PFL or DM active, and this output is a designated MONITOR output:
                    if ((anyPfl || anyDirectMonitor) && isMonitorBus)
                    {
                        if (anyPfl)
                        {
                            // PFL mode: audition PFL-active channels using PRE-FADER / POST-VST tap
                            if (!ch->getPfl())
                                continue;

                            const auto& pflBuf = ch->getPflBuffer();
                            const float* srcL = pflBuf.getReadPointer(0);
                            const float* srcR = pflBuf.getReadPointer(1);

                            auto& outBuf = outBus->getBuffer();
                            float* outWriteL = outBuf.getWritePointer(0);
                            float* outWriteR = outBuf.getWritePointer(1);

                            for (int s = 0; s < numSamples; ++s)
                            {
                                outWriteL[s] += srcL[s];
                                outWriteR[s] += srcR[s];
                            }
                        }
                        else
                        {
                            // DM mode: audition DM-active channels using POST-FADER / POST-VST tap
                            if (!ch->getDirectMonitor())
                                continue;

                            const auto& dmBuf = ch->getDmBuffer();
                            const float* srcL = dmBuf.getReadPointer(0);
                            const float* srcR = dmBuf.getReadPointer(1);

                            auto& outBuf = outBus->getBuffer();
                            float* outWriteL = outBuf.getWritePointer(0);
                            float* outWriteR = outBuf.getWritePointer(1);

                            for (int s = 0; s < numSamples; ++s)
                            {
                                outWriteL[s] += srcL[s];
                                outWriteR[s] += srcR[s];
                            }
                        }
                    }
                    else
                    {
                        // Normal Program Routing path:
                        // Solo filtering and matrix route enable cut immediately;
                        // channel ON/OFF (!disableOutput) and PRE mute crossfade over 3 ms (ARCH RT-3).
                        auto& smoothing = sendState[chIdx][outIdx];
                        const bool routeMatrixAllowed = !(anySolo && !ch->getSolo())
                                                     && matrix[chIdx][outIdx].enabled.load(std::memory_order_relaxed);
                        const bool channelOn = !ch->getDisableOutput();
                        const bool preFaderTap = matrix[chIdx][outIdx].preFader.load(std::memory_order_relaxed);
                        const bool preMuted = preFaderTap && ch->getMute();

                        if (!routeMatrixAllowed)
                        {
                            smoothing.activeLastBlock = false;
                            smoothing.onOffRamp.reset(channelOn ? 1.0f : 0.0f);
                            smoothing.preMuteRamp.reset(preMuted ? 0.0f : 1.0f);
                            continue;
                        }

                        const float sendGainDb = matrix[chIdx][outIdx].sendGainDb.load(std::memory_order_relaxed);
                        const float sendLinear = GainProcessor::dbToLinear(sendGainDb);

                        if (!smoothing.activeLastBlock)
                        {
                            smoothing.appliedGain = sendLinear;
                            smoothing.activeLastBlock = true;
                            smoothing.onOffRamp.reset(channelOn ? 1.0f : 0.0f);
                            smoothing.preMuteRamp.reset(preMuted ? 0.0f : 1.0f);
                        }
                        else if (smoothing.preFaderLastBlock != preFaderTap)
                        {
                            // PRE/POST switched on a live route: the two taps differ by
                            // fader and pan, so fade the new tap in instead of jumping.
                            smoothing.appliedGain = 0.0f;
                        }
                        smoothing.preFaderLastBlock = preFaderTap;

                        smoothing.onOffRamp.setTarget(channelOn ? 1.0f : 0.0f);
                        smoothing.preMuteRamp.setTarget(preMuted ? 0.0f : 1.0f);

                        const float startGain = smoothing.appliedGain;
                        smoothing.appliedGain = sendLinear;

                        const bool anySwitchRamp = smoothing.onOffRamp.isRamping() || smoothing.preMuteRamp.isRamping();
                        if (!anySwitchRamp)
                        {
                            const float switchGain = smoothing.onOffRamp.getCurrent() * smoothing.preMuteRamp.getCurrent();
                            if (switchGain <= 0.0f || (sendLinear <= 0.0f && startGain <= 0.0f))
                                continue;

                            const auto& chBuf = preFaderTap ? ch->getPflBuffer() : ch->getOutputBuffer();
                            const float* chReadL = chBuf.getReadPointer(0);
                            const float* chReadR = chBuf.getReadPointer(1);

                            auto& outBuf = outBus->getBuffer();
                            float* outWriteL = outBuf.getWritePointer(0);
                            float* outWriteR = outBuf.getWritePointer(1);

                            if (startGain == sendLinear)
                            {
                                const float g = sendLinear * switchGain;
                                for (int s = 0; s < numSamples; ++s)
                                {
                                    outWriteL[s] += chReadL[s] * g;
                                    outWriteR[s] += chReadR[s] * g;
                                }
                            }
                            else
                            {
                                // Linear ramp to the new send level across this block.
                                const float step = (sendLinear - startGain) / static_cast<float>(numSamples);
                                for (int s = 0; s < numSamples; ++s)
                                {
                                    const float g = (startGain + step * static_cast<float>(s + 1)) * switchGain;
                                    outWriteL[s] += chReadL[s] * g;
                                    outWriteR[s] += chReadR[s] * g;
                                }
                            }
                        }
                        else
                        {
                            const auto& chBuf = preFaderTap ? ch->getPflBuffer() : ch->getOutputBuffer();
                            const float* chReadL = chBuf.getReadPointer(0);
                            const float* chReadR = chBuf.getReadPointer(1);

                            auto& outBuf = outBus->getBuffer();
                            float* outWriteL = outBuf.getWritePointer(0);
                            float* outWriteR = outBuf.getWritePointer(1);

                            const float step = (sendLinear != startGain)
                                                   ? (sendLinear - startGain) / static_cast<float>(numSamples)
                                                   : 0.0f;
                            for (int s = 0; s < numSamples; ++s)
                            {
                                const float levelGain = (step == 0.0f)
                                                            ? sendLinear
                                                            : (startGain + step * static_cast<float>(s + 1));
                                const float swGain = smoothing.onOffRamp.nextSample() * smoothing.preMuteRamp.nextSample();
                                const float g = levelGain * swGain;
                                outWriteL[s] += chReadL[s] * g;
                                outWriteR[s] += chReadR[s] * g;
                            }
                        }
                    }
            }
        }
    }
} // namespace dsd
