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

namespace dsd::control
{
    class CommandDispatcher
    {
    public:
        // engine must outlive this dispatcher.
        explicit CommandDispatcher(AudioEngine& engine) noexcept;

        // Execute a validated command directly on the caller's thread (network/protocol or test).
        // Returns a DSDCPResponse whose id mirrors command.id.
        DSDCPResponse execute(const DSDCPCommand& command, uint32_t clientId = 0, uint64_t sequence = 0);

    private:
        AudioEngine& engine_;

        // --- Channel command handlers ---
        DSDCPResponse doChannelMute   (const DSDCPCommand& cmd);
        DSDCPResponse doChannelGain   (const DSDCPCommand& cmd);
        DSDCPResponse doChannelFader  (const DSDCPCommand& cmd);
        DSDCPResponse doChannelPan    (const DSDCPCommand& cmd);
        DSDCPResponse doChannelPfl    (const DSDCPCommand& cmd);
        DSDCPResponse doChannelDm     (const DSDCPCommand& cmd);
        DSDCPResponse doChannelSolo   (const DSDCPCommand& cmd);
        DSDCPResponse doChannelOn     (const DSDCPCommand& cmd);
        DSDCPResponse doChannelPhase  (const DSDCPCommand& cmd);
        DSDCPResponse doChannelMono   (const DSDCPCommand& cmd);
        DSDCPResponse doChannelHpf    (const DSDCPCommand& cmd);
        DSDCPResponse doChannelPad    (const DSDCPCommand& cmd);
        DSDCPResponse doChannelName   (const DSDCPCommand& cmd);

        // --- Output command handlers ---
        DSDCPResponse doOutputMute    (const DSDCPCommand& cmd);
        DSDCPResponse doOutputFader   (const DSDCPCommand& cmd);
        DSDCPResponse doOutputMonitor (const DSDCPCommand& cmd);
        DSDCPResponse doOutputName    (const DSDCPCommand& cmd);

        // --- Route command handlers ---
        DSDCPResponse doRouteEnable   (const DSDCPCommand& cmd);
        DSDCPResponse doRouteGain     (const DSDCPCommand& cmd);
        DSDCPResponse doRoutePan      (const DSDCPCommand& cmd);

        // --- Utility ---
        DSDCPResponse doSyncRequest   (const DSDCPCommand& cmd);

        // Helper: enqueue float/bool write via CommandRing (when audio active) or direct atomic ParamStore.
        bool writeNumericParam(const std::optional<std::string>& paramId,
                               float value,
                               uint32_t clientId,
                               uint64_t sequence) noexcept;

        uint32_t activeClientId_{0};
        uint64_t activeSequence_{0};

        // Helper: resolve a channel pointer and return an error response if it
        // is null (index already validated at a higher level, but defensive).
        AudioChannel* resolveChannel(int idx, const juce::String& cmdId,
                                     DSDCPResponse& outErr);

        OutputBus*    resolveOutput  (int idx, const juce::String& cmdId,
                                     DSDCPResponse& outErr);
    };

} // namespace dsd::control
