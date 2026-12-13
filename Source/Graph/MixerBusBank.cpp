#include "Graph/MixerBusBank.h"
#include "Channel/AudioChannel.h"
#include <algorithm>
#include <cmath>

namespace dsd
{
    // =========================================================================
    // MixBusNode
    // =========================================================================
    MixBusNode::MixBusNode(NodeType busType, int busIndex, const std::string& busName,
                           bool withRack, bool withLimiter, bool withLoudness,
                           bool withBroadcastDelay)
        : type(busType),
          index(busIndex),
          name(busName),
          useRack(withRack),
          useLimiter(withLimiter),
          useLoudness(withLoudness),
          useDelay(withBroadcastDelay)
    {
    }

    void MixBusNode::prepare(double sampleRate, int maxBlockSize)
    {
        const double safeRate = (sampleRate > 0.0) ? sampleRate : DEFAULT_SAMPLE_RATE;
        const int safeBlock = (maxBlockSize > 0) ? maxBlockSize : DEFAULT_BUFFER_SIZE;
        preparedBlockCap = safeBlock;

        busBuffer.setSize(2, safeBlock, false, true, true);
        busBuffer.clear();
        if (useDelay)
        {
            preDelayBuffer.setSize(2, safeBlock, false, true, true);
            preDelayBuffer.clear();
            broadcastDelay.prepare(safeRate, safeBlock);
        }

        faderProcessor.prepare(safeRate);
        faderProcessor.reset(GainProcessor::dbToLinear(faderDb.load(std::memory_order_relaxed)));
        faderRampTarget.value.store(faderDb.load(std::memory_order_relaxed), std::memory_order_relaxed);
        lastFaderRampGen = faderRampTarget.writeGen.load(std::memory_order_acquire);
        lastAppliedVcaDb = vcaOffsetDb.load(std::memory_order_relaxed);

        muteRamp.prepare(safeRate, LinearSwitchRamp::kDefaultRampSec);
        muteRamp.reset(mute.load(std::memory_order_relaxed) ? 0.0f : 1.0f);

        if (useRack)
            pluginRack.prepare(safeRate, safeBlock);
        if (useLimiter)
            limiter.prepare(safeRate);
        if (useLoudness)
            loudness.prepare(safeRate);
        meterProcessor.prepare(safeRate);
    }

    void MixBusNode::releaseResources()
    {
        busBuffer.setSize(0, 0);
        preDelayBuffer.setSize(0, 0);
        if (useDelay)
            broadcastDelay.releaseResources();
        if (useRack)
            pluginRack.releaseResources();
        meterProcessor.reset();
    }

    void MixBusNode::setFaderDb(float db) noexcept
    {
        setFaderDbWithRamp(db, -1.0f, false);
    }

    void MixBusNode::setFaderDbWithRamp(float db, float rampMs, bool rampInDbDomain) noexcept
    {
        const float clamped = std::clamp(db, MIN_FADER_DB, MAX_FADER_DB);
        faderDb.store(clamped, std::memory_order_relaxed);
        faderRampTarget.store(clamped, rampMs, rampInDbDomain);
    }

    void MixBusNode::clearBuffer(int numSamples) noexcept
    {
        const int safeSamples = std::min(numSamples, busBuffer.getNumSamples());
        if (safeSamples <= 0)
            return;
        busBuffer.clear(0, safeSamples);
    }

    void MixBusNode::accumulateBuffer(const juce::AudioBuffer<float>& src, int numSamples) noexcept
    {
        if (numSamples <= 0 || src.getNumChannels() < 2 || src.getNumSamples() < numSamples
            || busBuffer.getNumChannels() < 2 || busBuffer.getNumSamples() < numSamples)
            return;

        const float* sL = src.getReadPointer(0);
        const float* sR = src.getReadPointer(1);
        float* dL = busBuffer.getWritePointer(0);
        float* dR = busBuffer.getWritePointer(1);
        for (int s = 0; s < numSamples; ++s)
        {
            dL[s] += sL[s];
            dR[s] += sR[s];
        }
    }

    void MixBusNode::accumulateRampedSend(const juce::AudioBuffer<float>& src,
                                          const RouteMatrixCell& cell,
                                          BusSendRampState& ramp,
                                          bool sourceOn,
                                          bool preMuted,
                                          int numSamples) noexcept
    {
        if (numSamples <= 0 || src.getNumChannels() < 2 || src.getNumSamples() < numSamples
            || busBuffer.getNumChannels() < 2 || busBuffer.getNumSamples() < numSamples)
            return;

        const bool enabled = cell.enabled.load(std::memory_order_relaxed);
        const bool preFader = cell.preFader.load(std::memory_order_relaxed);

        if (!enabled)
        {
            ramp.activeLastBlock = false;
            ramp.onOffRamp.reset(sourceOn ? 1.0f : 0.0f);
            ramp.preMuteRamp.reset(preMuted ? 0.0f : 1.0f);
            return;
        }

        const float linear = GainProcessor::dbToLinear(cell.sendGainDb.load(std::memory_order_relaxed));
        float panL = 1.0f, panR = 1.0f;
        RoutingEngine::computeSendPanGains(cell.sendPan.load(std::memory_order_relaxed), panL, panR);
        const float targetL = linear * panL;
        const float targetR = linear * panR;

        if (!ramp.activeLastBlock)
        {
            ramp.appliedGainL = targetL;
            ramp.appliedGainR = targetR;
            ramp.activeLastBlock = true;
            ramp.onOffRamp.reset(sourceOn ? 1.0f : 0.0f);
            ramp.preMuteRamp.reset(preMuted ? 0.0f : 1.0f);
        }
        else if (ramp.preFaderLastBlock != preFader)
        {
            ramp.appliedGainL = 0.0f;
            ramp.appliedGainR = 0.0f;
        }
        ramp.preFaderLastBlock = preFader;

        ramp.onOffRamp.setTarget(sourceOn ? 1.0f : 0.0f);
        ramp.preMuteRamp.setTarget(preMuted ? 0.0f : 1.0f);

        const float startL = ramp.appliedGainL;
        const float startR = ramp.appliedGainR;
        ramp.appliedGainL = targetL;
        ramp.appliedGainR = targetR;

        const bool anySwitchRamp = ramp.onOffRamp.isRamping() || ramp.preMuteRamp.isRamping();
        const float* sL = src.getReadPointer(0);
        const float* sR = src.getReadPointer(1);
        float* dL = busBuffer.getWritePointer(0);
        float* dR = busBuffer.getWritePointer(1);

        if (!anySwitchRamp)
        {
            const float sw = ramp.onOffRamp.getCurrent() * ramp.preMuteRamp.getCurrent();
            if (sw <= 0.0f || (targetL <= 0.0f && targetR <= 0.0f && startL <= 0.0f && startR <= 0.0f))
                return;

            if (startL == targetL && startR == targetR)
            {
                const float gL = targetL * sw;
                const float gR = targetR * sw;
                for (int s = 0; s < numSamples; ++s)
                {
                    dL[s] += sL[s] * gL;
                    dR[s] += sR[s] * gR;
                }
            }
            else
            {
                const float stepL = (targetL - startL) / static_cast<float>(numSamples);
                const float stepR = (targetR - startR) / static_cast<float>(numSamples);
                for (int s = 0; s < numSamples; ++s)
                {
                    const float t = static_cast<float>(s + 1);
                    dL[s] += sL[s] * (startL + stepL * t) * sw;
                    dR[s] += sR[s] * (startR + stepR * t) * sw;
                }
            }
        }
        else
        {
            const float stepL = (targetL != startL) ? (targetL - startL) / static_cast<float>(numSamples) : 0.0f;
            const float stepR = (targetR != startR) ? (targetR - startR) / static_cast<float>(numSamples) : 0.0f;
            for (int s = 0; s < numSamples; ++s)
            {
                const float t = static_cast<float>(s + 1);
                const float gL = (stepL == 0.0f) ? targetL : (startL + stepL * t);
                const float gR = (stepR == 0.0f) ? targetR : (startR + stepR * t);
                const float sw = ramp.onOffRamp.nextSample() * ramp.preMuteRamp.nextSample();
                dL[s] += sL[s] * (gL * sw);
                dR[s] += sR[s] * (gR * sw);
            }
        }
    }

    void MixBusNode::processBlock(int numSamples)
    {
        if (numSamples <= 0 || busBuffer.getNumChannels() < 2)
            return;

        if (useRack && pluginRack.getNumPlugins() > 0)
        {
            midiBuffer.clear();
            pluginRack.processBlock(busBuffer, midiBuffer, numSamples);
        }

        const uint32_t fGen = faderRampTarget.writeGen.load(std::memory_order_acquire);
        const float vcaDb = vcaOffsetDb.load(std::memory_order_relaxed);
        if (fGen != lastFaderRampGen || std::abs(vcaDb - lastAppliedVcaDb) > 1.0e-5f)
        {
            const bool onlyVcaChanged = (fGen == lastFaderRampGen);
            lastFaderRampGen = fGen;
            lastAppliedVcaDb = vcaDb;
            const float nomDb = onlyVcaChanged
                                    ? faderDb.load(std::memory_order_relaxed)
                                    : faderRampTarget.value.load(std::memory_order_relaxed);
            const float effectiveDb = (nomDb <= MIN_FADER_DB + 0.01f)
                                        ? MIN_FADER_DB
                                        : std::clamp(nomDb + vcaDb, MIN_FADER_DB, MAX_FADER_DB + 24.0f);
            faderProcessor.setTargetGainDb(
                effectiveDb,
                onlyVcaChanged ? -1.0 : static_cast<double>(faderRampTarget.rampMs.load(std::memory_order_relaxed)),
                !onlyVcaChanged && faderRampTarget.dbDomain.load(std::memory_order_relaxed));
        }
        faderProcessor.processBlock(busBuffer.getArrayOfWritePointers(), 2, numSamples);

        const bool muted = mute.load(std::memory_order_relaxed) || vcaMuted.load(std::memory_order_relaxed);
        muteRamp.setTarget(muted ? 0.0f : 1.0f);
        if (muteRamp.isRamping())
        {
            float* l = busBuffer.getWritePointer(0);
            float* r = busBuffer.getWritePointer(1);
            for (int i = 0; i < numSamples; ++i)
            {
                const float g = muteRamp.nextSample();
                l[i] *= g;
                r[i] *= g;
            }
        }
        else if (muteRamp.getCurrent() <= 0.0f)
        {
            busBuffer.clear(0, numSamples);
        }

        if (useDelay)
        {
            if (preDelayBuffer.getNumSamples() >= numSamples && preDelayBuffer.getNumChannels() >= 2)
            {
                preDelayBuffer.copyFrom(0, 0, busBuffer, 0, 0, numSamples);
                preDelayBuffer.copyFrom(1, 0, busBuffer, 1, 0, numSamples);
            }
            broadcastDelay.process(busBuffer.getWritePointer(0), busBuffer.getWritePointer(1), numSamples);
        }

        if (useLimiter)
            limiter.process(busBuffer.getWritePointer(0), busBuffer.getWritePointer(1), numSamples);
        if (useLoudness)
            loudness.process(busBuffer.getReadPointer(0), busBuffer.getReadPointer(1), numSamples);

        meterProcessor.processBlock(busBuffer.getReadPointer(0),
                                    busBuffer.getReadPointer(1),
                                    numSamples,
                                    meterValues);
    }

    // =========================================================================
    // VcaBusNode
    // =========================================================================
    VcaBusNode::VcaBusNode(int vcaIndex, const std::string& vcaName)
        : index(vcaIndex),
          name(vcaName.empty() ? ("VCA " + std::to_string(vcaIndex + 1)) : vcaName)
    {
    }

    void VcaBusNode::setChannelMember(int chIdx, bool assigned) noexcept
    {
        if (chIdx < 0 || chIdx >= 64)
            return;
        const uint64_t bit = 1ull << static_cast<unsigned>(chIdx);
        uint64_t cur = memberChannelMask.load(std::memory_order_relaxed);
        while (!memberChannelMask.compare_exchange_weak(
            cur, assigned ? (cur | bit) : (cur & ~bit),
            std::memory_order_relaxed, std::memory_order_relaxed))
        {
        }
    }

    bool VcaBusNode::isChannelMember(int chIdx) const noexcept
    {
        if (chIdx < 0 || chIdx >= 64)
            return false;
        return ((memberChannelMask.load(std::memory_order_relaxed) >> static_cast<unsigned>(chIdx)) & 1ull) != 0ull;
    }

    void VcaBusNode::setGroupMember(int grpIdx, bool assigned) noexcept
    {
        if (grpIdx < 0 || grpIdx >= 32)
            return;
        const uint32_t bit = 1u << static_cast<unsigned>(grpIdx);
        uint32_t cur = memberGroupMask.load(std::memory_order_relaxed);
        while (!memberGroupMask.compare_exchange_weak(
            cur, assigned ? (cur | bit) : (cur & ~bit),
            std::memory_order_relaxed, std::memory_order_relaxed))
        {
        }
    }

    bool VcaBusNode::isGroupMember(int grpIdx) const noexcept
    {
        if (grpIdx < 0 || grpIdx >= 32)
            return false;
        return ((memberGroupMask.load(std::memory_order_relaxed) >> static_cast<unsigned>(grpIdx)) & 1u) != 0u;
    }

    // =========================================================================
    // MonitorBusNode
    // =========================================================================
    MonitorBusNode::MonitorBusNode(int monitorIndex)
        : index(monitorIndex)
    {
        // Headphone / monitor ear protection limiter at -6 dBFS by default (SPEC_BROADCAST 6).
        hpLimiter.setEnabled(true);
        hpLimiter.setCeilingDb(-6.0f);
        hpLimiter.setReleaseMs(100.0f);
    }

    void MonitorBusNode::prepare(double sampleRate, int maxBlockSize)
    {
        const double safeRate = (sampleRate > 0.0) ? sampleRate : DEFAULT_SAMPLE_RATE;
        const int safeBlock = (maxBlockSize > 0) ? maxBlockSize : DEFAULT_BUFFER_SIZE;
        preparedBlockCap = safeBlock;

        busBuffer.setSize(2, safeBlock, false, true, true);
        busBuffer.clear();

        levelProcessor.prepare(safeRate);
        levelProcessor.reset(GainProcessor::dbToLinear(levelDb.load(std::memory_order_relaxed)));
        levelRampTarget.value.store(levelDb.load(std::memory_order_relaxed), std::memory_order_relaxed);
        lastLevelRampGen = levelRampTarget.writeGen.load(std::memory_order_acquire);
        lastDimEnabled = dimEnabled.load(std::memory_order_relaxed);
        lastDimDb = dimDb.load(std::memory_order_relaxed);

        muteRamp.prepare(safeRate, LinearSwitchRamp::kDefaultRampSec);
        muteRamp.reset(mute.load(std::memory_order_relaxed) ? 0.0f : 1.0f);

        monoRamp.prepare(safeRate, LinearSwitchRamp::kDefaultRampSec);
        monoRamp.reset(mono.load(std::memory_order_relaxed) ? 1.0f : 0.0f);

        phaseRamp.prepare(safeRate, LinearSwitchRamp::kDefaultRampSec);
        phaseRamp.reset(phaseCheck.load(std::memory_order_relaxed) ? -1.0f : 1.0f);

        hpLimiter.prepare(safeRate);
        meterProcessor.prepare(safeRate);
    }

    void MonitorBusNode::releaseResources()
    {
        busBuffer.setSize(0, 0);
        meterProcessor.reset();
    }

    void MonitorBusNode::processMonitor(const MixBusNode* selectedBus,
                                        const ChannelManager& channels,
                                        const juce::AudioBuffer<float>* externalInputBuf,
                                        const juce::AudioBuffer<float>* oscBuffer,
                                        bool oscToMonitor,
                                        bool talkbackDimActive,
                                        bool sipEnabled,
                                        int numSamples,
                                        bool alarmBeepActive)
    {
        const int safeSamples = std::min(numSamples, busBuffer.getNumSamples());
        if (safeSamples <= 0 || busBuffer.getNumChannels() < 2)
            return;

        numSamples = safeSamples;
        busBuffer.clear(0, numSamples);

        if (getSourceKind() == SourceKind::External)
        {
            if (externalInputBuf != nullptr && externalInputBuf->getNumSamples() >= numSamples && externalInputBuf->getNumChannels() > 0)
            {
                const int pair = std::clamp(extInputPair.load(std::memory_order_relaxed), 0, 15);
                const int chL = std::min(pair * 2, externalInputBuf->getNumChannels() - 1);
                const int chR = std::min(chL + 1, externalInputBuf->getNumChannels() - 1);
                busBuffer.copyFrom(0, 0, externalInputBuf->getReadPointer(chL), numSamples);
                busBuffer.copyFrom(1, 0, externalInputBuf->getReadPointer(chR), numSamples);
            }
        }
        else if (selectedBus != nullptr)
        {
            const auto& tapBuf = selectedBus->getMonitorTapBuffer();
            if (tapBuf.getNumSamples() >= numSamples && tapBuf.getNumChannels() >= 2)
            {
                busBuffer.copyFrom(0, 0, tapBuf, 0, 0, numSamples);
                busBuffer.copyFrom(1, 0, tapBuf, 1, 0, numSamples);
            }
        }

        const int numCh = channels.getNumChannels();
        bool anyListenActive = false;
        for (int c = 0; c < numCh; ++c)
        {
            if (const auto* ch = channels.getChannel(c))
            {
                if (ch->getPfl() || ch->getAfl() || (!sipEnabled && ch->getSolo()))
                {
                    anyListenActive = true;
                    break;
                }
            }
        }

        // Optional PFL/AFL dim on background program bed without muting it (D5).
        if (anyListenActive && pflDimEnabled.load(std::memory_order_relaxed))
        {
            const float bgGain = GainProcessor::dbToLinear(dimDb.load(std::memory_order_relaxed));
            busBuffer.applyGain(0, 0, numSamples, bgGain);
            busBuffer.applyGain(1, 0, numSamples, bgGain);
        }

        // BCAST 6 & D5/D6: PFL, AFL, and non-SIP Solo add to the monitor mix (never replacing it).
        const float pflGain = GainProcessor::dbToLinear(pflLevelDb.load(std::memory_order_relaxed));
        float* dL = busBuffer.getWritePointer(0);
        float* dR = busBuffer.getWritePointer(1);
        for (int c = 0; c < numCh; ++c)
        {
            if (const auto* ch = channels.getChannel(c))
            {
                const bool usePfl = ch->getPfl() || (!sipEnabled && ch->getSolo());
                if (usePfl && ch->getPflBuffer().getNumSamples() >= numSamples)
                {
                    const float* sL = ch->getPflBuffer().getReadPointer(0);
                    const float* sR = ch->getPflBuffer().getReadPointer(1);
                    for (int s = 0; s < numSamples; ++s)
                    {
                        dL[s] += sL[s] * pflGain;
                        dR[s] += sR[s] * pflGain;
                    }
                }
                if (ch->getAfl() && ch->getDmBuffer().getNumSamples() >= numSamples)
                {
                    const float* sL = ch->getDmBuffer().getReadPointer(0);
                    const float* sR = ch->getDmBuffer().getReadPointer(1);
                    for (int s = 0; s < numSamples; ++s)
                    {
                        dL[s] += sL[s] * pflGain;
                        dR[s] += sR[s] * pflGain;
                    }
                }
            }
        }

        if (oscToMonitor && oscBuffer != nullptr && oscBuffer->getNumSamples() >= numSamples && oscBuffer->getNumChannels() >= 2)
        {
            busBuffer.addFrom(0, 0, *oscBuffer, 0, 0, numSamples);
            busBuffer.addFrom(1, 0, *oscBuffer, 1, 0, numSamples);
        }

        monoRamp.setTarget(mono.load(std::memory_order_relaxed) ? 1.0f : 0.0f);
        if (monoRamp.isRamping())
        {
            for (int s = 0; s < numSamples; ++s)
            {
                const float m = monoRamp.nextSample();
                const float mid = (dL[s] + dR[s]) * 0.5f;
                dL[s] += m * (mid - dL[s]);
                dR[s] += m * (mid - dR[s]);
            }
        }
        else if (monoRamp.getCurrent() >= 0.5f)
        {
            for (int s = 0; s < numSamples; ++s)
            {
                const float mid = (dL[s] + dR[s]) * 0.5f;
                dL[s] = mid;
                dR[s] = mid;
            }
        }

        phaseRamp.setTarget(phaseCheck.load(std::memory_order_relaxed) ? -1.0f : 1.0f);
        if (phaseRamp.isRamping())
        {
            for (int s = 0; s < numSamples; ++s)
                dR[s] *= phaseRamp.nextSample();
        }
        else if (phaseRamp.getCurrent() < 0.0f)
        {
            for (int s = 0; s < numSamples; ++s)
                dR[s] = -dR[s];
        }

        const uint32_t lGen = levelRampTarget.writeGen.load(std::memory_order_acquire);
        const bool dimOn = dimEnabled.load(std::memory_order_relaxed) || talkbackDimActive;
        const float dimAtten = dimDb.load(std::memory_order_relaxed);
        if (lGen != lastLevelRampGen || dimOn != lastDimEnabled || std::abs(dimAtten - lastDimDb) > 1.0e-5f)
        {
            const bool onlyDimChanged = (lGen == lastLevelRampGen);
            lastLevelRampGen = lGen;
            lastDimEnabled = dimOn;
            lastDimDb = dimAtten;
            const float baseDb = onlyDimChanged
                                     ? levelDb.load(std::memory_order_relaxed)
                                     : levelRampTarget.value.load(std::memory_order_relaxed);
            const float targetDb = baseDb + (dimOn ? dimAtten : 0.0f);
            levelProcessor.setTargetGainDb(
                std::clamp(targetDb, MIN_FADER_DB, MAX_FADER_DB),
                onlyDimChanged ? -1.0 : static_cast<double>(levelRampTarget.rampMs.load(std::memory_order_relaxed)),
                !onlyDimChanged && levelRampTarget.dbDomain.load(std::memory_order_relaxed));
        }
        levelProcessor.processBlock(busBuffer.getArrayOfWritePointers(), 2, numSamples);

        muteRamp.setTarget(mute.load(std::memory_order_relaxed) ? 0.0f : 1.0f);
        if (muteRamp.isRamping())
        {
            for (int s = 0; s < numSamples; ++s)
            {
                const float g = muteRamp.nextSample();
                dL[s] *= g;
                dR[s] *= g;
            }
        }
        else if (muteRamp.getCurrent() <= 0.0f)
        {
            busBuffer.clear(0, numSamples);
        }

        if (alarmBeepActive)
        {
            const double safeRate = (sampleRateHz > 1000.0) ? sampleRateHz : DEFAULT_SAMPLE_RATE;
            const int64_t cycleSamples = static_cast<int64_t>(std::llround(2.0 * safeRate));
            const int64_t pulseSamples = static_cast<int64_t>(std::llround(0.12 * safeRate));
            const double twoPi = 6.28318530717958647692;
            const double inc = twoPi * 880.0 / safeRate;
            constexpr float kBeepAmp = 0.06309573f; // -24 dBFS Monitor-only alert tone
            for (int s = 0; s < numSamples; ++s)
            {
                const int64_t mod = beepSamplePos % cycleSamples;
                if (mod < pulseSamples)
                {
                    const float env = static_cast<float>(std::sin(3.14159265358979323846 * static_cast<double>(mod) / static_cast<double>(pulseSamples)));
                    const float tone = kBeepAmp * env * static_cast<float>(std::sin(beepPhase));
                    dL[s] += tone;
                    dR[s] += tone;
                }
                beepPhase += inc;
                if (beepPhase >= twoPi)
                    beepPhase -= twoPi;
                ++beepSamplePos;
            }
        }
        else
        {
            beepSamplePos = 0;
            beepPhase = 0.0;
        }

        hpLimiter.process(dL, dR, numSamples);

        meterProcessor.processBlock(busBuffer.getReadPointer(0),
                                    busBuffer.getReadPointer(1),
                                    numSamples,
                                    meterValues);
    }

    // =========================================================================
    // MixerBusBank
    // =========================================================================
    MixerBusBank::MixerBusBank()
    {
        initializeSizes();
    }

    void MixerBusBank::initializeSizes(int numGroups,
                                       int numAux,
                                       int numVcas,
                                       int numMasters,
                                       int numMatrices,
                                       int numMonitors)
    {
        groups.clear();
        auxes.clear();
        vcas.clear();
        masters.clear();
        matrices.clear();
        monitors.clear();

        const int grpCount = std::clamp(numGroups, 0, kMaxGroups);
        const int auxCount = std::clamp(numAux, 0, kMaxAux);
        const int vcaCount = std::clamp(numVcas, 0, kMaxVcas);
        const int mstCount = std::clamp(numMasters, 0, kMaxMasters);
        const int mtxCount = std::clamp(numMatrices, 0, kMaxMatrices);
        const int monCount = std::clamp(numMonitors, 0, 2);

        for (int i = 0; i < grpCount; ++i)
            groups.push_back(std::make_unique<MixBusNode>(NodeType::Group, i, "Group " + std::to_string(i + 1), true, false, false));

        for (int i = 0; i < auxCount; ++i)
            auxes.push_back(std::make_unique<MixBusNode>(NodeType::Aux, i, "Aux " + std::to_string(i + 1), true, false, false));

        for (int i = 0; i < vcaCount; ++i)
            vcas.push_back(std::make_unique<VcaBusNode>(i, "VCA " + std::to_string(i + 1)));

        for (int i = 0; i < mstCount; ++i)
            masters.push_back(std::make_unique<MixBusNode>(NodeType::Master, i, "Master", true, true, true));

        for (int i = 0; i < mtxCount; ++i)
            matrices.push_back(std::make_unique<MixBusNode>(NodeType::Matrix, i, "Matrix " + std::to_string(i + 1), false, true, true, true));

        for (int i = 0; i < monCount; ++i)
            monitors.push_back(std::make_unique<MonitorBusNode>(i));

        for (auto& m : channelGroupMask) m.store(0u, std::memory_order_relaxed);
        for (auto& a : channelMasterAssign) a.store(true, std::memory_order_relaxed);
        for (auto& g : groupMasterAssign) g.store(true, std::memory_order_relaxed);

        for (int m = 0; m < kMaxMatrices; ++m)
        {
            masterMatrixSends[static_cast<size_t>(m)].enabled.store(m == 0, std::memory_order_relaxed);
            masterMatrixSends[static_cast<size_t>(m)].sendGainDb.store(0.0f, std::memory_order_relaxed);
            masterMatrixSends[static_cast<size_t>(m)].sendPan.store(0.0f, std::memory_order_relaxed);
            matrixToOutput[static_cast<size_t>(m)].store(m, std::memory_order_relaxed);
        }
    }

    void MixerBusBank::prepare(double sampleRate, int maxBlockSize)
    {
        const double safeRate = (sampleRate > 0.0) ? sampleRate : DEFAULT_SAMPLE_RATE;
        const int safeBlock = std::max(512, maxBlockSize);
        oscSampleRate = safeRate;
        oscPhase = 0.0;
        oscBuffer.setSize(2, safeBlock, false, true, true);
        oscBuffer.clear();

        for (auto& g : groups)   if (g) g->prepare(safeRate, maxBlockSize);
        for (auto& a : auxes)    if (a) a->prepare(safeRate, maxBlockSize);
        for (auto& m : masters)  if (m) m->prepare(safeRate, maxBlockSize);
        for (auto& x : matrices) if (x) x->prepare(safeRate, maxBlockSize);
        for (auto& n : monitors) if (n) n->prepare(safeRate, maxBlockSize);
        for (auto& mm : mixMinusNodes) mm.prepare(safeRate, maxBlockSize);

        for (auto& row : channelAuxRamps)
            for (auto& cell : row)
                cell.prepare(sampleRate);
        for (auto& row : groupAuxRamps)
            for (auto& cell : row)
                cell.prepare(sampleRate);
        for (auto& cell : masterMatrixRamps)
            cell.prepare(sampleRate);
        for (auto& row : groupMatrixRamps)
            for (auto& cell : row)
                cell.prepare(sampleRate);
        for (auto& row : auxMatrixRamps)
            for (auto& cell : row)
                cell.prepare(sampleRate);
    }

    void MixerBusBank::releaseResources()
    {
        for (auto& g : groups)   if (g) g->releaseResources();
        for (auto& a : auxes)    if (a) a->releaseResources();
        for (auto& m : masters)  if (m) m->releaseResources();
        for (auto& x : matrices) if (x) x->releaseResources();
        for (auto& n : monitors) if (n) n->releaseResources();
        for (auto& mm : mixMinusNodes) mm.releaseResources();
        oscBuffer.setSize(0, 0);
    }

    namespace
    {
        bool isRecordOutputName(const std::string& name) noexcept
        {
            if (name.size() < 3)
                return false;
            for (size_t i = 0; i + 2 < name.size(); ++i)
            {
                const char c0 = static_cast<char>(std::tolower(static_cast<unsigned char>(name[i])));
                const char c1 = static_cast<char>(std::tolower(static_cast<unsigned char>(name[i + 1])));
                const char c2 = static_cast<char>(std::tolower(static_cast<unsigned char>(name[i + 2])));
                if (c0 == 'r' && c1 == 'e' && c2 == 'c')
                    return true;
            }
            return false;
        }
    } // namespace

    void MixerBusBank::setOscillatorMode(int modeInt) noexcept
    {
        const int clamped = std::clamp(modeInt, 0, 3);
        oscMode.store(clamped, std::memory_order_relaxed);
        if (clamped == static_cast<int>(OscillatorMode::Slate))
            triggerSlate(10.0);
        else
            slateSamplesRemaining.store(0, std::memory_order_relaxed);
    }

    void MixerBusBank::triggerSlate(double durationSec) noexcept
    {
        const int64_t samples = std::max<int64_t>(0, std::llround(std::clamp(durationSec, 0.1, 30.0) * oscSampleRate));
        oscMode.store(static_cast<int>(OscillatorMode::Slate), std::memory_order_relaxed);
        slateSamplesRemaining.store(samples, std::memory_order_relaxed);
    }

    void MixerBusBank::processOscillatorBlock(const ChannelManager& channels, int numSamples) noexcept
    {
        const int safeN = std::min(numSamples, oscBuffer.getNumSamples());
        if (safeN <= 0 || oscBuffer.getNumChannels() < 2)
            return;

        const int mode = oscMode.load(std::memory_order_relaxed);
        if (mode == static_cast<int>(OscillatorMode::Off))
        {
            oscBuffer.clear(0, safeN);
            return;
        }

        if (mode == static_cast<int>(OscillatorMode::Slate))
        {
            int64_t rem = slateSamplesRemaining.load(std::memory_order_relaxed);
            if (rem <= 0)
            {
                oscBuffer.clear(0, safeN);
                oscMode.store(static_cast<int>(OscillatorMode::Off), std::memory_order_relaxed);
                return;
            }
            const int activeN = static_cast<int>(std::min<int64_t>(rem, safeN));
            oscBuffer.clear(0, safeN);
            const auto* tbCh = channels.getChannel(talkbackMicCh.load(std::memory_order_relaxed));
            if (tbCh != nullptr && tbCh->getPflBuffer().getNumSamples() >= activeN && tbCh->getPflBuffer().getNumChannels() >= 2)
            {
                const float tbGain = GainProcessor::dbToLinear(talkbackLevelDb.load(std::memory_order_relaxed));
                oscBuffer.copyFrom(0, 0, tbCh->getPflBuffer(), 0, 0, activeN);
                oscBuffer.copyFrom(1, 0, tbCh->getPflBuffer(), 1, 0, activeN);
                oscBuffer.applyGain(0, 0, activeN, tbGain);
                oscBuffer.applyGain(1, 0, activeN, tbGain);
            }
            rem -= activeN;
            slateSamplesRemaining.store(rem, std::memory_order_relaxed);
            if (rem <= 0)
                oscMode.store(static_cast<int>(OscillatorMode::Off), std::memory_order_relaxed);
            return;
        }

        const float amp = GainProcessor::dbToLinear(oscLevelDb.load(std::memory_order_relaxed));
        float* dL = oscBuffer.getWritePointer(0);
        float* dR = oscBuffer.getWritePointer(1);

        if (mode == static_cast<int>(OscillatorMode::Sine))
        {
            const double twoPi = 6.28318530717958647692;
            const double inc = twoPi * static_cast<double>(oscFreqHz.load(std::memory_order_relaxed)) / oscSampleRate;
            for (int i = 0; i < safeN; ++i)
            {
                const float v = amp * static_cast<float>(std::sin(oscPhase));
                dL[i] = v;
                dR[i] = v;
                oscPhase += inc;
                if (oscPhase >= twoPi)
                    oscPhase -= twoPi;
            }
        }
        else // PinkNoise (Paul Kellet deterministic generator, scaled so RMS matches -3.01 dB of peak amp or target dBFS)
        {
            for (int i = 0; i < safeN; ++i)
            {
                oscRng = oscRng * 6364136223846793005ULL + 1442695040888963407ULL;
                const double white = (static_cast<double>(oscRng >> 33) / 1073741824.0) - 1.0;
                pinkB0 = 0.99886 * pinkB0 + white * 0.0555179;
                pinkB1 = 0.99332 * pinkB1 + white * 0.0750759;
                pinkB2 = 0.96900 * pinkB2 + white * 0.1538520;
                pinkB3 = 0.86650 * pinkB3 + white * 0.3104856;
                pinkB4 = 0.55000 * pinkB4 + white * 0.5329522;
                pinkB5 = -0.7616 * pinkB5 - white * 0.0168980;
                const double pinkRaw = (pinkB0 + pinkB1 + pinkB2 + pinkB3 + pinkB4 + pinkB5 + pinkB6 + white * 0.5362) * 0.18;
                pinkB6 = white * 0.115926;
                const float v = static_cast<float>(std::clamp(pinkRaw * static_cast<double>(amp), -1.0, 1.0));
                dL[i] = v;
                dR[i] = v;
            }
        }
    }

    MixBusNode* MixerBusBank::getGroup(int i) noexcept { return (i >= 0 && i < getNumGroups()) ? groups[static_cast<size_t>(i)].get() : nullptr; }
    const MixBusNode* MixerBusBank::getGroup(int i) const noexcept { return (i >= 0 && i < getNumGroups()) ? groups[static_cast<size_t>(i)].get() : nullptr; }
    MixBusNode* MixerBusBank::getAux(int i) noexcept { return (i >= 0 && i < getNumAux()) ? auxes[static_cast<size_t>(i)].get() : nullptr; }
    const MixBusNode* MixerBusBank::getAux(int i) const noexcept { return (i >= 0 && i < getNumAux()) ? auxes[static_cast<size_t>(i)].get() : nullptr; }
    VcaBusNode* MixerBusBank::getVca(int i) noexcept { return (i >= 0 && i < getNumVcas()) ? vcas[static_cast<size_t>(i)].get() : nullptr; }
    const VcaBusNode* MixerBusBank::getVca(int i) const noexcept { return (i >= 0 && i < getNumVcas()) ? vcas[static_cast<size_t>(i)].get() : nullptr; }
    MixBusNode* MixerBusBank::getMaster(int i) noexcept { return (i >= 0 && i < getNumMasters()) ? masters[static_cast<size_t>(i)].get() : nullptr; }
    const MixBusNode* MixerBusBank::getMaster(int i) const noexcept { return (i >= 0 && i < getNumMasters()) ? masters[static_cast<size_t>(i)].get() : nullptr; }
    MixBusNode* MixerBusBank::getMatrix(int i) noexcept { return (i >= 0 && i < getNumMatrices()) ? matrices[static_cast<size_t>(i)].get() : nullptr; }
    const MixBusNode* MixerBusBank::getMatrix(int i) const noexcept { return (i >= 0 && i < getNumMatrices()) ? matrices[static_cast<size_t>(i)].get() : nullptr; }
    MonitorBusNode* MixerBusBank::getMonitor(int i) noexcept { return (i >= 0 && i < getNumMonitors()) ? monitors[static_cast<size_t>(i)].get() : nullptr; }
    const MonitorBusNode* MixerBusBank::getMonitor(int i) const noexcept { return (i >= 0 && i < getNumMonitors()) ? monitors[static_cast<size_t>(i)].get() : nullptr; }

    void MixerBusBank::setChannelGroupAssign(int chIdx, int grpIdx, bool assigned) noexcept
    {
        if (chIdx < 0 || chIdx >= kMaxChannels || grpIdx < 0 || grpIdx >= kMaxGroups)
            return;
        const uint32_t bit = 1u << static_cast<unsigned>(grpIdx);
        auto& mask = channelGroupMask[static_cast<size_t>(chIdx)];
        uint32_t cur = mask.load(std::memory_order_relaxed);
        while (!mask.compare_exchange_weak(cur, assigned ? (cur | bit) : (cur & ~bit),
                                            std::memory_order_relaxed, std::memory_order_relaxed)) {}
    }

    bool MixerBusBank::isChannelInGroup(int chIdx, int grpIdx) const noexcept
    {
        if (chIdx < 0 || chIdx >= kMaxChannels || grpIdx < 0 || grpIdx >= kMaxGroups)
            return false;
        return ((channelGroupMask[static_cast<size_t>(chIdx)].load(std::memory_order_relaxed) >> static_cast<unsigned>(grpIdx)) & 1u) != 0u;
    }

    void MixerBusBank::setChannelMasterAssign(int chIdx, bool assigned) noexcept
    {
        if (chIdx >= 0 && chIdx < kMaxChannels)
            channelMasterAssign[static_cast<size_t>(chIdx)].store(assigned, std::memory_order_relaxed);
    }

    bool MixerBusBank::isChannelToMaster(int chIdx) const noexcept
    {
        return (chIdx >= 0 && chIdx < kMaxChannels) ? channelMasterAssign[static_cast<size_t>(chIdx)].load(std::memory_order_relaxed) : false;
    }

    void MixerBusBank::setGroupMasterAssign(int grpIdx, bool assigned) noexcept
    {
        if (grpIdx >= 0 && grpIdx < kMaxGroups)
            groupMasterAssign[static_cast<size_t>(grpIdx)].store(assigned, std::memory_order_relaxed);
    }

    bool MixerBusBank::isGroupToMaster(int grpIdx) const noexcept
    {
        return (grpIdx >= 0 && grpIdx < kMaxGroups) ? groupMasterAssign[static_cast<size_t>(grpIdx)].load(std::memory_order_relaxed) : false;
    }

    RouteMatrixCell* MixerBusBank::getChannelAuxSend(int chIdx, int auxIdx) noexcept
    {
        if (chIdx >= 0 && chIdx < kMaxChannels && auxIdx >= 0 && auxIdx < kMaxAux)
            return &channelAuxSends[static_cast<size_t>(chIdx)][static_cast<size_t>(auxIdx)];
        return nullptr;
    }

    const RouteMatrixCell* MixerBusBank::getChannelAuxSend(int chIdx, int auxIdx) const noexcept
    {
        if (chIdx >= 0 && chIdx < kMaxChannels && auxIdx >= 0 && auxIdx < kMaxAux)
            return &channelAuxSends[static_cast<size_t>(chIdx)][static_cast<size_t>(auxIdx)];
        return nullptr;
    }

    RouteMatrixCell* MixerBusBank::getGroupAuxSend(int grpIdx, int auxIdx) noexcept
    {
        if (grpIdx >= 0 && grpIdx < kMaxGroups && auxIdx >= 0 && auxIdx < kMaxAux)
            return &groupAuxSends[static_cast<size_t>(grpIdx)][static_cast<size_t>(auxIdx)];
        return nullptr;
    }

    const RouteMatrixCell* MixerBusBank::getGroupAuxSend(int grpIdx, int auxIdx) const noexcept
    {
        if (grpIdx >= 0 && grpIdx < kMaxGroups && auxIdx >= 0 && auxIdx < kMaxAux)
            return &groupAuxSends[static_cast<size_t>(grpIdx)][static_cast<size_t>(auxIdx)];
        return nullptr;
    }

    RouteMatrixCell* MixerBusBank::getMasterMatrixSend(int mtxIdx) noexcept
    {
        return (mtxIdx >= 0 && mtxIdx < kMaxMatrices) ? &masterMatrixSends[static_cast<size_t>(mtxIdx)] : nullptr;
    }

    const RouteMatrixCell* MixerBusBank::getMasterMatrixSend(int mtxIdx) const noexcept
    {
        return (mtxIdx >= 0 && mtxIdx < kMaxMatrices) ? &masterMatrixSends[static_cast<size_t>(mtxIdx)] : nullptr;
    }

    RouteMatrixCell* MixerBusBank::getGroupMatrixSend(int grpIdx, int mtxIdx) noexcept
    {
        if (grpIdx >= 0 && grpIdx < kMaxGroups && mtxIdx >= 0 && mtxIdx < kMaxMatrices)
            return &groupMatrixSends[static_cast<size_t>(grpIdx)][static_cast<size_t>(mtxIdx)];
        return nullptr;
    }

    const RouteMatrixCell* MixerBusBank::getGroupMatrixSend(int grpIdx, int mtxIdx) const noexcept
    {
        if (grpIdx >= 0 && grpIdx < kMaxGroups && mtxIdx >= 0 && mtxIdx < kMaxMatrices)
            return &groupMatrixSends[static_cast<size_t>(grpIdx)][static_cast<size_t>(mtxIdx)];
        return nullptr;
    }

    RouteMatrixCell* MixerBusBank::getAuxMatrixSend(int auxIdx, int mtxIdx) noexcept
    {
        if (auxIdx >= 0 && auxIdx < kMaxAux && mtxIdx >= 0 && mtxIdx < kMaxMatrices)
            return &auxMatrixSends[static_cast<size_t>(auxIdx)][static_cast<size_t>(mtxIdx)];
        return nullptr;
    }

    const RouteMatrixCell* MixerBusBank::getAuxMatrixSend(int auxIdx, int mtxIdx) const noexcept
    {
        if (auxIdx >= 0 && auxIdx < kMaxAux && mtxIdx >= 0 && mtxIdx < kMaxMatrices)
            return &auxMatrixSends[static_cast<size_t>(auxIdx)][static_cast<size_t>(mtxIdx)];
        return nullptr;
    }

    void MixerBusBank::setMatrixOutputIndex(int mtxIdx, int outputIdx) noexcept
    {
        if (mtxIdx >= 0 && mtxIdx < kMaxMatrices)
            matrixToOutput[static_cast<size_t>(mtxIdx)].store(outputIdx, std::memory_order_relaxed);
    }

    int MixerBusBank::getMatrixOutputIndex(int mtxIdx) const noexcept
    {
        return (mtxIdx >= 0 && mtxIdx < kMaxMatrices) ? matrixToOutput[static_cast<size_t>(mtxIdx)].load(std::memory_order_relaxed) : -1;
    }

    void MixerBusBank::applyVcaScalingToMembers(ChannelManager& channels) noexcept
    {
        const int numCh = std::min(channels.getNumChannels(), kMaxChannels);
        for (int c = 0; c < numCh; ++c)
        {
            float sumDb = 0.0f;
            bool muted = false;
            for (const auto& vca : vcas)
            {
                if (vca != nullptr && vca->isChannelMember(c))
                {
                    if (vca->getMute())
                        muted = true;
                    sumDb += vca->getFaderDb();
                }
            }
            if (auto* ch = channels.getChannel(c))
            {
                ch->setVcaOffsetDb(sumDb);
                ch->setVcaMuted(muted);
            }
        }

        const int numGrp = getNumGroups();
        for (int g = 0; g < numGrp; ++g)
        {
            float sumDb = 0.0f;
            bool muted = false;
            for (const auto& vca : vcas)
            {
                if (vca != nullptr && vca->isGroupMember(g))
                {
                    if (vca->getMute())
                        muted = true;
                    sumDb += vca->getFaderDb();
                }
            }
            if (auto* grp = getGroup(g))
            {
                grp->setVcaOffsetDb(sumDb);
                grp->setVcaMuted(muted);
            }
        }
    }

    void MixerBusBank::processGroupNode(int grpIdx, const ChannelManager& channels, int numSamples) noexcept
    {
        auto* grp = getGroup(grpIdx);
        if (grp == nullptr || numSamples <= 0)
            return;

        grp->clearBuffer(numSamples);
        const int numCh = std::min(channels.getNumChannels(), kMaxChannels);
        for (int c = 0; c < numCh; ++c)
        {
            if (isChannelInGroup(c, grpIdx))
            {
                if (const auto* ch = channels.getChannel(c))
                {
                    if (!ch->getDisableOutput())
                        grp->accumulateBuffer(ch->getOutputBuffer(), numSamples);
                }
            }
        }
        grp->processBlock(numSamples);
    }

    void MixerBusBank::processAuxNode(int auxIdx, const ChannelManager& channels, int numSamples) noexcept
    {
        auto* aux = getAux(auxIdx);
        if (aux == nullptr || numSamples <= 0)
            return;

        aux->clearBuffer(numSamples);
        const int numCh = std::min(channels.getNumChannels(), kMaxChannels);
        for (int c = 0; c < numCh; ++c)
        {
            if (const auto* ch = channels.getChannel(c))
            {
                const auto& cell = channelAuxSends[static_cast<size_t>(c)][static_cast<size_t>(auxIdx)];
                if (!cell.enabled.load(std::memory_order_relaxed))
                    continue;
                const bool pre = cell.preFader.load(std::memory_order_relaxed);
                const auto& srcBuf = pre ? ch->getPflBuffer() : ch->getOutputBuffer();
                aux->accumulateRampedSend(srcBuf,
                                          cell,
                                          channelAuxRamps[static_cast<size_t>(c)][static_cast<size_t>(auxIdx)],
                                          !ch->getDisableOutput(),
                                          pre && ch->getMute(),
                                          numSamples);
            }
        }

        const int numGrp = getNumGroups();
        for (int g = 0; g < numGrp; ++g)
        {
            if (const auto* grp = getGroup(g))
            {
                const auto& cell = groupAuxSends[static_cast<size_t>(g)][static_cast<size_t>(auxIdx)];
                if (!cell.enabled.load(std::memory_order_relaxed))
                    continue;
                aux->accumulateRampedSend(grp->getBuffer(),
                                          cell,
                                          groupAuxRamps[static_cast<size_t>(g)][static_cast<size_t>(auxIdx)],
                                          true,
                                          false,
                                          numSamples);
            }
        }

        if (talkbackOn.load(std::memory_order_relaxed)
            && ((talkbackToAuxMask.load(std::memory_order_relaxed) & (1u << static_cast<unsigned>(auxIdx))) != 0u))
        {
            if (const auto* tbCh = channels.getChannel(talkbackMicCh.load(std::memory_order_relaxed)))
            {
                const int safeTb = std::min({ numSamples, aux->getBuffer().getNumSamples(), tbCh->getPflBuffer().getNumSamples() });
                if (safeTb > 0 && tbCh->getPflBuffer().getNumChannels() >= 2)
                {
                    const float tbGain = GainProcessor::dbToLinear(talkbackLevelDb.load(std::memory_order_relaxed));
                    aux->getBuffer().addFrom(0, 0, tbCh->getPflBuffer(), 0, 0, safeTb, tbGain);
                    aux->getBuffer().addFrom(1, 0, tbCh->getPflBuffer(), 1, 0, safeTb, tbGain);
                }
            }
        }

        aux->processBlock(numSamples);
    }

    void MixerBusBank::processMasterNode(int mstIdx, const ChannelManager& channels, int numSamples) noexcept
    {
        auto* mst = getMaster(mstIdx);
        if (mst == nullptr || numSamples <= 0)
            return;

        mst->clearBuffer(numSamples);
        const int numGrp = getNumGroups();
        for (int g = 0; g < numGrp; ++g)
        {
            if (isGroupToMaster(g))
                if (const auto* grp = getGroup(g))
                    mst->accumulateBuffer(grp->getBuffer(), numSamples);
        }

        const int numCh = std::min(channels.getNumChannels(), kMaxChannels);
        for (int c = 0; c < numCh; ++c)
        {
            if (isChannelToMaster(c))
            {
                if (const auto* ch = channels.getChannel(c))
                {
                    if (!ch->getDisableOutput())
                        mst->accumulateBuffer(ch->getOutputBuffer(), numSamples);
                }
            }
        }

        const int om = oscMode.load(std::memory_order_relaxed);
        const int od = oscDest.load(std::memory_order_relaxed);
        if ((om == static_cast<int>(OscillatorMode::Sine) || om == static_cast<int>(OscillatorMode::PinkNoise))
            && (od == 1 || od == 2))
        {
            mst->accumulateBuffer(oscBuffer, numSamples);
        }

        mst->processBlock(numSamples);
    }

    void MixerBusBank::processMatrixNode(int mtxIdx, int numSamples) noexcept
    {
        auto* mtx = getMatrix(mtxIdx);
        if (mtx == nullptr || numSamples <= 0)
            return;

        mtx->clearBuffer(numSamples);
        if (const auto* mst = getMaster(0))
        {
            const auto& cell = masterMatrixSends[static_cast<size_t>(mtxIdx)];
            mtx->accumulateRampedSend(mst->getBuffer(),
                                      cell,
                                      masterMatrixRamps[static_cast<size_t>(mtxIdx)],
                                      true,
                                      false,
                                      numSamples);
        }

        const int numGrp = getNumGroups();
        for (int g = 0; g < numGrp; ++g)
        {
            if (const auto* grp = getGroup(g))
            {
                const auto& cell = groupMatrixSends[static_cast<size_t>(g)][static_cast<size_t>(mtxIdx)];
                if (cell.enabled.load(std::memory_order_relaxed))
                    mtx->accumulateRampedSend(grp->getBuffer(),
                                              cell,
                                              groupMatrixRamps[static_cast<size_t>(g)][static_cast<size_t>(mtxIdx)],
                                              true,
                                              false,
                                              numSamples);
            }
        }

        const int numAux = getNumAux();
        for (int a = 0; a < numAux; ++a)
        {
            if (const auto* aux = getAux(a))
            {
                const auto& cell = auxMatrixSends[static_cast<size_t>(a)][static_cast<size_t>(mtxIdx)];
                if (cell.enabled.load(std::memory_order_relaxed))
                    mtx->accumulateRampedSend(aux->getBuffer(),
                                              cell,
                                              auxMatrixRamps[static_cast<size_t>(a)][static_cast<size_t>(mtxIdx)],
                                              true,
                                              false,
                                              numSamples);
            }
        }

        mtx->processBlock(numSamples);
    }

    void MixerBusBank::processMonitorNode(int monIdx,
                                          const ChannelManager& channels,
                                          const juce::AudioBuffer<float>* externalInputBuf,
                                          bool sipEnabled,
                                          int numSamples,
                                          bool alarmBeepActive) noexcept
    {
        auto* mon = getMonitor(monIdx);
        if (mon == nullptr || numSamples <= 0)
            return;

        const MixBusNode* sel = nullptr;
        switch (mon->getSourceKind())
        {
            case MonitorBusNode::SourceKind::Master:
                sel = getMaster(0);
                break;
            case MonitorBusNode::SourceKind::Matrix:
                sel = getMatrix(mon->getSourceIndex());
                break;
            case MonitorBusNode::SourceKind::Aux:
                sel = getAux(mon->getSourceIndex());
                break;
            case MonitorBusNode::SourceKind::External:
                sel = nullptr;
                break;
        }
        const int om = oscMode.load(std::memory_order_relaxed);
        const int od = oscDest.load(std::memory_order_relaxed);
        const bool oscToMon = (om == static_cast<int>(OscillatorMode::Sine) || om == static_cast<int>(OscillatorMode::PinkNoise))
                           && (od == 0 || od == 2);
        const bool tbDim = talkbackOn.load(std::memory_order_relaxed) || isSlateActive();
        mon->processMonitor(sel, channels, externalInputBuf, &oscBuffer, oscToMon, tbDim, sipEnabled, numSamples, alarmBeepActive);
    }

    void MixerBusBank::processMixMinusNode(int guestChIdx,
                                           const ChannelManager& channels,
                                           const RoutingEngine* routing,
                                           bool useV2Graph,
                                           int numSamples) noexcept
    {
        if (guestChIdx < 0 || guestChIdx >= kMaxChannels || numSamples <= 0)
            return;

        auto& mm = mixMinusNodes[static_cast<size_t>(guestChIdx)];
        const auto* guestCh = channels.getChannel(guestChIdx);
        if (guestCh == nullptr || !guestCh->isGuest())
        {
            mm.setActive(false);
            mm.setTargetOutputIndex(-1);
            return;
        }

        const int outIdx = guestCh->getMixMinusOutputIndex();
        mm.setActive(true);
        mm.setTargetOutputIndex(outIdx);

        const int safeN = std::min(numSamples, mm.getPreparedBlockCapacity());
        mm.clearBuffer(safeN);

        const bool excludeMusic = guestCh->getMixMinusExcludeMusic();
        const int srcKind = guestCh->getMixMinusSourceKind(); // 0=Master, 1=Aux, 2=Group
        const int srcIdx = guestCh->getMixMinusSourceIndex();
        const int numCh = std::min(channels.getNumChannels(), kMaxChannels);

        const auto* mst = getMaster(0);
        const float mstGain = (mst == nullptr || mst->getMute()) ? 0.0f : GainProcessor::dbToLinear(mst->getFaderDb());

        for (int c = 0; c < numCh; ++c)
        {
            // Strict N-1 exclusion: the guest's own signal is never read or summed.
            if (c == guestChIdx)
                continue;

            const auto* ch = channels.getChannel(c);
            if (ch == nullptr)
                continue;
            if (excludeMusic && ch->isMusic())
                continue;

            if (srcKind == 1) // Aux bus N-1
            {
                const auto* aux = getAux(srcIdx);
                const float auxGain = (aux == nullptr || aux->getMute()) ? 0.0f : GainProcessor::dbToLinear(aux->getFaderDb());
                if (auxGain <= 0.0f || srcIdx < 0 || srcIdx >= getNumAux())
                    continue;

                if (const auto* cell = getChannelAuxSend(c, srcIdx); cell != nullptr && cell->enabled.load(std::memory_order_relaxed))
                {
                    const bool pre = cell->preFader.load(std::memory_order_relaxed);
                    if (!(!pre && ch->getDisableOutput()))
                    {
                        const auto& srcBuf = pre ? ch->getPflBuffer() : ch->getOutputBuffer();
                        const float sendLin = (pre && ch->getMute()) ? 0.0f
                                            : GainProcessor::dbToLinear(cell->sendGainDb.load(std::memory_order_relaxed));
                        float panL = 1.0f, panR = 1.0f;
                        RoutingEngine::computeSendPanGains(cell->sendPan.load(std::memory_order_relaxed), panL, panR);
                        mm.accumulateScaled(srcBuf, sendLin * auxGain * panL, sendLin * auxGain * panR, safeN);
                    }
                }

                for (int g = 0; g < getNumGroups(); ++g)
                {
                    if (!isChannelInGroup(c, g))
                        continue;
                    const auto* grp = getGroup(g);
                    const auto* gCell = getGroupAuxSend(g, srcIdx);
                    if (grp != nullptr && !grp->getMute() && !ch->getDisableOutput()
                        && gCell != nullptr && gCell->enabled.load(std::memory_order_relaxed))
                    {
                        const float grpGain = GainProcessor::dbToLinear(grp->getFaderDb());
                        const float sendLin = GainProcessor::dbToLinear(gCell->sendGainDb.load(std::memory_order_relaxed));
                        float panL = 1.0f, panR = 1.0f;
                        RoutingEngine::computeSendPanGains(gCell->sendPan.load(std::memory_order_relaxed), panL, panR);
                        mm.accumulateScaled(ch->getOutputBuffer(),
                                            grpGain * sendLin * auxGain * panL,
                                            grpGain * sendLin * auxGain * panR,
                                            safeN);
                    }
                }
            }
            else if (srcKind == 2) // Group bus N-1
            {
                const auto* grp = getGroup(srcIdx);
                if (grp != nullptr && !grp->getMute() && !ch->getDisableOutput() && isChannelInGroup(c, srcIdx))
                {
                    const float grpGain = GainProcessor::dbToLinear(grp->getFaderDb());
                    mm.accumulateScaled(ch->getOutputBuffer(), grpGain, grpGain, safeN);
                }
            }
            else // Master bus N-1 (default)
            {
                if (useV2Graph)
                {
                    if (!ch->getDisableOutput() && mstGain > 0.0f)
                    {
                        float gain = isChannelToMaster(c) ? 1.0f : 0.0f;
                        for (int g = 0; g < getNumGroups(); ++g)
                        {
                            if (isChannelInGroup(c, g) && isGroupToMaster(g))
                            {
                                if (const auto* grp = getGroup(g); grp != nullptr && !grp->getMute())
                                    gain += GainProcessor::dbToLinear(grp->getFaderDb());
                            }
                        }
                        if (gain > 0.0f)
                            mm.accumulateScaled(ch->getOutputBuffer(), gain * mstGain, gain * mstGain, safeN);
                    }
                }
                else if (routing != nullptr && routing->isRouteEnabled(c, 0))
                {
                    const bool pre = routing->isRoutePreFader(c, 0);
                    if (!ch->getDisableOutput() || pre)
                    {
                        const auto& srcBuf = pre ? ch->getPflBuffer() : ch->getOutputBuffer();
                        const float sendLin = (pre && ch->getMute()) ? 0.0f
                                            : GainProcessor::dbToLinear(routing->getRouteGainDb(c, 0));
                        float panL = 1.0f, panR = 1.0f;
                        RoutingEngine::computeSendPanGains(routing->getRoutePan(c, 0), panL, panR);
                        mm.accumulateScaled(srcBuf, sendLin * panL, sendLin * panR, safeN);
                    }
                }
            }
        }

        if (talkbackOn.load(std::memory_order_relaxed)
            && talkbackToGuests.load(std::memory_order_relaxed)
            && guestCh->getMixMinusTalkbackEnabled())
        {
            const int tgt = talkbackTargetGuestCh.load(std::memory_order_relaxed);
            if (tgt < 0 || tgt == guestChIdx)
            {
                if (const auto* tbCh = channels.getChannel(talkbackMicCh.load(std::memory_order_relaxed)))
                {
                    if (guestChIdx != talkbackMicCh.load(std::memory_order_relaxed))
                    {
                        const float tbGain = GainProcessor::dbToLinear(talkbackLevelDb.load(std::memory_order_relaxed));
                        mm.accumulateScaled(tbCh->getPflBuffer(), tbGain, tbGain, safeN);
                    }
                }
            }
        }

        mm.applyReturnGainAndMute(safeN, guestCh->getMixMinusLevelDb(), guestCh->getMixMinusMute());
    }

    void MixerBusBank::processAllActiveMixMinusNodes(const ChannelManager& channels,
                                                     const RoutingEngine* routing,
                                                     bool useV2Graph,
                                                     int numSamples) noexcept
    {
        const int numCh = std::min(channels.getNumChannels(), kMaxChannels);
        for (int c = 0; c < numCh; ++c)
            processMixMinusNode(c, channels, routing, useV2Graph, numSamples);
    }

    void MixerBusBank::accumulateMixMinusToOutput(int outIdx, OutputManager& outputs, int numSamples) noexcept
    {
        auto* outBus = outputs.getOutput(outIdx);
        if (outBus == nullptr || numSamples <= 0)
            return;

        for (const auto& mm : mixMinusNodes)
        {
            if (mm.isActive() && mm.getTargetOutputIndex() == outIdx)
            {
                const auto& src = mm.getBuffer();
                const int safeN = std::min({ numSamples, outBus->getBuffer().getNumSamples(), src.getNumSamples() });
                if (safeN > 0)
                {
                    outBus->getBuffer().addFrom(0, 0, src, 0, 0, safeN);
                    outBus->getBuffer().addFrom(1, 0, src, 1, 0, safeN);
                }
            }
        }
    }

    void MixerBusBank::applyBroadcastExtrasToOutput(int outIdx,
                                                    OutputManager& outputs,
                                                    const ChannelManager& channels,
                                                    int numSamples) noexcept
    {
        auto* outBus = outputs.getOutput(outIdx);
        if (outBus == nullptr || numSamples <= 0)
            return;

        const int safeN = std::min(numSamples, outBus->getBuffer().getNumSamples());
        if (safeN <= 0 || outBus->getBuffer().getNumChannels() < 2)
            return;

        const bool isRecOut = (outIdx == 3) || isRecordOutputName(outBus->getName());
        if (isRecOut)
        {
            if (talkbackOn.load(std::memory_order_relaxed) && talkbackToRecord.load(std::memory_order_relaxed))
            {
                if (const auto* tbCh = channels.getChannel(talkbackMicCh.load(std::memory_order_relaxed)))
                {
                    if (tbCh->getPflBuffer().getNumSamples() >= safeN && tbCh->getPflBuffer().getNumChannels() >= 2)
                    {
                        const float tbGain = GainProcessor::dbToLinear(talkbackLevelDb.load(std::memory_order_relaxed));
                        outBus->getBuffer().addFrom(0, 0, tbCh->getPflBuffer(), 0, 0, safeN, tbGain);
                        outBus->getBuffer().addFrom(1, 0, tbCh->getPflBuffer(), 1, 0, safeN, tbGain);
                    }
                }
            }
            if (oscMode.load(std::memory_order_relaxed) == static_cast<int>(OscillatorMode::Slate)
                && oscBuffer.getNumSamples() >= safeN && oscBuffer.getNumChannels() >= 2)
            {
                outBus->getBuffer().addFrom(0, 0, oscBuffer, 0, 0, safeN);
                outBus->getBuffer().addFrom(1, 0, oscBuffer, 1, 0, safeN);
            }
        }

        const int om = oscMode.load(std::memory_order_relaxed);
        if ((om == static_cast<int>(OscillatorMode::Sine) || om == static_cast<int>(OscillatorMode::PinkNoise))
            && oscDest.load(std::memory_order_relaxed) == 2
            && oscBuffer.getNumSamples() >= safeN && oscBuffer.getNumChannels() >= 2)
        {
            outBus->getBuffer().addFrom(0, 0, oscBuffer, 0, 0, safeN);
            outBus->getBuffer().addFrom(1, 0, oscBuffer, 1, 0, safeN);
        }
    }

    void MixerBusBank::routeV2ToOutputNode(int outIdx,
                                           const ChannelManager& channels,
                                           OutputManager& outputs,
                                           int numSamples) noexcept
    {
        auto* outBus = outputs.getOutput(outIdx);
        if (outBus == nullptr || numSamples <= 0)
            return;

        outBus->getBuffer().clear(0, numSamples);
        const int numMtx = getNumMatrices();
        for (int m = 0; m < numMtx; ++m)
        {
            if (getMatrixOutputIndex(m) == outIdx)
            {
                if (const auto* mtx = getMatrix(m))
                {
                    if (mtx->getBuffer().getNumSamples() >= numSamples)
                    {
                        outBus->getBuffer().addFrom(0, 0, mtx->getBuffer(), 0, 0, numSamples);
                        outBus->getBuffer().addFrom(1, 0, mtx->getBuffer(), 1, 0, numSamples);
                    }
                }
            }
        }

        for (int n = 0; n < getNumMonitors(); ++n)
        {
            if (const auto* mon = getMonitor(n))
            {
                if (mon->getTargetOutputIndex() == outIdx && mon->getBuffer().getNumSamples() >= numSamples)
                {
                    outBus->getBuffer().addFrom(0, 0, mon->getBuffer(), 0, 0, numSamples);
                    outBus->getBuffer().addFrom(1, 0, mon->getBuffer(), 1, 0, numSamples);
                }
            }
        }

        accumulateMixMinusToOutput(outIdx, outputs, numSamples);
        applyBroadcastExtrasToOutput(outIdx, outputs, channels, numSamples);

        outBus->processBlock(numSamples);
    }
} // namespace dsd
