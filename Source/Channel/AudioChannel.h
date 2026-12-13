#pragma once

#include <juce_audio_basics/juce_audio_basics.h>
#include "Audio/AudioTypes.h"
#include "Audio/AudioInputSource.h"
#include "Audio/EpochReclaimer.h"
#include "DSP/GainProcessor.h"
#include "DSP/LinearSwitchRamp.h"
#include "DSP/PanProcessor.h"
#include "DSP/MeterProcessor.h"
#include "DSP/BiquadFilter.h"
#include "DSP/CompensationDelay.h"
#include "DSP/LoudnessMeter.h"
#include "Plugin/PluginRack.h"
#include <memory>
#include <mutex>
#include <string>
#include <atomic>

namespace dsd
{
    enum class MeterStage
    {
        PreGain = 0,   // Stage A: Raw input before gain/phase/mono
        PostGain,      // Stage B: Post input-gain, pre-VST
        PostVST,       // Stage C: Post-VST rack
        PostFader      // Stage D: Post-fader & mute
    };

    class AudioChannel
    {
    public:
        AudioChannel(ChannelID id, const std::string& channelName);
        ~AudioChannel();

        void prepare(double sampleRate, int maxBlockSize);
        void releaseResources();

        void acquireSourceStage(const juce::AudioBuffer<float>& deviceInputBuffer, int numSamples);
        void processChannelStage(int numSamples);
        void processBlock(const juce::AudioBuffer<float>& deviceInputBuffer, int numSamples);

        ChannelID getChannelID() const noexcept { return channelID; }
        std::string getName() const { return name; }
        void setName(const std::string& newName) { name = newName; }

        // Parameter Setters (Lock-free atomic writes from UI)
        void setGainDb(float db) noexcept;
        void setGainDbWithRamp(float db, float rampMs, bool rampInDbDomain = false) noexcept;
        float getGainDb() const noexcept { return gainDb.load(std::memory_order_relaxed); }

        void setFaderDb(float db) noexcept;
        void setFaderDbWithRamp(float db, float rampMs, bool rampInDbDomain = false) noexcept;
        float getFaderDb() const noexcept { return faderDb.load(std::memory_order_relaxed); }

        // VCA parameter-domain offset (dB sum from assigned active VCAs) and mute flag.
        void setVcaOffsetDb(float db) noexcept { vcaOffsetDb.store(db, std::memory_order_relaxed); }
        float getVcaOffsetDb() const noexcept { return vcaOffsetDb.load(std::memory_order_relaxed); }
        void setVcaMuted(bool m) noexcept { vcaMuted.store(m, std::memory_order_relaxed); }
        bool isVcaMuted() const noexcept { return vcaMuted.load(std::memory_order_relaxed); }

        void setPan(float panVal) noexcept;
        float getPan() const noexcept { return pan.load(std::memory_order_relaxed); }

        void setMute(bool isMuted) noexcept { mute.store(isMuted, std::memory_order_relaxed); }
        bool getMute() const noexcept { return mute.load(std::memory_order_relaxed); }

        void setSolo(bool isSolo) noexcept { solo.store(isSolo, std::memory_order_relaxed); }
        bool getSolo() const noexcept { return solo.load(std::memory_order_relaxed); }

        // DM and PFL are mutually exclusive — setting one clears the other
        void setDirectMonitor(bool dm) noexcept;
        bool getDirectMonitor() const noexcept { return directMonitor.load(std::memory_order_relaxed); }

        void setPfl(bool enable) noexcept;
        bool getPfl() const noexcept { return pfl.load(std::memory_order_relaxed); }

        // After-Fader Listen (additive to monitor bus, D5/BCAST 6)
        void setAfl(bool enable) noexcept { afl.store(enable, std::memory_order_relaxed); }
        bool getAfl() const noexcept { return afl.load(std::memory_order_relaxed); }

        void setHpfEnabled(bool enable) noexcept;
        bool getHpfEnabled() const noexcept { return hpfEnabled.load(std::memory_order_relaxed); }

        void setHpfFrequencyHz(float hz) noexcept;
        float getHpfFrequencyHz() const noexcept { return hpfFreqHz.load(std::memory_order_relaxed); }

        void setHpfSlopeDbPerOct(int slopeDbPerOct) noexcept;
        int getHpfSlopeDbPerOct() const noexcept { return hpfSlopeDbPerOct.load(std::memory_order_relaxed); }

        // Per-channel lip-sync delay (0..500 ms, CREATOR section 7)
        void setDelayMs(float delayMs) noexcept;
        float getDelayMs() const noexcept { return userDelayMs.load(std::memory_order_relaxed); }
        void setDelaySamples(int samples) noexcept;
        int getDelaySamples() const noexcept { return userDelaySamples.load(std::memory_order_relaxed); }

        void setPadEnabled(bool enable) noexcept { padEnabled.store(enable, std::memory_order_relaxed); }
        bool getPadEnabled() const noexcept { return padEnabled.load(std::memory_order_relaxed); }

        void setDisableOutput(bool dis) noexcept { disableOutput.store(dis, std::memory_order_relaxed); }
        bool getDisableOutput() const noexcept { return disableOutput.load(std::memory_order_relaxed); }

        void setPhaseInvert(bool invert) noexcept { phaseInvert.store(invert, std::memory_order_relaxed); }
        bool getPhaseInvert() const noexcept { return phaseInvert.load(std::memory_order_relaxed); }

        void setForceMono(bool mono) noexcept { forceMono.store(mono, std::memory_order_relaxed); }
        bool getForceMono() const noexcept { return forceMono.load(std::memory_order_relaxed); }

        std::string getInputDeviceName() const { return inputDeviceName; }
        void setInputDeviceName(const std::string& name) { inputDeviceName = name; }
        int getInputChannelIndex() const noexcept { return inputChannelIndex; }
        void setInputChannelIndex(int idx) { inputChannelIndex = idx; }

        void setPendingAppCaptureExe(const std::string& exeName);
        std::string getPendingAppCaptureExe() const;

        void setInputSource(std::unique_ptr<AudioInputSource> source);
        AudioInputSource* getInputSource() const noexcept
        {
            auto* h = activeHolder.load(std::memory_order_acquire);
            return (h != nullptr) ? h->source.get() : nullptr;
        }

        template <typename Fn>
        void withInputSource(Fn&& fn) const
        {
            EpochReclaimer::ReaderGuard guard(sourceReclaimer);
            const auto* h = activeHolder.load(std::memory_order_seq_cst);
            fn((h != nullptr) ? h->source.get() : nullptr);
        }

        template <typename Fn>
        void withInputSource(Fn&& fn)
        {
            EpochReclaimer::ReaderGuard guard(sourceReclaimer);
            auto* h = activeHolder.load(std::memory_order_seq_cst);
            fn((h != nullptr) ? h->source.get() : nullptr);
        }

        void reclaimRetiredSources();
        size_t getRetiredSourceCount() const;

        // Plugin delay compensation: extra delay applied right after the plugin
        // rack so this channel lines up with slower (higher-latency) channels.
        void setCompensationDelaySamples(int samples) noexcept
        {
            compensationTarget.store(std::clamp(samples, 0, CompensationDelay::kMaxDelaySamples), std::memory_order_relaxed);
        }
        int getCompensationDelaySamples() const noexcept { return compensationTarget.load(std::memory_order_relaxed); }

        PluginRack& getPluginRack() noexcept { return pluginRack; }
        const PluginRack& getPluginRack() const noexcept { return pluginRack; }

        // Per-channel processing A/B toggle (SPEC_BROADCAST 10, M6-08)
        bool toggleProcessingAb(std::optional<bool> setBankB = std::nullopt);
        bool isProcessingBankB() const noexcept { return processingBankB.load(std::memory_order_relaxed); }

        // RT voice-activity state pushed by M7-02 noise suppression / VAD (BCAST 12, M6-09).
        // -1 = no external NS VAD active (fallback to band-limited detector), 0 = silent, 1 = speech active.
        void setExternalVadState(int state) noexcept
        {
            externalVadState.store((state < 0) ? -1 : ((state > 0) ? 1 : 0), std::memory_order_relaxed);
        }
        bool hasExternalVadOverride() const noexcept { return externalVadState.load(std::memory_order_relaxed) >= 0; }
        bool isExternalVadActive() const noexcept { return externalVadState.load(std::memory_order_relaxed) > 0; }

        // Stage-by-Stage Metering
        // Stage A: Raw Input Pre-Gain (Mandatory for channel input meter)
        MeterValues& getMeterPreGain() noexcept { return meterInputValues; }
        const MeterValues& getMeterPreGain() const noexcept { return meterInputValues; }

        // Stage B: Post-Gain / Pre-VST
        MeterValues& getMeterPostGain() noexcept { return meterPostGainValues; }
        const MeterValues& getMeterPostGain() const noexcept { return meterPostGainValues; }

        // Stage C: Post-VST
        MeterValues& getMeterPostVST() noexcept { return meterPostVSTValues; }
        const MeterValues& getMeterPostVST() const noexcept { return meterPostVSTValues; }

        // Stage D: Post-Fader
        MeterValues& getMeterPostFader() noexcept { return meterValues; }
        const MeterValues& getMeterPostFader() const noexcept { return meterValues; }

        // Legacy / Generic aliases
        MeterValues& getMeterInput() noexcept { return meterInputValues; }
        const MeterValues& getMeterInput() const noexcept { return meterInputValues; }

        MeterValues& getMeterValues() noexcept { return meterValues; }
        const MeterValues& getMeterValues() const noexcept { return meterValues; }

        const MeterValues& getMeter(MeterStage stage) const noexcept;
        MeterValues& getMeter(MeterStage stage) noexcept;

        // Per-channel BS.1770-5 / EBU R128 loudness meter (BCAST 3.2: main mic CH 1 on by default, others on demand).
        LoudnessMeter& getLoudnessMeter() noexcept { return loudnessMeter; }
        const LoudnessMeter& getLoudnessMeter() const noexcept { return loudnessMeter; }
        void setLoudnessEnabled(bool enabled) noexcept { loudnessEnabled.store(enabled, std::memory_order_relaxed); }
        bool isLoudnessEnabled() const noexcept { return loudnessEnabled.load(std::memory_order_relaxed); }
        void setLoudnessTargetLufs(float targetLufs) noexcept { loudnessTargetLufs.store(std::clamp(targetLufs, -36.0f, -6.0f), std::memory_order_relaxed); }
        float getLoudnessTargetLufs() const noexcept { return loudnessTargetLufs.load(std::memory_order_relaxed); }

        // Meter ballistics mode (global + per-channel override, BCAST 4.3).
        void setGlobalMeterMode(MeterMode mode) noexcept
        {
            meterInputProc.setGlobalMode(mode);
            meterPostGainProc.setGlobalMode(mode);
            meterPostVSTProc.setGlobalMode(mode);
            meterProcessor.setGlobalMode(mode);
        }
        void setMeterModeOverride(int modeOrInherit) noexcept
        {
            meterInputProc.setModeOverride(modeOrInherit);
            meterPostGainProc.setModeOverride(modeOrInherit);
            meterPostVSTProc.setModeOverride(modeOrInherit);
            meterProcessor.setModeOverride(modeOrInherit);
        }
        int getMeterModeOverride() const noexcept { return meterInputProc.getModeOverride(); }
        MeterMode getEffectiveMeterMode() const noexcept { return meterInputProc.getEffectiveMode(); }
        void setVuReferenceDb(float refDbfs) noexcept
        {
            meterInputProc.setVuReferenceDb(refDbfs);
            meterPostGainProc.setVuReferenceDb(refDbfs);
            meterPostVSTProc.setVuReferenceDb(refDbfs);
            meterProcessor.setVuReferenceDb(refDbfs);
        }

        // Mix-minus (N-1) & broadcast role configuration (SPEC_BROADCAST 5, M6-03).
        void setGuest(bool g) noexcept { guestRole.store(g, std::memory_order_relaxed); }
        bool isGuest() const noexcept { return guestRole.load(std::memory_order_relaxed); }
        void setMusic(bool m) noexcept { musicRole.store(m, std::memory_order_relaxed); }
        bool isMusic() const noexcept { return musicRole.load(std::memory_order_relaxed); }
        void setMixMinusExcludeMusic(bool ex) noexcept { mixMinusExcludeMusic.store(ex, std::memory_order_relaxed); }
        bool getMixMinusExcludeMusic() const noexcept { return mixMinusExcludeMusic.load(std::memory_order_relaxed); }
        void setMixMinusSourceKind(int kind) noexcept { mixMinusSourceKind.store(std::clamp(kind, 0, 2), std::memory_order_relaxed); }
        int getMixMinusSourceKind() const noexcept { return mixMinusSourceKind.load(std::memory_order_relaxed); }
        void setMixMinusSourceIndex(int idx) noexcept { mixMinusSourceIndex.store(std::clamp(idx, 0, 15), std::memory_order_relaxed); }
        int getMixMinusSourceIndex() const noexcept { return mixMinusSourceIndex.load(std::memory_order_relaxed); }
        void setMixMinusOutputIndex(int outIdx) noexcept { mixMinusOutputIndex.store(std::clamp(outIdx, -1, 7), std::memory_order_relaxed); }
        int getMixMinusOutputIndex() const noexcept { return mixMinusOutputIndex.load(std::memory_order_relaxed); }
        void setMixMinusLevelDb(float db) noexcept { mixMinusLevelDb.store(std::clamp(db, MIN_FADER_DB, MAX_FADER_DB), std::memory_order_relaxed); }
        float getMixMinusLevelDb() const noexcept { return mixMinusLevelDb.load(std::memory_order_relaxed); }
        void setMixMinusMute(bool m) noexcept { mixMinusMute.store(m, std::memory_order_relaxed); }
        bool getMixMinusMute() const noexcept { return mixMinusMute.load(std::memory_order_relaxed); }
        void setMixMinusTalkbackEnabled(bool en) noexcept { mixMinusTalkbackEnabled.store(en, std::memory_order_relaxed); }
        bool getMixMinusTalkbackEnabled() const noexcept { return mixMinusTalkbackEnabled.load(std::memory_order_relaxed); }

        // Returns true if any channel metering stage (A..D) has latched a clip.
        bool hasAnyStageClipped() const noexcept
        {
            return meterInputValues.clipped.load(std::memory_order_relaxed)
                || meterPostGainValues.clipped.load(std::memory_order_relaxed)
                || meterPostVSTValues.clipped.load(std::memory_order_relaxed)
                || meterValues.clipped.load(std::memory_order_relaxed);
        }

        // Clears the clip latch on all channel metering stages (A..D).
        void resetAllStageClips() noexcept
        {
            meterInputValues.resetClip();
            meterPostGainValues.resetClip();
            meterPostVSTValues.resetClip();
            meterValues.resetClip();
        }

        // Audio thread: scale the post-fader output (program and DM taps) by a
        // linear ramp g0 -> g1 across the block. Used by the auto-ducker.
        void applyOutputGainRamp(float g0, float g1, int numSamples) noexcept;

        // Buffers
        const juce::AudioBuffer<float>& getPostGainBuffer() const noexcept { return postGainBuffer; } // Post-gain, pre-HPF/VST
        const juce::AudioBuffer<float>& getOutputBuffer() const noexcept { return channelBuffer; }
        const juce::AudioBuffer<float>& getPflBuffer() const noexcept { return pflBuffer; }   // Post-VST, pre-fader
        const juce::AudioBuffer<float>& getDmBuffer() const noexcept { return dmBuffer; }     // Post-fader

    private:
        ChannelID channelID;
        std::string name;
        std::string inputDeviceName{"None"};
        std::string pendingAppCaptureExe;
        int inputChannelIndex{-1};

        std::atomic<float> gainDb{0.0f};
        std::atomic<float> faderDb{0.0f};
        std::atomic<float> vcaOffsetDb{0.0f};
        std::atomic<bool>  vcaMuted{false};
        std::atomic<float> pan{0.0f};
        std::atomic<bool> mute{false};
        std::atomic<bool> solo{false};
        std::atomic<bool> directMonitor{false};
        std::atomic<bool> pfl{false};
        std::atomic<bool> afl{false};
        std::atomic<bool> disableOutput{false};
        std::atomic<bool> phaseInvert{false};
        std::atomic<bool> forceMono{false};
        std::atomic<bool> hpfEnabled{false};
        std::atomic<float> hpfFreqHz{80.0f};
        std::atomic<int> hpfSlopeDbPerOct{12};
        std::atomic<bool> padEnabled{false};

        GainProcessor gainProcessor;
        GainProcessor faderProcessor;
        AtomicRampTarget gainRampTarget;
        AtomicRampTarget faderRampTarget;
        uint32_t lastGainRampGen{0};
        uint32_t lastFaderRampGen{0};
        float lastAppliedVcaDb{0.0f};
        PanProcessor panProcessor;
        BiquadFilter hpfFilter;
        LinearSwitchRamp padRamp;
        LinearSwitchRamp polarityRamp;
        LinearSwitchRamp monoRamp;
        LinearSwitchRamp hpfMixRamp;
        LinearSwitchRamp muteRamp;
        juce::AudioBuffer<float> hpfDryBuffer;

        // Stage Processors
        MeterProcessor meterInputProc;    // Stage A: Raw Input
        MeterProcessor meterPostGainProc; // Stage B: Post-Gain
        MeterProcessor meterPostVSTProc;  // Stage C: Post-VST
        MeterProcessor meterProcessor;    // Stage D: Post-Fader

        MeterValues meterInputValues;
        MeterValues meterPostGainValues;
        MeterValues meterPostVSTValues;
        MeterValues meterValues; // Post-Fader
        LoudnessMeter loudnessMeter;
        std::atomic<bool> loudnessEnabled{false};
        std::atomic<float> loudnessTargetLufs{-16.0f};

        std::atomic<bool> guestRole{false};
        std::atomic<bool> musicRole{false};
        std::atomic<bool> mixMinusExcludeMusic{false};
        std::atomic<int>  mixMinusSourceKind{0};   // 0 = Master, 1 = Aux, 2 = Group
        std::atomic<int>  mixMinusSourceIndex{0};  // 0-based index when Aux/Group
        std::atomic<int>  mixMinusOutputIndex{-1}; // -1 = none, 0..7 = out.1..out.8
        std::atomic<float> mixMinusLevelDb{0.0f};
        std::atomic<bool> mixMinusMute{false};
        std::atomic<bool> mixMinusTalkbackEnabled{true};

        PluginRack pluginRack;

        struct ChannelProcessingBankState
        {
            bool initialized{false};
            bool hpfEnabled{false};
            float hpfFreqHz{80.0f};
            int hpfSlopeDbPerOct{12};
            bool padEnabled{false};
            bool phaseInvert{false};
            bool forceMono{false};
            float delayMs{0.0f};
            float gainDb{0.0f};
            std::vector<std::pair<PluginInstanceID, juce::MemoryBlock>> pluginStates;
        };
        std::atomic<bool> processingBankB{false};
        std::atomic<int> externalVadState{-1};
        std::mutex processingAbMutex;
        ChannelProcessingBankState abBankA;
        ChannelProcessingBankState abBankB;
        CompensationDelay compensationDelay;
        CompensationDelay channelDelay;
        std::atomic<int> compensationTarget{0};
        std::atomic<float> userDelayMs{0.0f};
        std::atomic<int> userDelaySamples{0};
        std::atomic<bool> userDelaySampleLocked{false};

        struct InputSourceHolder
        {
            std::unique_ptr<AudioInputSource> source;
            uint64_t swapSeq{0};
        };

        std::atomic<InputSourceHolder*> activeHolder{nullptr};
        std::atomic<uint64_t> nextSourceSwapSeq{1};
        mutable EpochReclaimer sourceReclaimer;
        mutable std::mutex sourceControlMutex;
        uint64_t lastRenderedSwapSeq{0};
        LinearSwitchRamp sourceSwapRamp;
        float lastSourceSampleL{0.0f};
        float lastSourceSampleR{0.0f};
        float swapStartSampleL{0.0f};
        float swapStartSampleR{0.0f};
        juce::AudioBuffer<float> channelBuffer;
        juce::AudioBuffer<float> postGainBuffer; // Post-gain tap for recording
        juce::AudioBuffer<float> pflBuffer; // PFL tap: post-VST, pre-fader
        juce::AudioBuffer<float> dmBuffer;  // DM tap: post-fader
        juce::MidiBuffer midiBuffer;

        std::atomic<double> currentSampleRate{48000.0};
        std::atomic<int> currentBlockSize{128};
        std::atomic<bool> isPrepared{false};
    };
} // namespace dsd
