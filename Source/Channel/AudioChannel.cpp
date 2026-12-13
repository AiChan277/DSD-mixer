#include "Channel/AudioChannel.h"

namespace dsd
{
    AudioChannel::AudioChannel(ChannelID id, const std::string& channelName)
        : channelID(id), name(channelName)
    {
        inputSource = std::make_unique<NullInputSource>();
    }

    void AudioChannel::prepare(double sampleRate, int maxBlockSize)
    {
        currentSampleRate = sampleRate;
        currentBlockSize = maxBlockSize;
        isPrepared = true;

        channelBuffer.setSize(2, maxBlockSize, false, true, true);
        channelBuffer.clear();

        pflBuffer.setSize(2, maxBlockSize, false, true, true);
        pflBuffer.clear();

        dmBuffer.setSize(2, maxBlockSize, false, true, true);
        dmBuffer.clear();

        gainProcessor.prepare(sampleRate);
        gainProcessor.reset(GainProcessor::dbToLinear(gainDb.load()));

        faderProcessor.prepare(sampleRate);
        faderProcessor.reset(GainProcessor::dbToLinear(faderDb.load()));

        padRamp.prepare(sampleRate, LinearSwitchRamp::kDefaultRampSec);
        padRamp.reset(padEnabled.load(std::memory_order_relaxed) ? 0.1f : 1.0f);

        polarityRamp.prepare(sampleRate, LinearSwitchRamp::kDefaultRampSec);
        polarityRamp.reset(phaseInvert.load(std::memory_order_relaxed) ? -1.0f : 1.0f);

        monoRamp.prepare(sampleRate, LinearSwitchRamp::kDefaultRampSec);
        monoRamp.reset(forceMono.load(std::memory_order_relaxed) ? 1.0f : 0.0f);

        hpfMixRamp.prepare(sampleRate, LinearSwitchRamp::kDefaultRampSec);
        hpfMixRamp.reset(hpfEnabled.load(std::memory_order_relaxed) ? 1.0f : 0.0f);

        muteRamp.prepare(sampleRate, LinearSwitchRamp::kDefaultRampSec);
        muteRamp.reset(mute.load(std::memory_order_relaxed) ? 0.0f : 1.0f);

        hpfDryBuffer.setSize(2, maxBlockSize, false, true, true);
        hpfDryBuffer.clear();

        panProcessor.setPan(pan.load(std::memory_order_relaxed));
        panProcessor.snapToTarget();

        hpfFilter.prepare(sampleRate);
        hpfFilter.setCutoffHz(80.0);
        hpfFilter.setBypassed(false);
        hpfFilter.reset();

        meterInputProc.prepare(sampleRate);
        meterPostGainProc.prepare(sampleRate);
        meterPostVSTProc.prepare(sampleRate);
        meterProcessor.prepare(sampleRate);

        pluginRack.prepare(sampleRate, maxBlockSize);
        compensationDelay.prepare(sampleRate);

        std::lock_guard<std::mutex> lock(sourceMutex);
        if (inputSource != nullptr)
            inputSource->prepare(sampleRate, maxBlockSize);
    }

    void AudioChannel::releaseResources()
    {
        isPrepared = false;
        channelBuffer.setSize(0, 0);
        pflBuffer.setSize(0, 0);
        dmBuffer.setSize(0, 0);
        hpfDryBuffer.setSize(0, 0);

        padRamp.reset(padEnabled.load(std::memory_order_relaxed) ? 0.1f : 1.0f);
        polarityRamp.reset(phaseInvert.load(std::memory_order_relaxed) ? -1.0f : 1.0f);
        monoRamp.reset(forceMono.load(std::memory_order_relaxed) ? 1.0f : 0.0f);
        hpfMixRamp.reset(hpfEnabled.load(std::memory_order_relaxed) ? 1.0f : 0.0f);
        muteRamp.reset(mute.load(std::memory_order_relaxed) ? 0.0f : 1.0f);

        hpfFilter.reset();

        meterInputProc.reset();
        meterPostGainProc.reset();
        meterPostVSTProc.reset();
        meterProcessor.reset();
        pluginRack.releaseResources();

        std::lock_guard<std::mutex> lock(sourceMutex);
        if (inputSource != nullptr)
            inputSource->releaseResources();
    }

    void AudioChannel::setGainDb(float db) noexcept
    {
        const float clamped = std::clamp(db, MIN_GAIN_DB, MAX_GAIN_DB);
        gainDb.store(clamped, std::memory_order_relaxed);
    }

    void AudioChannel::setFaderDb(float db) noexcept
    {
        const float clamped = std::clamp(db, MIN_FADER_DB, MAX_FADER_DB);
        faderDb.store(clamped, std::memory_order_relaxed);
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

    void AudioChannel::setInputSource(std::unique_ptr<AudioInputSource> source)
    {
        std::unique_ptr<AudioInputSource> oldSource;
        {
            std::lock_guard<std::mutex> lock(sourceMutex);
            oldSource = std::move(inputSource);
            inputSource = std::move(source);
            if (inputSource != nullptr && isPrepared)
                inputSource->prepare(currentSampleRate, currentBlockSize);
        }
    }

    void AudioChannel::processBlock(const juce::AudioBuffer<float>& deviceInputBuffer, int numSamples)
    {
        if (numSamples <= 0)
            return;

        if (channelBuffer.getNumSamples() < numSamples)
            channelBuffer.setSize(2, std::max(currentBlockSize, numSamples), false, true, true);

        // 1. Stage A: Raw Input Acquisition (Lock-free non-blocking try_lock)
        {
            std::unique_lock<std::mutex> lock(sourceMutex, std::try_to_lock);
            if (lock.owns_lock() && inputSource != nullptr)
                inputSource->readBlock(channelBuffer, deviceInputBuffer, numSamples);
            else
                channelBuffer.clear(0, numSamples);
        }

        // Meter Stage A: Raw Input PRE-GAIN (Measures incoming signal BEFORE PAD or any channel processing)
        meterInputProc.processBlock(channelBuffer.getReadPointer(0),
                                    channelBuffer.getReadPointer(1),
                                    numSamples,
                                    meterInputValues);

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
        gainProcessor.setTargetGainDb(gainDb.load(std::memory_order_relaxed));
        gainProcessor.processBlock(channelBuffer.getArrayOfWritePointers(), 2, numSamples);

        // Meter Stage B: Post-Gain / Pre-HPF / Pre-VST
        meterPostGainProc.processBlock(channelBuffer.getReadPointer(0),
                                       channelBuffer.getReadPointer(1),
                                       numSamples,
                                       meterPostGainValues);

        // 6. High-Pass Filter (80 Hz 2nd-order Butterworth), dry/wet crossfaded over 3 ms (ARCH RT-3)
        const bool wantHpf = hpfEnabled.load(std::memory_order_relaxed);
        const bool hpfWasSettledOff = !hpfMixRamp.isRamping() && hpfMixRamp.getCurrent() <= 0.0f;
        if (hpfWasSettledOff && wantHpf)
            hpfFilter.reset();
        hpfMixRamp.setTarget(wantHpf ? 1.0f : 0.0f);

        if (hpfMixRamp.isRamping() || hpfMixRamp.getCurrent() > 0.0f)
        {
            const bool needDryCrossfade = hpfMixRamp.isRamping() || hpfMixRamp.getCurrent() < 1.0f;
            if (needDryCrossfade)
            {
                if (hpfDryBuffer.getNumSamples() < numSamples)
                    hpfDryBuffer.setSize(2, std::max(currentBlockSize, numSamples), false, true, true);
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

        // 8. PFL signal tap: captured POST-VST / PRE-FADER
        if (pflBuffer.getNumSamples() < numSamples)
            pflBuffer.setSize(2, std::max(currentBlockSize, numSamples), false, true, true);
        pflBuffer.copyFrom(0, 0, channelBuffer.getReadPointer(0), numSamples);
        pflBuffer.copyFrom(1, 0, channelBuffer.getReadPointer(1), numSamples);

        // 9. Constant-power Pan Processing
        panProcessor.setPan(pan.load(std::memory_order_relaxed));
        panProcessor.processStereo(channelBuffer.getWritePointer(0),
                                   channelBuffer.getWritePointer(1),
                                   numSamples);

        // 10. Post-fader Gain & Mute Processing (mute crossfaded over 3 ms, ARCH RT-3)
        faderProcessor.setTargetGainDb(faderDb.load(std::memory_order_relaxed));
        faderProcessor.processBlock(channelBuffer.getArrayOfWritePointers(), 2, numSamples);

        muteRamp.setTarget(mute.load(std::memory_order_relaxed) ? 0.0f : 1.0f);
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

        // 12. Direct Monitor (DM) signal tap: captured POST-FADER
        if (dmBuffer.getNumSamples() < numSamples)
            dmBuffer.setSize(2, std::max(currentBlockSize, numSamples), false, true, true);
        dmBuffer.copyFrom(0, 0, channelBuffer.getReadPointer(0), numSamples);
        dmBuffer.copyFrom(1, 0, channelBuffer.getReadPointer(1), numSamples);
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
} // namespace dsd
