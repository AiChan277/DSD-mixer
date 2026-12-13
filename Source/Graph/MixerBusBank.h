#pragma once

#include "Audio/AudioTypes.h"
#include "Channel/ChannelManager.h"
#include "DSP/BroadcastDelay.h"
#include "DSP/GainProcessor.h"
#include "DSP/LinearSwitchRamp.h"
#include "DSP/LoudnessMeter.h"
#include "DSP/MeterProcessor.h"
#include "DSP/TruePeakLimiter.h"
#include "Graph/GraphTypes.h"
#include "Output/OutputManager.h"
#include "Plugin/PluginRack.h"
#include "Routing/RoutingEngine.h"
#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace dsd
{
    struct BusSendRampState
    {
        float appliedGainL{0.0f};
        float appliedGainR{0.0f};
        bool activeLastBlock{false};
        bool preFaderLastBlock{false};
        LinearSwitchRamp onOffRamp;
        LinearSwitchRamp preMuteRamp;

        void prepare(double sampleRate) noexcept
        {
            appliedGainL = 0.0f;
            appliedGainR = 0.0f;
            activeLastBlock = false;
            preFaderLastBlock = false;
            onOffRamp.prepare(sampleRate, LinearSwitchRamp::kDefaultRampSec);
            onOffRamp.reset(1.0f);
            preMuteRamp.prepare(sampleRate, LinearSwitchRamp::kDefaultRampSec);
            preMuteRamp.reset(1.0f);
        }
    };

    class MixBusNode
    {
    public:
        MixBusNode(NodeType busType, int busIndex, const std::string& busName,
                   bool withRack, bool withLimiter, bool withLoudness,
                   bool withBroadcastDelay = false);
        ~MixBusNode() = default;

        void prepare(double sampleRate, int maxBlockSize);
        void releaseResources();
        void clearBuffer(int numSamples) noexcept;
        void accumulateBuffer(const juce::AudioBuffer<float>& src, int numSamples) noexcept;
        void accumulateRampedSend(const juce::AudioBuffer<float>& src,
                                  const RouteMatrixCell& cell,
                                  BusSendRampState& ramp,
                                  bool sourceOn,
                                  bool preMuted,
                                  int numSamples) noexcept;
        void processBlock(int numSamples);

        NodeType getType() const noexcept { return type; }
        int getIndex() const noexcept { return index; }
        const std::string& getName() const noexcept { return name; }
        void setName(const std::string& n) { name = n; }

        void setFaderDb(float db) noexcept;
        void setFaderDbWithRamp(float db, float rampMs, bool rampInDbDomain = false) noexcept;
        float getFaderDb() const noexcept { return faderDb.load(std::memory_order_relaxed); }

        void setVcaOffsetDb(float db) noexcept { vcaOffsetDb.store(db, std::memory_order_relaxed); }
        float getVcaOffsetDb() const noexcept { return vcaOffsetDb.load(std::memory_order_relaxed); }
        void setVcaMuted(bool m) noexcept { vcaMuted.store(m, std::memory_order_relaxed); }
        bool isVcaMuted() const noexcept { return vcaMuted.load(std::memory_order_relaxed); }

        void setMute(bool m) noexcept { mute.store(m, std::memory_order_relaxed); }
        bool getMute() const noexcept { return mute.load(std::memory_order_relaxed); }

        PluginRack& getPluginRack() noexcept { return pluginRack; }
        const PluginRack& getPluginRack() const noexcept { return pluginRack; }
        TruePeakLimiter& getLimiter() noexcept { return limiter; }
        const TruePeakLimiter& getLimiter() const noexcept { return limiter; }
        LoudnessMeter& getLoudnessMeter() noexcept { return loudness; }
        const LoudnessMeter& getLoudnessMeter() const noexcept { return loudness; }
        void setLoudnessTargetLufs(float targetLufs) noexcept { loudnessTargetLufs.store(std::clamp(targetLufs, -36.0f, -6.0f), std::memory_order_relaxed); }
        float getLoudnessTargetLufs() const noexcept { return loudnessTargetLufs.load(std::memory_order_relaxed); }
        MeterValues& getMeterValues() noexcept { return meterValues; }
        const MeterValues& getMeterValues() const noexcept { return meterValues; }
        MeterProcessor& getMeterProcessor() noexcept { return meterProcessor; }
        const MeterProcessor& getMeterProcessor() const noexcept { return meterProcessor; }
        void setGlobalMeterMode(MeterMode mode) noexcept { meterProcessor.setGlobalMode(mode); }
        void setMeterModeOverride(int modeOrInherit) noexcept { meterProcessor.setModeOverride(modeOrInherit); }
        int getMeterModeOverride() const noexcept { return meterProcessor.getModeOverride(); }
        MeterMode getEffectiveMeterMode() const noexcept { return meterProcessor.getEffectiveMode(); }
        void setVuReferenceDb(float refDbfs) noexcept { meterProcessor.setVuReferenceDb(refDbfs); }

        bool hasPluginRackEnabled() const noexcept { return useRack; }
        bool hasLimiterEnabled() const noexcept { return useLimiter; }
        bool hasLoudnessEnabled() const noexcept { return useLoudness; }
        bool hasBroadcastDelayEnabled() const noexcept { return useDelay; }

        BroadcastDelay& getBroadcastDelay() noexcept { return broadcastDelay; }
        const BroadcastDelay& getBroadcastDelay() const noexcept { return broadcastDelay; }

        juce::AudioBuffer<float>& getBuffer() noexcept { return busBuffer; }
        const juce::AudioBuffer<float>& getBuffer() const noexcept { return busBuffer; }
        const juce::AudioBuffer<float>& getPreDelayBuffer() const noexcept { return useDelay ? preDelayBuffer : busBuffer; }
        const juce::AudioBuffer<float>& getMonitorTapBuffer() const noexcept { return useDelay ? preDelayBuffer : busBuffer; }

    private:
        NodeType type;
        int index;
        std::string name;
        bool useRack{false};
        bool useLimiter{false};
        bool useLoudness{false};
        bool useDelay{false};

        std::atomic<float> faderDb{0.0f};
        std::atomic<float> vcaOffsetDb{0.0f};
        std::atomic<bool>  vcaMuted{false};
        std::atomic<bool>  mute{false};

        GainProcessor faderProcessor;
        AtomicRampTarget faderRampTarget;
        uint32_t lastFaderRampGen{0};
        float lastAppliedVcaDb{0.0f};
        LinearSwitchRamp muteRamp;
        PluginRack pluginRack;
        TruePeakLimiter limiter;
        LoudnessMeter loudness;
        BroadcastDelay broadcastDelay;
        std::atomic<float> loudnessTargetLufs{-14.0f};
        MeterProcessor meterProcessor;
        MeterValues meterValues;
        juce::MidiBuffer midiBuffer;
        juce::AudioBuffer<float> busBuffer;
        juce::AudioBuffer<float> preDelayBuffer;
        int preparedBlockCap{DEFAULT_BUFFER_SIZE};
    };

    class VcaBusNode
    {
    public:
        explicit VcaBusNode(int vcaIndex, const std::string& vcaName = {});

        int getIndex() const noexcept { return index; }
        const std::string& getName() const noexcept { return name; }
        void setName(const std::string& n) { name = n; }

        void setFaderDb(float db) noexcept
        {
            faderDb.store(std::clamp(db, MIN_FADER_DB, MAX_FADER_DB), std::memory_order_relaxed);
        }
        float getFaderDb() const noexcept { return faderDb.load(std::memory_order_relaxed); }

        void setMute(bool m) noexcept { mute.store(m, std::memory_order_relaxed); }
        bool getMute() const noexcept { return mute.load(std::memory_order_relaxed); }

        void setChannelMemberMask(uint64_t mask) noexcept { memberChannelMask.store(mask, std::memory_order_relaxed); }
        uint64_t getChannelMemberMask() const noexcept { return memberChannelMask.load(std::memory_order_relaxed); }
        void setChannelMember(int chIdx, bool assigned) noexcept;
        bool isChannelMember(int chIdx) const noexcept;

        void setGroupMemberMask(uint32_t mask) noexcept { memberGroupMask.store(mask, std::memory_order_relaxed); }
        uint32_t getGroupMemberMask() const noexcept { return memberGroupMask.load(std::memory_order_relaxed); }
        void setGroupMember(int grpIdx, bool assigned) noexcept;
        bool isGroupMember(int grpIdx) const noexcept;

    private:
        int index{0};
        std::string name;
        std::atomic<float> faderDb{0.0f};
        std::atomic<bool>  mute{false};
        std::atomic<uint64_t> memberChannelMask{0};
        std::atomic<uint32_t> memberGroupMask{0};
    };

    class MonitorBusNode
    {
    public:
        enum class SourceKind : int
        {
            Master   = 0,
            Matrix   = 1,
            Aux      = 2,
            External = 3
        };

        explicit MonitorBusNode(int monitorIndex = 0);

        void prepare(double sampleRate, int maxBlockSize);
        void releaseResources();
        void processMonitor(const MixBusNode* selectedBus,
                            const ChannelManager& channels,
                            const juce::AudioBuffer<float>* externalInputBuf,
                            const juce::AudioBuffer<float>* oscBuffer,
                            bool oscToMonitor,
                            bool talkbackDimActive,
                            bool sipEnabled,
                            int numSamples,
                            bool alarmBeepActive = false);

        void setSourceKind(SourceKind kind) noexcept { sourceKind.store(static_cast<int>(kind), std::memory_order_relaxed); }
        SourceKind getSourceKind() const noexcept { return static_cast<SourceKind>(sourceKind.load(std::memory_order_relaxed)); }

        void setSourceIndex(int idx) noexcept { sourceIndex.store(std::max(0, idx), std::memory_order_relaxed); }
        int getSourceIndex() const noexcept { return sourceIndex.load(std::memory_order_relaxed); }

        void setExternalInputPair(int pairIdx) noexcept { extInputPair.store(std::clamp(pairIdx, 0, 15), std::memory_order_relaxed); }
        int getExternalInputPair() const noexcept { return extInputPair.load(std::memory_order_relaxed); }

        void setPflDimEnabled(bool en) noexcept { pflDimEnabled.store(en, std::memory_order_relaxed); }
        bool getPflDimEnabled() const noexcept { return pflDimEnabled.load(std::memory_order_relaxed); }

        TruePeakLimiter& getLimiter() noexcept { return hpLimiter; }
        const TruePeakLimiter& getLimiter() const noexcept { return hpLimiter; }

        void setLevelDb(float db) noexcept { setLevelDbWithRamp(db, -1.0f, false); }
        void setLevelDbWithRamp(float db, float rampMs, bool rampInDbDomain = false) noexcept
        {
            const float clamped = std::clamp(db, MIN_FADER_DB, MAX_FADER_DB);
            levelDb.store(clamped, std::memory_order_relaxed);
            levelRampTarget.store(clamped, rampMs, rampInDbDomain);
        }
        float getLevelDb() const noexcept { return levelDb.load(std::memory_order_relaxed); }

        void setDimEnabled(bool d) noexcept { dimEnabled.store(d, std::memory_order_relaxed); }
        bool getDimEnabled() const noexcept { return dimEnabled.load(std::memory_order_relaxed); }

        void setDimDb(float db) noexcept { dimDb.store(std::clamp(db, -40.0f, 0.0f), std::memory_order_relaxed); }
        float getDimDb() const noexcept { return dimDb.load(std::memory_order_relaxed); }

        void setMute(bool m) noexcept { mute.store(m, std::memory_order_relaxed); }
        bool getMute() const noexcept { return mute.load(std::memory_order_relaxed); }

        void setMono(bool m) noexcept { mono.store(m, std::memory_order_relaxed); }
        bool getMono() const noexcept { return mono.load(std::memory_order_relaxed); }

        void setPhaseCheck(bool p) noexcept { phaseCheck.store(p, std::memory_order_relaxed); }
        bool getPhaseCheck() const noexcept { return phaseCheck.load(std::memory_order_relaxed); }

        void setPflLevelDb(float db) noexcept { pflLevelDb.store(std::clamp(db, MIN_FADER_DB, MAX_FADER_DB), std::memory_order_relaxed); }
        float getPflLevelDb() const noexcept { return pflLevelDb.load(std::memory_order_relaxed); }

        void setTargetOutputIndex(int outIdx) noexcept { targetOutputIndex.store(outIdx, std::memory_order_relaxed); }
        int getTargetOutputIndex() const noexcept { return targetOutputIndex.load(std::memory_order_relaxed); }

        const juce::AudioBuffer<float>& getBuffer() const noexcept { return busBuffer; }
        juce::AudioBuffer<float>& getBuffer() noexcept { return busBuffer; }
        const MeterValues& getMeterValues() const noexcept { return meterValues; }
        MeterValues& getMeterValues() noexcept { return meterValues; }
        MeterProcessor& getMeterProcessor() noexcept { return meterProcessor; }
        const MeterProcessor& getMeterProcessor() const noexcept { return meterProcessor; }
        void setGlobalMeterMode(MeterMode mode) noexcept { meterProcessor.setGlobalMode(mode); }
        void setMeterModeOverride(int modeOrInherit) noexcept { meterProcessor.setModeOverride(modeOrInherit); }
        int getMeterModeOverride() const noexcept { return meterProcessor.getModeOverride(); }
        MeterMode getEffectiveMeterMode() const noexcept { return meterProcessor.getEffectiveMode(); }
        void setVuReferenceDb(float refDbfs) noexcept { meterProcessor.setVuReferenceDb(refDbfs); }

    private:
        std::atomic<int> index{0};
        std::atomic<int> sourceKind{0};
        std::atomic<int> sourceIndex{0};
        std::atomic<int> extInputPair{0};
        std::atomic<bool> pflDimEnabled{false};
        std::atomic<float> levelDb{0.0f};
        std::atomic<bool> dimEnabled{false};
        std::atomic<float> dimDb{-20.0f};
        std::atomic<bool> mute{false};
        std::atomic<bool> mono{false};
        std::atomic<bool> phaseCheck{false};
        std::atomic<float> pflLevelDb{0.0f};
        std::atomic<int> targetOutputIndex{-1};

        GainProcessor levelProcessor;
        AtomicRampTarget levelRampTarget;
        uint32_t lastLevelRampGen{0};
        bool lastDimEnabled{false};
        float lastDimDb{-20.0f};
        LinearSwitchRamp muteRamp;
        LinearSwitchRamp monoRamp;
        LinearSwitchRamp phaseRamp;
        TruePeakLimiter hpLimiter;
        MeterProcessor meterProcessor;
        MeterValues meterValues;
        double sampleRateHz{DEFAULT_SAMPLE_RATE};
        int64_t beepSamplePos{0};
        double beepPhase{0.0};
        juce::AudioBuffer<float> busBuffer;
        int preparedBlockCap{DEFAULT_BUFFER_SIZE};
    };

    // Per-guest N-1 mix-minus bus node (SPEC_BROADCAST 5, M6-03).
    // Preallocated and lock-free on the audio thread (AGENTS R-04).
    class MixMinusNode
    {
    public:
        void prepare(double sampleRate, int maxBlockSize)
        {
            const double safeRate = (sampleRate > 0.0) ? sampleRate : DEFAULT_SAMPLE_RATE;
            const int safeBlock = std::max(512, maxBlockSize);
            preparedBlockCap = safeBlock;
            busBuffer.setSize(2, safeBlock, false, true, true);
            busBuffer.clear();
            levelProcessor.prepare(safeRate);
            levelProcessor.reset(GainProcessor::dbToLinear(0.0f));
            muteRamp.prepare(safeRate, LinearSwitchRamp::kDefaultRampSec);
            muteRamp.reset(1.0f);
            targetOutputIndex.store(-1, std::memory_order_relaxed);
            active.store(false, std::memory_order_relaxed);
        }

        void releaseResources()
        {
            busBuffer.setSize(0, 0);
            preparedBlockCap = 0;
            active.store(false, std::memory_order_relaxed);
        }

        int getPreparedBlockCapacity() const noexcept { return preparedBlockCap; }

        void setTargetOutputIndex(int outIdx) noexcept { targetOutputIndex.store(outIdx, std::memory_order_relaxed); }
        int getTargetOutputIndex() const noexcept { return targetOutputIndex.load(std::memory_order_relaxed); }

        void setActive(bool a) noexcept { active.store(a, std::memory_order_relaxed); }
        bool isActive() const noexcept { return active.load(std::memory_order_relaxed); }

        void clearBuffer(int numSamples) noexcept
        {
            const int safeN = std::min(numSamples, busBuffer.getNumSamples());
            if (safeN > 0)
                busBuffer.clear(0, safeN);
        }

        void accumulateScaled(const juce::AudioBuffer<float>& src, float gainL, float gainR, int numSamples) noexcept
        {
            const int safeN = std::min({ numSamples, busBuffer.getNumSamples(), src.getNumSamples() });
            if (safeN <= 0)
                return;
            if (src.getNumChannels() >= 2)
            {
                if (gainL != 0.0f)
                    busBuffer.addFrom(0, 0, src, 0, 0, safeN, gainL);
                if (gainR != 0.0f)
                    busBuffer.addFrom(1, 0, src, 1, 0, safeN, gainR);
            }
            else if (src.getNumChannels() == 1)
            {
                if (gainL != 0.0f)
                    busBuffer.addFrom(0, 0, src, 0, 0, safeN, gainL);
                if (gainR != 0.0f)
                    busBuffer.addFrom(1, 0, src, 0, 0, safeN, gainR);
            }
        }

        void applyReturnGainAndMute(int numSamples, float levelDb, bool muted) noexcept
        {
            const int safeN = std::min(numSamples, busBuffer.getNumSamples());
            if (safeN <= 0)
                return;
            levelProcessor.setTargetGainDb(std::clamp(levelDb, MIN_FADER_DB, MAX_FADER_DB));
            levelProcessor.processBlock(busBuffer.getArrayOfWritePointers(), 2, safeN);

            muteRamp.setTarget(muted ? 0.0f : 1.0f);
            float* dL = busBuffer.getWritePointer(0);
            float* dR = busBuffer.getWritePointer(1);
            if (muteRamp.isRamping())
            {
                for (int i = 0; i < safeN; ++i)
                {
                    const float g = muteRamp.nextSample();
                    dL[i] *= g;
                    dR[i] *= g;
                }
            }
            else if (muteRamp.getCurrent() <= 0.0f)
            {
                busBuffer.clear(0, safeN);
            }
        }

        const juce::AudioBuffer<float>& getBuffer() const noexcept { return busBuffer; }
        juce::AudioBuffer<float>& getBuffer() noexcept { return busBuffer; }

    private:
        GainProcessor levelProcessor;
        LinearSwitchRamp muteRamp;
        juce::AudioBuffer<float> busBuffer;
        int preparedBlockCap{DEFAULT_BUFFER_SIZE};
        std::atomic<int> targetOutputIndex{-1};
        std::atomic<bool> active{false};
    };

    // Owns the Graph node buses (Group, VCA, Aux, Master, Matrix, Monitor) and
    // cross-bus send state with preallocated RT-safe storage (ARCH 5.1, BCAST 2).
    class MixerBusBank
    {
    public:
        static constexpr int kMaxChannels = 64;
        static constexpr int kMaxGroups   = 8;
        static constexpr int kMaxAux      = 16;
        static constexpr int kMaxVcas     = 8;
        static constexpr int kMaxMasters  = 2;
        static constexpr int kMaxMatrices = 16;

        MixerBusBank();
        ~MixerBusBank() = default;

        void initializeSizes(int numGroups   = DEFAULT_GROUPS_V2,
                             int numAux      = DEFAULT_AUX_V2,
                             int numVcas     = DEFAULT_VCAS_V2,
                             int numMasters  = DEFAULT_MASTERS_V2,
                             int numMatrices = DEFAULT_MATRICES_V2,
                             int numMonitors = DEFAULT_MONITORS_V2);

        void prepare(double sampleRate, int maxBlockSize);
        void releaseResources();

        int getNumGroups()   const noexcept { return static_cast<int>(groups.size()); }
        int getNumAux()      const noexcept { return static_cast<int>(auxes.size()); }
        int getNumVcas()     const noexcept { return static_cast<int>(vcas.size()); }
        int getNumMasters()  const noexcept { return static_cast<int>(masters.size()); }
        int getNumMatrices() const noexcept { return static_cast<int>(matrices.size()); }
        int getNumMonitors() const noexcept { return static_cast<int>(monitors.size()); }

        MixBusNode*     getGroup(int i)   noexcept;
        const MixBusNode* getGroup(int i) const noexcept;
        MixBusNode*     getAux(int i)     noexcept;
        const MixBusNode* getAux(int i)   const noexcept;
        VcaBusNode*     getVca(int i)     noexcept;
        const VcaBusNode* getVca(int i)   const noexcept;
        MixBusNode*     getMaster(int i = 0)  noexcept;
        const MixBusNode* getMaster(int i = 0) const noexcept;
        MixBusNode*     getMatrix(int i)  noexcept;
        const MixBusNode* getMatrix(int i) const noexcept;
        MonitorBusNode* getMonitor(int i = 0) noexcept;
        const MonitorBusNode* getMonitor(int i = 0) const noexcept;

        // Channel -> Group / Master / Aux routing accessors
        void setChannelGroupAssign(int chIdx, int grpIdx, bool assigned) noexcept;
        bool isChannelInGroup(int chIdx, int grpIdx) const noexcept;
        void setChannelMasterAssign(int chIdx, bool assigned) noexcept;
        bool isChannelToMaster(int chIdx) const noexcept;

        void setGroupMasterAssign(int grpIdx, bool assigned) noexcept;
        bool isGroupToMaster(int grpIdx) const noexcept;

        RouteMatrixCell* getChannelAuxSend(int chIdx, int auxIdx) noexcept;
        const RouteMatrixCell* getChannelAuxSend(int chIdx, int auxIdx) const noexcept;
        RouteMatrixCell* getGroupAuxSend(int grpIdx, int auxIdx) noexcept;
        const RouteMatrixCell* getGroupAuxSend(int grpIdx, int auxIdx) const noexcept;

        // Master / Group / Aux -> Matrix crosspoints
        RouteMatrixCell* getMasterMatrixSend(int mtxIdx) noexcept;
        const RouteMatrixCell* getMasterMatrixSend(int mtxIdx) const noexcept;
        RouteMatrixCell* getGroupMatrixSend(int grpIdx, int mtxIdx) noexcept;
        const RouteMatrixCell* getGroupMatrixSend(int grpIdx, int mtxIdx) const noexcept;
        RouteMatrixCell* getAuxMatrixSend(int auxIdx, int mtxIdx) noexcept;
        const RouteMatrixCell* getAuxMatrixSend(int auxIdx, int mtxIdx) const noexcept;

        // Matrix -> Output bus mapping (-1 if unassigned)
        void setMatrixOutputIndex(int mtxIdx, int outputIdx) noexcept;
        int getMatrixOutputIndex(int mtxIdx) const noexcept;

        // RT stage executors invoked by AudioEngine graph workers
        void applyVcaScalingToMembers(ChannelManager& channels) noexcept;
        void processOscillatorBlock(const ChannelManager& channels, int numSamples) noexcept;
        void processGroupNode(int grpIdx, const ChannelManager& channels, int numSamples) noexcept;
        void processAuxNode(int auxIdx, const ChannelManager& channels, int numSamples) noexcept;
        void processMasterNode(int mstIdx, const ChannelManager& channels, int numSamples) noexcept;
        void processMatrixNode(int mtxIdx, int numSamples) noexcept;
        void processMonitorNode(int monIdx,
                                const ChannelManager& channels,
                                const juce::AudioBuffer<float>* externalInputBuf,
                                bool sipEnabled,
                                int numSamples,
                                bool alarmBeepActive = false) noexcept;
        void processMixMinusNode(int guestChIdx,
                                 const ChannelManager& channels,
                                 const RoutingEngine* routing,
                                 bool useV2Graph,
                                 int numSamples) noexcept;
        void processAllActiveMixMinusNodes(const ChannelManager& channels,
                                           const RoutingEngine* routing,
                                           bool useV2Graph,
                                           int numSamples) noexcept;
        void accumulateMixMinusToOutput(int outIdx, OutputManager& outputs, int numSamples) noexcept;
        void applyBroadcastExtrasToOutput(int outIdx, OutputManager& outputs, const ChannelManager& channels, int numSamples) noexcept;
        const MixMinusNode* getMixMinusNode(int guestChIdx) const noexcept
        {
            return (guestChIdx >= 0 && guestChIdx < kMaxChannels) ? &mixMinusNodes[static_cast<size_t>(guestChIdx)] : nullptr;
        }
        void routeV2ToOutputNode(int outIdx, const ChannelManager& channels, OutputManager& outputs, int numSamples) noexcept;

        // Talkback & Oscillator / Slate configuration (SPEC_BROADCAST 6, M6-04).
        enum class OscillatorMode : int
        {
            Off       = 0,
            Sine      = 1,
            PinkNoise = 2,
            Slate     = 3
        };

        void setTalkbackEnabled(bool on) noexcept { talkbackOn.store(on, std::memory_order_relaxed); }
        bool isTalkbackEnabled() const noexcept { return talkbackOn.load(std::memory_order_relaxed); }
        void setTalkbackMomentary(bool mom) noexcept { talkbackMomentary.store(mom, std::memory_order_relaxed); }
        bool isTalkbackMomentary() const noexcept { return talkbackMomentary.load(std::memory_order_relaxed); }
        void setTalkbackMicChannel(int chIdx0) noexcept { talkbackMicCh.store(std::clamp(chIdx0, 0, kMaxChannels - 1), std::memory_order_relaxed); }
        int getTalkbackMicChannel() const noexcept { return talkbackMicCh.load(std::memory_order_relaxed); }
        void setTalkbackLevelDb(float db) noexcept { talkbackLevelDb.store(std::clamp(db, MIN_FADER_DB, MAX_FADER_DB), std::memory_order_relaxed); }
        float getTalkbackLevelDb() const noexcept { return talkbackLevelDb.load(std::memory_order_relaxed); }
        void setTalkbackToGuests(bool en) noexcept { talkbackToGuests.store(en, std::memory_order_relaxed); }
        bool getTalkbackToGuests() const noexcept { return talkbackToGuests.load(std::memory_order_relaxed); }
        void setTalkbackTargetGuestChannel(int chIdx0OrAll) noexcept
        {
            talkbackTargetGuestCh.store(chIdx0OrAll < 0 ? -1 : std::clamp(chIdx0OrAll, 0, kMaxChannels - 1),
                                        std::memory_order_relaxed);
        }
        int getTalkbackTargetGuestChannel() const noexcept { return talkbackTargetGuestCh.load(std::memory_order_relaxed); }
        void setTalkbackToAuxMask(uint32_t mask) noexcept { talkbackToAuxMask.store(mask & 0xFFFFu, std::memory_order_relaxed); }
        uint32_t getTalkbackToAuxMask() const noexcept { return talkbackToAuxMask.load(std::memory_order_relaxed); }
        void setTalkbackToRecord(bool en) noexcept { talkbackToRecord.store(en, std::memory_order_relaxed); }
        bool getTalkbackToRecord() const noexcept { return talkbackToRecord.load(std::memory_order_relaxed); }

        void setOscillatorMode(int modeInt) noexcept;
        int getOscillatorMode() const noexcept { return oscMode.load(std::memory_order_relaxed); }
        void setOscillatorFreqHz(float hz) noexcept { oscFreqHz.store(std::clamp(hz, 20.0f, 20000.0f), std::memory_order_relaxed); }
        float getOscillatorFreqHz() const noexcept { return oscFreqHz.load(std::memory_order_relaxed); }
        void setOscillatorLevelDb(float db) noexcept { oscLevelDb.store(std::clamp(db, MIN_FADER_DB, 0.0f), std::memory_order_relaxed); }
        float getOscillatorLevelDb() const noexcept { return oscLevelDb.load(std::memory_order_relaxed); }
        void setOscillatorDest(int dest) noexcept { oscDest.store(std::clamp(dest, 0, 2), std::memory_order_relaxed); }
        int getOscillatorDest() const noexcept { return oscDest.load(std::memory_order_relaxed); }
        void triggerSlate(double durationSec = 10.0) noexcept;
        bool isSlateActive() const noexcept { return slateSamplesRemaining.load(std::memory_order_relaxed) > 0; }
        int64_t getSlateRemainingSamples() const noexcept { return slateSamplesRemaining.load(std::memory_order_relaxed); }
        const juce::AudioBuffer<float>& getOscillatorBuffer() const noexcept { return oscBuffer; }

    private:
        std::vector<std::unique_ptr<MixBusNode>>     groups;
        std::vector<std::unique_ptr<MixBusNode>>     auxes;
        std::vector<std::unique_ptr<VcaBusNode>>     vcas;
        std::vector<std::unique_ptr<MixBusNode>>     masters;
        std::vector<std::unique_ptr<MixBusNode>>     matrices;
        std::vector<std::unique_ptr<MonitorBusNode>> monitors;

        std::array<std::atomic<uint32_t>, kMaxChannels> channelGroupMask{};
        std::array<std::atomic<bool>, kMaxChannels>     channelMasterAssign{};
        std::array<std::atomic<bool>, kMaxGroups>       groupMasterAssign{};

        std::array<std::array<RouteMatrixCell, kMaxAux>, kMaxChannels> channelAuxSends{};
        std::array<std::array<BusSendRampState, kMaxAux>, kMaxChannels> channelAuxRamps{};

        std::array<std::array<RouteMatrixCell, kMaxAux>, kMaxGroups> groupAuxSends{};
        std::array<std::array<BusSendRampState, kMaxAux>, kMaxGroups> groupAuxRamps{};

        std::array<RouteMatrixCell, kMaxMatrices>  masterMatrixSends{};
        std::array<BusSendRampState, kMaxMatrices> masterMatrixRamps{};

        std::array<std::array<RouteMatrixCell, kMaxMatrices>, kMaxGroups> groupMatrixSends{};
        std::array<std::array<BusSendRampState, kMaxMatrices>, kMaxGroups> groupMatrixRamps{};

        std::array<std::array<RouteMatrixCell, kMaxMatrices>, kMaxAux> auxMatrixSends{};
        std::array<std::array<BusSendRampState, kMaxMatrices>, kMaxAux> auxMatrixRamps{};

        std::array<std::atomic<int>, kMaxMatrices> matrixToOutput{};
        std::array<MixMinusNode, kMaxChannels> mixMinusNodes{};

        std::atomic<bool> talkbackOn{false};
        std::atomic<bool> talkbackMomentary{false};
        std::atomic<int>  talkbackMicCh{0};
        std::atomic<float> talkbackLevelDb{0.0f};
        std::atomic<bool> talkbackToGuests{true};
        std::atomic<int>  talkbackTargetGuestCh{-1};
        std::atomic<uint32_t> talkbackToAuxMask{0};
        std::atomic<bool> talkbackToRecord{false};

        std::atomic<int>   oscMode{0};
        std::atomic<float> oscFreqHz{1000.0f};
        std::atomic<float> oscLevelDb{-18.0f};
        std::atomic<int>   oscDest{0}; // 0=Monitor, 1=Master, 2=AllOutputs
        std::atomic<int64_t> slateSamplesRemaining{0};
        double oscSampleRate{DEFAULT_SAMPLE_RATE};
        double oscPhase{0.0};
        uint64_t oscRng{0xD5D05C1A7EULL};
        double pinkB0{0.0}, pinkB1{0.0}, pinkB2{0.0}, pinkB3{0.0}, pinkB4{0.0}, pinkB5{0.0}, pinkB6{0.0};
        juce::AudioBuffer<float> oscBuffer;
    };
} // namespace dsd
