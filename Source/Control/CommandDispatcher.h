#pragma once

// DSD Control Protocol — Command Dispatcher  (Stage A)
//
// CommandDispatcher is the single entry point for all DSDCP control commands.
// It validates parameters and calls the existing public setters on
// AudioChannel, OutputBus, and RoutingEngine — exactly the same setters the
// desktop UI uses.  No audio-engine internals are touched; no second state
// model is introduced.
//
// Threading: execute() is safe on protocol/network threads (CP-2, B9).
// Numeric writes enqueue into the lock-free CommandRing when an audio callback loop is active
// (applied at the next block boundary without MessageManager), or write ParamStore atomics directly offline.

#include "Control/DSDCPTypes.h"
#include "Audio/AudioEngine.h"
#include <optional>
#include <string>

namespace dsd::control
{
    class CommandDispatcher
    {
    public:
        // engine must outlive this dispatcher.
        explicit CommandDispatcher(AudioEngine& engine) noexcept;

        // Execute a validated command directly on the caller's thread (network/protocol or test).
        // Safe to invoke concurrently from multiple network client threads.
        DSDCPResponse execute(const DSDCPCommand& command,
                              uint32_t clientId = 0,
                              uint64_t sequence = 0,
                              bool waitForAudioAck = true);

    private:
        AudioEngine& engine_;

        // --- v1 Channel command handlers ---
        DSDCPResponse doChannelMute   (const DSDCPCommand& cmd);
        DSDCPResponse doChannelGain   (const DSDCPCommand& cmd);
        DSDCPResponse doChannelFader  (const DSDCPCommand& cmd);
        DSDCPResponse doChannelPan    (const DSDCPCommand& cmd);
        DSDCPResponse doChannelPfl    (const DSDCPCommand& cmd);
        DSDCPResponse doChannelAfl    (const DSDCPCommand& cmd);
        DSDCPResponse doChannelDm     (const DSDCPCommand& cmd);
        DSDCPResponse doChannelSolo   (const DSDCPCommand& cmd);
        DSDCPResponse doChannelOn     (const DSDCPCommand& cmd);
        DSDCPResponse doChannelPhase  (const DSDCPCommand& cmd);
        DSDCPResponse doChannelMono   (const DSDCPCommand& cmd);
        DSDCPResponse doChannelHpf    (const DSDCPCommand& cmd);
        DSDCPResponse doChannelPad    (const DSDCPCommand& cmd);
        DSDCPResponse doChannelName   (const DSDCPCommand& cmd);

        // --- v1 Output command handlers ---
        DSDCPResponse doOutputMute    (const DSDCPCommand& cmd);
        DSDCPResponse doOutputFader   (const DSDCPCommand& cmd);
        DSDCPResponse doOutputMonitor (const DSDCPCommand& cmd);
        DSDCPResponse doOutputName    (const DSDCPCommand& cmd);

        // --- v1 Route command handlers ---
        DSDCPResponse doRouteEnable   (const DSDCPCommand& cmd);
        DSDCPResponse doRouteGain     (const DSDCPCommand& cmd);
        DSDCPResponse doRoutePan      (const DSDCPCommand& cmd);

        // --- Utility ---
        DSDCPResponse doSyncRequest   (const DSDCPCommand& cmd);

        // --- DSDCP v2 command handlers (CTRL 4.4) ---
        DSDCPResponse doParamSet      (const DSDCPCommand& cmd);
        DSDCPResponse doParamSetMany  (const DSDCPCommand& cmd);
        DSDCPResponse doParamGet      (const DSDCPCommand& cmd);
        DSDCPResponse doParamSafe     (const DSDCPCommand& cmd);
        DSDCPResponse doPresetList    (const DSDCPCommand& cmd);
        DSDCPResponse doPresetRecall  (const DSDCPCommand& cmd);
        DSDCPResponse doPresetStore   (const DSDCPCommand& cmd);
        DSDCPResponse doPresetDelete  (const DSDCPCommand& cmd);
        DSDCPResponse doSourceList    (const DSDCPCommand& cmd);
        DSDCPResponse doSourceAssign  (const DSDCPCommand& cmd);
        DSDCPResponse doPluginList    (const DSDCPCommand& cmd);
        DSDCPResponse doPluginBypass  (const DSDCPCommand& cmd);
        DSDCPResponse doPluginParam   (const DSDCPCommand& cmd);
        DSDCPResponse doRouteSet       (const DSDCPCommand& cmd);
        DSDCPResponse doLoudnessReset  (const DSDCPCommand& cmd);
        DSDCPResponse doLoudnessTarget (const DSDCPCommand& cmd);
        DSDCPResponse doLoudnessControl(const DSDCPCommand& cmd);
        DSDCPResponse doLimiterSet     (const DSDCPCommand& cmd);
        DSDCPResponse doMeterModeSet   (const DSDCPCommand& cmd);
        DSDCPResponse doMixMinusSet    (const DSDCPCommand& cmd);
        DSDCPResponse doTalkbackSet    (const DSDCPCommand& cmd);
        DSDCPResponse doMonitorSet     (const DSDCPCommand& cmd);
        DSDCPResponse doOscillatorSet  (const DSDCPCommand& cmd);
        DSDCPResponse doRecStart       (const DSDCPCommand& cmd);
        DSDCPResponse doRecStop        (const DSDCPCommand& cmd);
        DSDCPResponse doRecMarker      (const DSDCPCommand& cmd);
        DSDCPResponse doDelaySet       (const DSDCPCommand& cmd);
        DSDCPResponse doDelayDump      (const DSDCPCommand& cmd);
        DSDCPResponse doDuckRuleSet   (const DSDCPCommand& cmd);
        DSDCPResponse doSurfaceLock   (const DSDCPCommand& cmd);
        DSDCPResponse doHistoryUndo   (const DSDCPCommand& cmd);
        DSDCPResponse doHistoryRedo   (const DSDCPCommand& cmd);
        DSDCPResponse doChannelAb     (const DSDCPCommand& cmd);
        DSDCPResponse doPluginAb      (const DSDCPCommand& cmd);
        DSDCPResponse doSystemInfo    (const DSDCPCommand& cmd);
        DSDCPResponse doNotImplemented(const DSDCPCommand& cmd, const char* owningTask);

        bool isAllowedWhenSurfaceLocked(const DSDCPCommand& cmd) const;

        // Helper: enqueue float/bool write via CommandRing (when audio active) or direct atomic ParamStore.
        bool writeNumericParam(const std::optional<std::string>& paramId,
                               float value,
                               uint32_t clientId,
                               uint64_t sequence,
                               float rampMs = -1.0f,
                               uint64_t* outAckToken = nullptr) noexcept;

        DSDCPResponse enqueueAtomicBatch(const DSDCPCommand& cmd,
                                         struct PresetDefinition& batchDef,
                                         juce::var resultData = {});

        DSDCPResponse finalizeResponse(const DSDCPCommand& cmd,
                                       DSDCPResponse resp,
                                       uint64_t ackToken = 0) const;

        // Thread-local client/sequence context inside execute() to keep concurrent
        // network threads race-free.
        static thread_local uint32_t activeClientId_;
        static thread_local uint64_t activeSequence_;
        static thread_local bool     activeWaitForAudioAck_;

        AudioChannel* resolveChannel(int idx, const juce::String& cmdId, DSDCPResponse& outErr);
        OutputBus*    resolveOutput  (int idx, const juce::String& cmdId, DSDCPResponse& outErr);
    };

} // namespace dsd::control
