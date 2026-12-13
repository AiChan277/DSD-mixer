#include "Channel/AudioChannel.h"

namespace dsd
{
    AudioChannel::AudioChannel(ChannelID id, const std::string& channelName)
        : channelID(id), name(channelName)
    {
        loudnessEnabled.store(id == 1, std::memory_order_relaxed);
        auto* initial = new InputSourceHolder{ std::make_unique<NullInputSource>(),
                                               nextSourceSwapSeq.fetch_add(1, std::memory_order_relaxed) };
        activeHolder.store(initial, std::memory_order_release);
    }

    AudioChannel::~AudioChannel()
    {
        InputSourceHolder* cur = activeHolder.exchange(nullptr, std::memory_order_seq_cst);
        sourceReclaimer.drainAll();
        delete cur;
    }

    void AudioChannel::prepare(double sampleRate, int maxBlockSize)
    {
        const double safeRate = (sampleRate > 0.0) ? sampleRate : DEFAULT_SAMPLE_RATE;
        const int safeBlock = (maxBlockSize > 0) ? maxBlockSize : DEFAULT_BUFFER_SIZE;
        currentSampleRate.store(safeRate, std::memory_order_relaxed);
        currentBlockSize.store(safeBlock, std::memory_order_relaxed);
        isPrepared.store(true, std::memory_order_release);

        channelBuffer.setSize(2, safeBlock, false, true, true);
        channelBuffer.clear();

        pflBuffer.setSize(2, safeBlock, false, true, true);
        pflBuffer.clear();

        dmBuffer.setSize(2, safeBlock, false, true, true);
        dmBuffer.clear();

        gainProcessor.prepare(safeRate);
        gainProcessor.reset(GainProcessor::dbToLinear(gainDb.load()));
        gainRampTarget.value.store(gainDb.load(), std::memory_order_relaxed);
        lastGainRampGen = gainRampTarget.writeGen.load(std::memory_order_acquire);

        faderProcessor.prepare(safeRate);
        faderProcessor.reset(GainProcessor::dbToLinear(faderDb.load()));
        faderRampTarget.value.store(faderDb.load(), std::memory_order_relaxed);
        lastFaderRampGen = faderRampTarget.writeGen.load(std::memory_order_acquire);
        lastAppliedVcaDb = vcaOffsetDb.load(std::memory_order_relaxed);

        padRamp.prepare(safeRate, LinearSwitchRamp::kDefaultRampSec);
        padRamp.reset(padEnabled.load(std::memory_order_relaxed) ? 0.1f : 1.0f);

        polarityRamp.prepare(safeRate, LinearSwitchRamp::kDefaultRampSec);
        polarityRamp.reset(phaseInvert.load(std::memory_order_relaxed) ? -1.0f : 1.0f);

        monoRamp.prepare(safeRate, LinearSwitchRamp::kDefaultRampSec);
        monoRamp.reset(forceMono.load(std::memory_order_relaxed) ? 1.0f : 0.0f);

        hpfMixRamp.prepare(safeRate, LinearSwitchRamp::kDefaultRampSec);
        hpfMixRamp.reset(hpfEnabled.load(std::memory_order_relaxed) ? 1.0f : 0.0f);

        muteRamp.prepare(safeRate, LinearSwitchRamp::kDefaultRampSec);
        muteRamp.reset(mute.load(std::memory_order_relaxed) ? 0.0f : 1.0f);

        sourceSwapRamp.prepare(safeRate, LinearSwitchRamp::kDefaultRampSec);
        sourceSwapRamp.reset(1.0f);
        lastRenderedSwapSeq = 0;
        lastSourceSampleL = 0.0f;
        lastSourceSampleR = 0.0f;
        swapStartSampleL = 0.0f;
        swapStartSampleR = 0.0f;

        hpfDryBuffer.setSize(2, safeBlock, false, true, true);
        hpfDryBuffer.clear();
        postGainBuffer.setSize(2, safeBlock, false, true, true);
        postGainBuffer.clear();

        panProcessor.setPan(pan.load(std::memory_order_relaxed));
        panProcessor.snapToTarget();

        hpfFilter.prepare(safeRate);
        hpfFilter.setCutoffHz(static_cast<double>(hpfFreqHz.load(std::memory_order_relaxed)));
        hpfFilter.setSlopeDbPerOct(hpfSlopeDbPerOct.load(std::memory_order_relaxed));
        hpfFilter.setBypassed(false);
        hpfFilter.reset();

        meterInputProc.prepare(safeRate);
        meterPostGainProc.prepare(safeRate);
        meterPostVSTProc.prepare(safeRate);
        meterProcessor.prepare(safeRate);
        loudnessMeter.prepare(safeRate);

        pluginRack.prepare(safeRate, safeBlock);
        compensationDelay.prepare(safeRate);
        const int maxLipSyncSamples = std::max(32768, static_cast<int>(std::ceil(safeRate * 0.55)));
        channelDelay.prepare(safeRate, maxLipSyncSamples);
        if (!userDelaySampleLocked.load(std::memory_order_relaxed))
        {
            const float ms = std::clamp(userDelayMs.load(std::memory_order_relaxed), 0.0f, 500.0f);
            const int smp = std::clamp(static_cast<int>(std::llround(static_cast<double>(ms) * 0.001 * safeRate)),
                                       0,
                                       channelDelay.getMaxDelaySamples());
            userDelaySamples.store(smp, std::memory_order_relaxed);
        }

        std::lock_guard<std::mutex> lock(sourceControlMutex);
        if (auto* h = activeHolder.load(std::memory_order_acquire))
            if (h->source != nullptr)
                h->source->prepare(safeRate, safeBlock);
    }

    void AudioChannel::releaseResources()
    {
        isPrepared.store(false, std::memory_order_release);
        channelBuffer.setSize(0, 0);
        postGainBuffer.setSize(0, 0);
        pflBuffer.setSize(0, 0);
        dmBuffer.setSize(0, 0);
        hpfDryBuffer.setSize(0, 0);

        padRamp.reset(padEnabled.load(std::memory_order_relaxed) ? 0.1f : 1.0f);
        polarityRamp.reset(phaseInvert.load(std::memory_order_relaxed) ? -1.0f : 1.0f);
        monoRamp.reset(forceMono.load(std::memory_order_relaxed) ? 1.0f : 0.0f);
        hpfMixRamp.reset(hpfEnabled.load(std::memory_order_relaxed) ? 1.0f : 0.0f);
        muteRamp.reset(mute.load(std::memory_order_relaxed) ? 0.0f : 1.0f);
        sourceSwapRamp.reset(1.0f);
        lastRenderedSwapSeq = 0;
        lastSourceSampleL = 0.0f;
        lastSourceSampleR = 0.0f;
        swapStartSampleL = 0.0f;
        swapStartSampleR = 0.0f;

        hpfFilter.reset();

        meterInputProc.reset();
        meterPostGainProc.reset();
        meterPostVSTProc.reset();
        meterProcessor.reset();
        loudnessMeter.resetAll();
        pluginRack.releaseResources();

        {
            std::lock_guard<std::mutex> lock(sourceControlMutex);
            if (auto* h = activeHolder.load(std::memory_order_acquire))
                if (h->source != nullptr)
                    h->source->releaseResources();
        }
        sourceReclaimer.reclaimReady();
    }

    void AudioChannel::setGainDb(float db) noexcept
    {
        setGainDbWithRamp(db, -1.0f, false);
    }

    void AudioChannel::setGainDbWithRamp(float db, float rampMs, bool rampInDbDomain) noexcept
    {
        const float clamped = std::clamp(db, MIN_GAIN_DB, MAX_GAIN_DB);
        gainDb.store(clamped, std::memory_order_relaxed);
        gainRampTarget.store(clamped, rampMs, rampInDbDomain);
    }

    void AudioChannel::setFaderDb(float db) noexcept
    {
        setFaderDbWithRamp(db, -1.0f, false);
    }

    void AudioChannel::setFaderDbWithRamp(float db, float rampMs, bool rampInDbDomain) noexcept
    {
        const float clamped = std::clamp(db, MIN_FADER_DB, MAX_FADER_DB);
        faderDb.store(clamped, std::memory_order_relaxed);
        faderRampTarget.store(clamped, rampMs, rampInDbDomain);
    }

    void AudioChannel::setPan(float panVal) noexcept
    {
        const float clamped = std::clamp(panVal, -1.0f, 1.0f);
        pan.store(clamped, std::memory_order_relaxed);
    }

    void AudioChannel::setDirectMonitor(bool dm) noexcept
    {
        directMonitor.store(dm, std::memory_order_relaxed);
        if (dm)
            pfl.store(false, std::memory_order_relaxed);
    }

    void AudioChannel::setPfl(bool enable) noexcept
    {
        pfl.store(enable, std::memory_order_relaxed);
        if (enable)
            directMonitor.store(false, std::memory_order_relaxed);
    }

    void AudioChannel::setHpfEnabled(bool enable) noexcept
    {
        hpfEnabled.store(enable, std::memory_order_relaxed);
    }

    void AudioChannel::setHpfFrequencyHz(float hz) noexcept
    {
        hpfFreqHz.store(std::clamp(hz, 20.0f, 400.0f), std::memory_order_relaxed);
    }

    void AudioChannel::setHpfSlopeDbPerOct(int slope) noexcept
    {
        hpfSlopeDbPerOct.store(BiquadFilter::snapSlopeDbPerOct(slope), std::memory_order_relaxed);
    }

    void AudioChannel::setDelayMs(float delayMs) noexcept
    {
        const float clampedMs = std::clamp(delayMs, 0.0f, 500.0f);
        userDelaySampleLocked.store(false, std::memory_order_relaxed);
        userDelayMs.store(clampedMs, std::memory_order_relaxed);
        const double sr = currentSampleRate.load(std::memory_order_relaxed);
        const double safeRate = (sr > 0.0) ? sr : DEFAULT_SAMPLE_RATE;
        const int smp = std::clamp(static_cast<int>(std::llround(static_cast<double>(clampedMs) * 0.001 * safeRate)),
                                   0,
                                   channelDelay.getMaxDelaySamples());
        userDelaySamples.store(smp, std::memory_order_relaxed);
    }

    void AudioChannel::setDelaySamples(int samples) noexcept
    {
        const double sr = currentSampleRate.load(std::memory_order_relaxed);
        const double safeRate = (sr > 0.0) ? sr : DEFAULT_SAMPLE_RATE;
        const int maxSmp = std::min(channelDelay.getMaxDelaySamples(),
                                    static_cast<int>(std::llround(0.5 * safeRate)));
        const int clampedSmp = std::clamp(samples, 0, std::max(0, maxSmp));
        userDelaySampleLocked.store(true, std::memory_order_relaxed);
        userDelaySamples.store(clampedSmp, std::memory_order_relaxed);
        userDelayMs.store(static_cast<float>(static_cast<double>(clampedSmp) * 1000.0 / safeRate),
                          std::memory_order_relaxed);
    }

    void AudioChannel::setInputSource(std::unique_ptr<AudioInputSource> source)
    {
        if (source == nullptr)
            source = std::make_unique<NullInputSource>();

        auto* nextHolder = new InputSourceHolder{
            std::move(source),
            nextSourceSwapSeq.fetch_add(1, std::memory_order_relaxed)
        };

        InputSourceHolder* oldHolder = nullptr;
        {
            std::lock_guard<std::mutex> lock(sourceControlMutex);
            if (isPrepared.load(std::memory_order_acquire))
                nextHolder->source->prepare(currentSampleRate.load(std::memory_order_relaxed),
                                            currentBlockSize.load(std::memory_order_relaxed));

            oldHolder = activeHolder.exchange(nextHolder, std::memory_order_seq_cst);
        }

        sourceReclaimer.retireRaw(oldHolder, [](void* p)
        {
            delete static_cast<InputSourceHolder*>(p);
        });
    }

    void AudioChannel::reclaimRetiredSources()
    {
        sourceReclaimer.reclaimReady();
    }

    size_t AudioChannel::getRetiredSourceCount() const
    {
        return sourceReclaimer.getRetiredCount();
    }

    void AudioChannel::setPendingAppCaptureExe(const std::string& exeName)
    {
        std::lock_guard<std::mutex> lock(sourceControlMutex);
        pendingAppCaptureExe = exeName;
    }

    std::string AudioChannel::getPendingAppCaptureExe() const
    {
        std::lock_guard<std::mutex> lock(sourceControlMutex);
        return pendingAppCaptureExe;
    }

    void AudioChannel::processBlock(const juce::AudioBuffer<float>& deviceInputBuffer, int numSamples)
    {
        acquireSourceStage(deviceInputBuffer, numSamples);
        processChannelStage(numSamples);
    }

    void AudioChannel::acquireSourceStage(const juce::AudioBuffer<float>& deviceInputBuffer, int numSamples)
    {
        numSamples = std::min(numSamples, channelBuffer.getNumSamples());
        if (numSamples <= 0 || channelBuffer.getNumChannels() < 2)
            return;

        // 1. Stage A: Raw Input Acquisition (Lock-free RCU load guarded by EpochReclaimer, ARCH RT-2 / B5)
        uint64_t activeSeq = 0;
        {
            EpochReclaimer::ReaderGuard readerGuard(sourceReclaimer);
            InputSourceHolder* holder = activeHolder.load(std::memory_order_seq_cst);
            if (holder != nullptr && holder->source != nullptr)
            {
                activeSeq = holder->swapSeq;
                holder->source->readBlock(channelBuffer, deviceInputBuffer, numSamples);
            }
            else
            {
                channelBuffer.clear(0, numSamples);
            }
        }

        if (lastRenderedSwapSeq == 0)
        {
            lastRenderedSwapSeq = activeSeq;
            sourceSwapRamp.reset(1.0f);
        }
        else if (activeSeq != 0 && activeSeq != lastRenderedSwapSeq)
        {
            lastRenderedSwapSeq = activeSeq;
            swapStartSampleL = lastSourceSampleL;
            swapStartSampleR = lastSourceSampleR;
            sourceSwapRamp.reset(0.0f);
            sourceSwapRamp.setTarget(1.0f);
        }

        if (sourceSwapRamp.isRamping())
        {
            float* inL = channelBuffer.getWritePointer(0);
            float* inR = channelBuffer.getWritePointer(1);
            for (int i = 0; i < numSamples; ++i)
            {
                const float mix = sourceSwapRamp.nextSample();
                inL[i] = swapStartSampleL + mix * (inL[i] - swapStartSampleL);
                inR[i] = swapStartSampleR + mix * (inR[i] - swapStartSampleR);
            }
        }
        lastSourceSampleL = channelBuffer.getSample(0, numSamples - 1);
        lastSourceSampleR = channelBuffer.getSample(1, numSamples - 1);

        // Meter Stage A: Raw Input PRE-GAIN (Measures incoming signal BEFORE PAD or any channel processing)
        meterInputProc.processBlock(channelBuffer.getReadPointer(0),
                                    channelBuffer.getReadPointer(1),
                                    numSamples,
                                    meterInputValues);
    }

    void AudioChannel::processChannelStage(int numSamples)
    {
        numSamples = std::min(numSamples, channelBuffer.getNumSamples());
        if (numSamples <= 0 || channelBuffer.getNumChannels() < 2)
            return;

        // 2. PAD Attenuation (-20 dB = 0.1x linear), crossfaded over 3 ms (ARCH RT-3)
        padRamp.setTarget(padEnabled.load(std::memory_order_relaxed) ? 0.1f : 1.0f);
        if (padRamp.isRamping())
        {
            float* l = channelBuffer.getWritePointer(0);
            float* r = channelBuffer.getWritePointer(1);
            for (int i = 0; i < numSamples; ++i)
            {
                const float g = padRamp.nextSample();
                l[i] *= g;
                r[i] *= g;
            }
        }
        else if (padRamp.getCurrent() != 1.0f)
        {
            const float g = padRamp.getCurrent();
            channelBuffer.applyGain(0, 0, numSamples, g);
            channelBuffer.applyGain(1, 0, numSamples, g);
        }

        // 3. Polarity / Phase Invert, crossfaded over 3 ms (ARCH RT-3)
        polarityRamp.setTarget(phaseInvert.load(std::memory_order_relaxed) ? -1.0f : 1.0f);
        if (polarityRamp.isRamping())
        {
            float* l = channelBuffer.getWritePointer(0);
            float* r = channelBuffer.getWritePointer(1);
            for (int i = 0; i < numSamples; ++i)
            {
                const float g = polarityRamp.nextSample();
                l[i] *= g;
                r[i] *= g;
            }
        }
        else if (polarityRamp.getCurrent() < 0.0f)
        {
            channelBuffer.applyGain(0, 0, numSamples, -1.0f);
            channelBuffer.applyGain(1, 0, numSamples, -1.0f);
        }

        // 4. Force Mono (sum left & right), crossfaded over 3 ms (ARCH RT-3)
        monoRamp.setTarget(forceMono.load(std::memory_order_relaxed) ? 1.0f : 0.0f);
        if (monoRamp.isRamping())
        {
            float* l = channelBuffer.getWritePointer(0);
            float* r = channelBuffer.getWritePointer(1);
            for (int i = 0; i < numSamples; ++i)
            {
                const float m = monoRamp.nextSample();
                const float mono = (l[i] + r[i]) * 0.5f;
                l[i] += m * (mono - l[i]);
                r[i] += m * (mono - r[i]);
            }
        }
        else if (monoRamp.getCurrent() >= 0.5f)
        {
            float* l = channelBuffer.getWritePointer(0);
            float* r = channelBuffer.getWritePointer(1);
            for (int i = 0; i < numSamples; ++i)
            {
                const float mono = (l[i] + r[i]) * 0.5f;
                l[i] = mono;
                r[i] = mono;
            }
        }

        // 5. Pre-fader Input Gain Stage
        const uint32_t gGen = gainRampTarget.writeGen.load(std::memory_order_acquire);
        if (gGen != lastGainRampGen)
        {
            lastGainRampGen = gGen;
            gainProcessor.setTargetGainDb(gainRampTarget.value.load(std::memory_order_relaxed),
                                          static_cast<double>(gainRampTarget.rampMs.load(std::memory_order_relaxed)),
                                          gainRampTarget.dbDomain.load(std::memory_order_relaxed));
        }
        gainProcessor.processBlock(channelBuffer.getArrayOfWritePointers(), 2, numSamples);

        // Meter Stage B: Post-Gain / Pre-HPF / Pre-VST
        meterPostGainProc.processBlock(channelBuffer.getReadPointer(0),
                                       channelBuffer.getReadPointer(1),
                                       numSamples,
                                       meterPostGainValues);
        const int pgCopy = std::min(numSamples, postGainBuffer.getNumSamples());
        if (pgCopy > 0 && postGainBuffer.getNumChannels() >= 2)
        {
            postGainBuffer.copyFrom(0, 0, channelBuffer.getReadPointer(0), pgCopy);
            postGainBuffer.copyFrom(1, 0, channelBuffer.getReadPointer(1), pgCopy);
        }

        // 6. Variable Butterworth High-Pass Filter (20..400 Hz; 6/12/18/24 dB/oct), dry/wet crossfaded over 3 ms (ARCH RT-3 / BCAST 4.1)
        const bool wantHpf = hpfEnabled.load(std::memory_order_relaxed);
        const bool hpfWasSettledOff = !hpfMixRamp.isRamping() && hpfMixRamp.getCurrent() <= 0.0f;
        if (hpfWasSettledOff && wantHpf)
            hpfFilter.reset();
        hpfMixRamp.setTarget(wantHpf ? 1.0f : 0.0f);

        if (hpfMixRamp.isRamping() || hpfMixRamp.getCurrent() > 0.0f)
        {
            hpfFilter.setCutoffHz(static_cast<double>(hpfFreqHz.load(std::memory_order_relaxed)));
            hpfFilter.setSlopeDbPerOct(hpfSlopeDbPerOct.load(std::memory_order_relaxed));

            const bool needDryCrossfade = (hpfMixRamp.isRamping() || hpfMixRamp.getCurrent() < 1.0f)
                                        && (hpfDryBuffer.getNumSamples() >= numSamples && hpfDryBuffer.getNumChannels() >= 2);
            if (needDryCrossfade)
            {
                hpfDryBuffer.copyFrom(0, 0, channelBuffer.getReadPointer(0), numSamples);
                hpfDryBuffer.copyFrom(1, 0, channelBuffer.getReadPointer(1), numSamples);
            }

            hpfFilter.setBypassed(false);
            hpfFilter.processBlock(channelBuffer.getWritePointer(0),
                                   channelBuffer.getWritePointer(1),
                                   numSamples);

            if (needDryCrossfade)
            {
                const float* dryL = hpfDryBuffer.getReadPointer(0);
                const float* dryR = hpfDryBuffer.getReadPointer(1);
                float* wetL = channelBuffer.getWritePointer(0);
                float* wetR = channelBuffer.getWritePointer(1);
                for (int i = 0; i < numSamples; ++i)
                {
                    const float mix = hpfMixRamp.nextSample();
                    wetL[i] = dryL[i] + mix * (wetL[i] - dryL[i]);
                    wetR[i] = dryR[i] + mix * (wetR[i] - dryR[i]);
                }
            }
        }

        // 7. Per-Channel VST3 Plugin Rack
        midiBuffer.clear();
        pluginRack.processBlock(channelBuffer, midiBuffer, numSamples);

        // 7b. Plugin delay compensation (aligns this channel with the slowest one)
        compensationDelay.process(channelBuffer.getWritePointer(0),
                                  channelBuffer.getWritePointer(1),
                                  numSamples,
                                  compensationTarget.load(std::memory_order_relaxed));

        // Meter Stage C: Post-VST
        meterPostVSTProc.processBlock(channelBuffer.getReadPointer(0),
                                      channelBuffer.getReadPointer(1),
                                      numSamples,
                                      meterPostVSTValues);

        // 8. PFL signal tap: captured POST-VST / PRE-FADER (before user lip-sync delay)
        const int pflCopy = std::min(numSamples, pflBuffer.getNumSamples());
        if (pflCopy > 0 && pflBuffer.getNumChannels() >= 2)
        {
            pflBuffer.copyFrom(0, 0, channelBuffer.getReadPointer(0), pflCopy);
            pflBuffer.copyFrom(1, 0, channelBuffer.getReadPointer(1), pflCopy);
        }

        // 8b. Per-channel lip-sync delay (0..500 ms, sample-accurate + 3 ms click-free transition)
        channelDelay.process(channelBuffer.getWritePointer(0),
                             channelBuffer.getWritePointer(1),
                             numSamples,
                             userDelaySamples.load(std::memory_order_relaxed));

        // 9. Constant-power Pan Processing
        panProcessor.setPan(pan.load(std::memory_order_relaxed));
        panProcessor.processStereo(channelBuffer.getWritePointer(0),
                                   channelBuffer.getWritePointer(1),
                                   numSamples);

        // 10. Post-fader Gain & Mute Processing (mute crossfaded over 3 ms, ARCH RT-3)
        const uint32_t fGen = faderRampTarget.writeGen.load(std::memory_order_acquire);
        const float vcaDb = vcaOffsetDb.load(std::memory_order_relaxed);
        if (fGen != lastFaderRampGen || std::abs(vcaDb - lastAppliedVcaDb) > 1.0e-5f)
        {
            const bool onlyVcaChanged = (fGen == lastFaderRampGen);
            lastFaderRampGen = fGen;
            lastAppliedVcaDb = vcaDb;
            const float nominalFaderDb = onlyVcaChanged
                                             ? faderDb.load(std::memory_order_relaxed)
                                             : faderRampTarget.value.load(std::memory_order_relaxed);
            const float effectiveFaderDb = (nominalFaderDb <= MIN_FADER_DB + 0.01f)
                                               ? MIN_FADER_DB
                                               : std::clamp(nominalFaderDb + vcaDb, MIN_FADER_DB, MAX_FADER_DB + 24.0f);
            faderProcessor.setTargetGainDb(
                effectiveFaderDb,
                onlyVcaChanged ? -1.0 : static_cast<double>(faderRampTarget.rampMs.load(std::memory_order_relaxed)),
                !onlyVcaChanged && faderRampTarget.dbDomain.load(std::memory_order_relaxed));
        }
        faderProcessor.processBlock(channelBuffer.getArrayOfWritePointers(), 2, numSamples);

        const bool effectiveMute = mute.load(std::memory_order_relaxed) || vcaMuted.load(std::memory_order_relaxed);
        muteRamp.setTarget(effectiveMute ? 0.0f : 1.0f);
        if (muteRamp.isRamping())
        {
            float* l = channelBuffer.getWritePointer(0);
            float* r = channelBuffer.getWritePointer(1);
            for (int i = 0; i < numSamples; ++i)
            {
                const float g = muteRamp.nextSample();
                l[i] *= g;
                r[i] *= g;
            }
        }
        else if (muteRamp.getCurrent() <= 0.0f)
        {
            channelBuffer.clear(0, numSamples);
        }

        // 11. Meter Stage D: Post-Fader
        meterProcessor.processBlock(channelBuffer.getReadPointer(0),
                                    channelBuffer.getReadPointer(1),
                                    numSamples,
                                    meterValues);
        if (loudnessEnabled.load(std::memory_order_relaxed))
            loudnessMeter.process(channelBuffer.getReadPointer(0),
                                  channelBuffer.getReadPointer(1),
                                  numSamples);

        // 12. Direct Monitor (DM) signal tap: captured POST-FADER
        const int dmCopy = std::min(numSamples, dmBuffer.getNumSamples());
        if (dmCopy > 0 && dmBuffer.getNumChannels() >= 2)
        {
            dmBuffer.copyFrom(0, 0, channelBuffer.getReadPointer(0), dmCopy);
            dmBuffer.copyFrom(1, 0, channelBuffer.getReadPointer(1), dmCopy);
        }
    }

    void AudioChannel::applyOutputGainRamp(float g0, float g1, int numSamples) noexcept
    {
        if (numSamples <= 0 || channelBuffer.getNumSamples() < numSamples || dmBuffer.getNumSamples() < numSamples)
            return;

        for (int ch = 0; ch < 2; ++ch)
        {
            channelBuffer.applyGainRamp(ch, 0, numSamples, g0, g1);
            dmBuffer.applyGainRamp(ch, 0, numSamples, g0, g1);
        }
    }

    const MeterValues& AudioChannel::getMeter(MeterStage stage) const noexcept
    {
        switch (stage)
        {
            case MeterStage::PreGain:   return meterInputValues;
            case MeterStage::PostGain:  return meterPostGainValues;
            case MeterStage::PostVST:   return meterPostVSTValues;
            case MeterStage::PostFader: return meterValues;
        }
        return meterInputValues;
    }

    MeterValues& AudioChannel::getMeter(MeterStage stage) noexcept
    {
        switch (stage)
        {
            case MeterStage::PreGain:   return meterInputValues;
            case MeterStage::PostGain:  return meterPostGainValues;
            case MeterStage::PostVST:   return meterPostVSTValues;
            case MeterStage::PostFader: return meterValues;
        }
        return meterInputValues;
    }

    bool AudioChannel::toggleProcessingAb(std::optional<bool> setBankB)
    {
        std::lock_guard<std::mutex> lock(processingAbMutex);
        const bool currentB = processingBankB.load(std::memory_order_relaxed);
        const bool nextB = setBankB.has_value() ? *setBankB : !currentB;
        if (nextB == currentB)
            return true;

        ChannelProcessingBankState curSnap;
        curSnap.initialized = true;
        curSnap.hpfEnabled = hpfEnabled.load(std::memory_order_relaxed);
        curSnap.hpfFreqHz = hpfFreqHz.load(std::memory_order_relaxed);
        curSnap.hpfSlopeDbPerOct = hpfSlopeDbPerOct.load(std::memory_order_relaxed);
        curSnap.padEnabled = padEnabled.load(std::memory_order_relaxed);
        curSnap.phaseInvert = phaseInvert.load(std::memory_order_relaxed);
        curSnap.forceMono = forceMono.load(std::memory_order_relaxed);
        curSnap.delayMs = userDelayMs.load(std::memory_order_relaxed);
        curSnap.gainDb = gainDb.load(std::memory_order_relaxed);
        pluginRack.captureAllSlotStates(curSnap.pluginStates);

        if (currentB)
            abBankB = std::move(curSnap);
        else
            abBankA = std::move(curSnap);

        ChannelProcessingBankState& target = nextB ? abBankB : abBankA;
        if (!target.initialized)
        {
            const ChannelProcessingBankState& src = nextB ? abBankA : abBankB;
            target = src; // First switch initializes inactive bank cleanly as an editable clone
            target.initialized = true;
        }
        else
        {
            setHpfEnabled(target.hpfEnabled);
            setHpfFrequencyHz(target.hpfFreqHz);
            setHpfSlopeDbPerOct(target.hpfSlopeDbPerOct);
            setPadEnabled(target.padEnabled);
            setPhaseInvert(target.phaseInvert);
            setForceMono(target.forceMono);
            setDelayMs(target.delayMs);
            setGainDb(target.gainDb);
            pluginRack.restoreAllSlotStates(target.pluginStates);
        }

        processingBankB.store(nextB, std::memory_order_relaxed);
        return true;
    }
} // namespace dsd
