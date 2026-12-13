#pragma once

// DSD Control Protocol — Type Definitions
// Version: 1
// Transport: WebSocket (Stage C)  —  this header is transport-independent.
//
// All wire encoding uses juce::var / juce::JSON (same infrastructure as the
// existing SessionManager).  No external networking library is referenced here.

#include <juce_core/juce_core.h>
#include "Audio/AudioTypes.h"   // NUM_CHANNELS_LEVEL1, NUM_OUTPUT_BUSES_LEVEL1, MIN/MAX constants

#include <optional>
#include <string>

namespace dsd::control
{
    // -------------------------------------------------------------------------
    // Protocol constants
    // -------------------------------------------------------------------------

    inline constexpr int  DSDCP_VERSION_V1          = 1;
    inline constexpr int  DSDCP_VERSION_V2          = 2;
    inline constexpr int  DSDCP_VERSION             = DSDCP_VERSION_V1;
    inline constexpr int  DSDCP_DEFAULT_PORT        = 9100;
    inline constexpr int  DSDCP_HEARTBEAT_INTERVAL_MS = 5000;
    inline constexpr int  DSDCP_HEARTBEAT_TIMEOUT_MS  = 15000;
    inline constexpr int  DSDCP_METER_MIN_INTERVAL_MS = 50;
    inline constexpr size_t DSDCP_MAX_MESSAGE_BYTES            = 65536;   // CTRL CP-5 (64 KiB)
    inline constexpr size_t DSDCP_LOCAL_LINK_MAX_MESSAGE_BYTES = 1048576; // CTRL 4.7 (1 MiB)

    // -------------------------------------------------------------------------
    // Message types  (wire: "type" field)
    // -------------------------------------------------------------------------

    enum class MessageType
    {
        Unknown = 0,
        Hello,      // client → server: handshake
        Welcome,    // server → client: handshake response
        Command,    // client → server: control command
        Response,   // server → client: command result
        Event,      // server → client: state-change notification
        Sync,       // server → client: full state snapshot
        Subscribe,  // client → server: event subscription preferences
        Ping,       // either → either: heartbeat
        Pong,       // either → either: heartbeat reply
        Error,      // server → client: protocol-level error
        Goodbye,    // either → either: graceful disconnect
    };

    inline juce::String toString(MessageType t)
    {
        switch (t)
        {
            case MessageType::Hello:     return "hello";
            case MessageType::Welcome:   return "welcome";
            case MessageType::Command:   return "command";
            case MessageType::Response:  return "response";
            case MessageType::Event:     return "event";
            case MessageType::Sync:      return "sync";
            case MessageType::Subscribe: return "subscribe";
            case MessageType::Ping:      return "ping";
            case MessageType::Pong:      return "pong";
            case MessageType::Error:     return "error";
            case MessageType::Goodbye:   return "goodbye";
            default:                     return "unknown";
        }
    }

    inline MessageType messageTypeFromString(const juce::String& s)
    {
        if (s == "hello")     return MessageType::Hello;
        if (s == "welcome")   return MessageType::Welcome;
        if (s == "command")   return MessageType::Command;
        if (s == "response")  return MessageType::Response;
        if (s == "event")     return MessageType::Event;
        if (s == "sync")      return MessageType::Sync;
        if (s == "subscribe") return MessageType::Subscribe;
        if (s == "ping")      return MessageType::Ping;
        if (s == "pong")      return MessageType::Pong;
        if (s == "error")     return MessageType::Error;
        if (s == "goodbye")   return MessageType::Goodbye;
        return MessageType::Unknown;
    }

    // -------------------------------------------------------------------------
    // Error codes
    // -------------------------------------------------------------------------

    enum class ErrorCode : int
    {
        // 4xxx — client errors
        UnknownMethod         = 4000,
        ParameterOutOfRange   = 4001,
        MissingParameter      = 4002,
        InvalidParameterType  = 4003,
        CommandFailed         = 4004,
        NotAuthenticated      = 4010,
        PermissionDenied      = 4011,
        VersionMismatch         = 4020,
        RateLimitExceeded       = 4030,
        UiAlreadyConnected      = 4031,
        ProtocolVersionMismatch = 4032,
        NotFound                = 4040,
        Conflict              = 4090,
        SurfaceLocked         = 4230,
        LockedOut             = 4290,

        // 5xxx — server errors
        InternalError         = 5000,
        NotImplemented        = 5010,
    };

    // -------------------------------------------------------------------------
    // Client roles (CTRL SEC-6)
    enum class ClientRole : uint8_t
    {
        Control = 0, // everything
        Operator,    // presets, mutes, faders; no routing, devices, preset store/delete, or server settings
        View         // read-only telemetry only
    };

    inline juce::String roleToString(ClientRole r)
    {
        switch (r)
        {
            case ClientRole::Control:  return "control";
            case ClientRole::Operator: return "operator";
            case ClientRole::View:     return "view";
            default:                   return "control";
        }
    }

    inline std::optional<ClientRole> roleFromString(const juce::String& s)
    {
        if (s == "control")  return ClientRole::Control;
        if (s == "operator") return ClientRole::Operator;
        if (s == "view")     return ClientRole::View;
        return std::nullopt;
    }

    // Command methods  (wire: "method" field inside a Command message)
    // -------------------------------------------------------------------------

    enum class CommandMethod
    {
        Unknown = 0,

        // Channel controls
        ChannelMute,
        ChannelGain,
        ChannelFader,
        ChannelPan,
        ChannelPfl,
        ChannelAfl,
        ChannelDm,
        ChannelSolo,
        ChannelOn,
        ChannelPhase,
        ChannelMono,
        ChannelHpf,
        ChannelPad,
        ChannelName,

        // Output controls
        OutputMute,
        OutputFader,
        OutputMonitor,
        OutputName,

        // Routing
        RouteEnable,
        RouteGain,
        RoutePan,

        // Utility
        SyncRequest,

        // DSDCP v2 methods (SPEC_CONTROL_PROTOCOLS section 4.4)
        ParamSet,
        ParamSetMany,
        ParamGet,
        ParamSafe,
        PresetList,
        PresetRecall,
        PresetStore,
        PresetDelete,
        SourceList,
        SourceAssign,
        PluginList,
        PluginBypass,
        PluginParam,
        RouteSet,
        LoudnessReset,
        LoudnessTarget,
        LoudnessControl,
        LimiterSet,
        MeterModeSet,
        MixMinusSet,
        DuckRuleSet,
        RecStart,
        RecStop,
        RecMarker,
        DelayDump,
        DelaySet,
        TalkbackSet,
        MonitorSet,
        OscillatorSet,
        SurfaceLock,
        HistoryUndo,
        HistoryRedo,
        ChannelAb,
        PluginAb,
        SystemInfo,
    };

    inline juce::String toString(CommandMethod m)
    {
        switch (m)
        {
            case CommandMethod::ChannelMute:    return "channel.mute";
            case CommandMethod::ChannelGain:    return "channel.gain";
            case CommandMethod::ChannelFader:   return "channel.fader";
            case CommandMethod::ChannelPan:     return "channel.pan";
            case CommandMethod::ChannelPfl:     return "channel.pfl";
            case CommandMethod::ChannelAfl:     return "channel.afl";
            case CommandMethod::ChannelDm:      return "channel.dm";
            case CommandMethod::ChannelSolo:    return "channel.solo";
            case CommandMethod::ChannelOn:      return "channel.on";
            case CommandMethod::ChannelPhase:   return "channel.phase";
            case CommandMethod::ChannelMono:    return "channel.mono";
            case CommandMethod::ChannelHpf:     return "channel.hpf";
            case CommandMethod::ChannelPad:     return "channel.pad";
            case CommandMethod::ChannelName:    return "channel.name";
            case CommandMethod::OutputMute:     return "output.mute";
            case CommandMethod::OutputFader:    return "output.fader";
            case CommandMethod::OutputMonitor:  return "output.monitor";
            case CommandMethod::OutputName:     return "output.name";
            case CommandMethod::RouteEnable:    return "route.enable";
            case CommandMethod::RouteGain:      return "route.gain";
            case CommandMethod::RoutePan:       return "route.pan";
            case CommandMethod::SyncRequest:    return "sync.request";
            case CommandMethod::ParamSet:       return "param.set";
            case CommandMethod::ParamSetMany:   return "param.setMany";
            case CommandMethod::ParamGet:       return "param.get";
            case CommandMethod::ParamSafe:      return "param.safe";
            case CommandMethod::PresetList:     return "preset.list";
            case CommandMethod::PresetRecall:   return "preset.recall";
            case CommandMethod::PresetStore:    return "preset.store";
            case CommandMethod::PresetDelete:   return "preset.delete";
            case CommandMethod::SourceList:     return "source.list";
            case CommandMethod::SourceAssign:   return "source.assign";
            case CommandMethod::PluginList:     return "plugin.list";
            case CommandMethod::PluginBypass:   return "plugin.bypass";
            case CommandMethod::PluginParam:    return "plugin.param";
            case CommandMethod::RouteSet:       return "route.set";
            case CommandMethod::LoudnessReset:   return "loudness.reset";
            case CommandMethod::LoudnessTarget:  return "loudness.target";
            case CommandMethod::LoudnessControl: return "loudness.control";
            case CommandMethod::LimiterSet:      return "limiter.set";
            case CommandMethod::MeterModeSet:    return "meter.mode.set";
            case CommandMethod::MixMinusSet:     return "mixminus.set";
            case CommandMethod::DuckRuleSet:     return "duck.rule.set";
            case CommandMethod::RecStart:       return "rec.start";
            case CommandMethod::RecStop:        return "rec.stop";
            case CommandMethod::RecMarker:      return "rec.marker";
            case CommandMethod::DelayDump:      return "delay.dump";
            case CommandMethod::DelaySet:       return "delay.set";
            case CommandMethod::TalkbackSet:    return "talkback.set";
            case CommandMethod::MonitorSet:     return "monitor.set";
            case CommandMethod::OscillatorSet:  return "oscillator.set";
            case CommandMethod::SurfaceLock:    return "surface.lock";
            case CommandMethod::HistoryUndo:    return "history.undo";
            case CommandMethod::HistoryRedo:    return "history.redo";
            case CommandMethod::ChannelAb:      return "channel.ab";
            case CommandMethod::PluginAb:       return "plugin.ab";
            case CommandMethod::SystemInfo:     return "system.info";
            default:                            return "unknown";
        }
    }

    inline CommandMethod commandMethodFromString(const juce::String& s)
    {
        if (s == "channel.mute")    return CommandMethod::ChannelMute;
        if (s == "channel.gain")    return CommandMethod::ChannelGain;
        if (s == "channel.fader")   return CommandMethod::ChannelFader;
        if (s == "channel.pan")     return CommandMethod::ChannelPan;
        if (s == "channel.pfl")     return CommandMethod::ChannelPfl;
        if (s == "channel.afl")     return CommandMethod::ChannelAfl;
        if (s == "channel.dm")      return CommandMethod::ChannelDm;
        if (s == "channel.solo")    return CommandMethod::ChannelSolo;
        if (s == "channel.on")      return CommandMethod::ChannelOn;
        if (s == "channel.phase")   return CommandMethod::ChannelPhase;
        if (s == "channel.mono")    return CommandMethod::ChannelMono;
        if (s == "channel.hpf")     return CommandMethod::ChannelHpf;
        if (s == "channel.pad")     return CommandMethod::ChannelPad;
        if (s == "channel.name")    return CommandMethod::ChannelName;
        if (s == "output.mute")     return CommandMethod::OutputMute;
        if (s == "output.fader")    return CommandMethod::OutputFader;
        if (s == "output.monitor")  return CommandMethod::OutputMonitor;
        if (s == "output.name")     return CommandMethod::OutputName;
        if (s == "route.enable")    return CommandMethod::RouteEnable;
        if (s == "route.gain")      return CommandMethod::RouteGain;
        if (s == "route.pan")       return CommandMethod::RoutePan;
        if (s == "sync.request")    return CommandMethod::SyncRequest;
        if (s == "param.set")       return CommandMethod::ParamSet;
        if (s == "param.setMany")   return CommandMethod::ParamSetMany;
        if (s == "param.get")       return CommandMethod::ParamGet;
        if (s == "param.safe")      return CommandMethod::ParamSafe;
        if (s == "preset.list")     return CommandMethod::PresetList;
        if (s == "preset.recall")   return CommandMethod::PresetRecall;
        if (s == "preset.store")    return CommandMethod::PresetStore;
        if (s == "preset.delete")   return CommandMethod::PresetDelete;
        if (s == "source.list")     return CommandMethod::SourceList;
        if (s == "source.assign")   return CommandMethod::SourceAssign;
        if (s == "plugin.list")     return CommandMethod::PluginList;
        if (s == "plugin.bypass")   return CommandMethod::PluginBypass;
        if (s == "plugin.param")    return CommandMethod::PluginParam;
        if (s == "route.set")       return CommandMethod::RouteSet;
        if (s == "loudness.reset")   return CommandMethod::LoudnessReset;
        if (s == "loudness.target")  return CommandMethod::LoudnessTarget;
        if (s == "loudness.control") return CommandMethod::LoudnessControl;
        if (s == "limiter.set")     return CommandMethod::LimiterSet;
        if (s == "meter.mode.set")  return CommandMethod::MeterModeSet;
        if (s == "mixminus.set")    return CommandMethod::MixMinusSet;
        if (s == "duck.rule.set")   return CommandMethod::DuckRuleSet;
        if (s == "rec.start")       return CommandMethod::RecStart;
        if (s == "rec.stop")        return CommandMethod::RecStop;
        if (s == "rec.marker")      return CommandMethod::RecMarker;
        if (s == "delay.dump")      return CommandMethod::DelayDump;
        if (s == "delay.set")       return CommandMethod::DelaySet;
        if (s == "talkback.set")    return CommandMethod::TalkbackSet;
        if (s == "monitor.set")     return CommandMethod::MonitorSet;
        if (s == "oscillator.set")  return CommandMethod::OscillatorSet;
        if (s == "surface.lock")    return CommandMethod::SurfaceLock;
        if (s == "history.undo")    return CommandMethod::HistoryUndo;
        if (s == "history.redo")    return CommandMethod::HistoryRedo;
        if (s == "channel.ab")      return CommandMethod::ChannelAb;
        if (s == "plugin.ab")       return CommandMethod::PluginAb;
        if (s == "system.info")     return CommandMethod::SystemInfo;
        return CommandMethod::Unknown;
    }

    // -------------------------------------------------------------------------
    // Core message structures
    // -------------------------------------------------------------------------

    // A validated, parsed command extracted from an inbound JSON message.
    struct DSDCPCommand
    {
        juce::String  id;      // v1 client-supplied correlation ID
        std::optional<juce::int64> seq; // v2 monotonic command sequence
        int protocolVersion { DSDCP_VERSION_V1 };
        CommandMethod method { CommandMethod::Unknown };
        juce::var     params;  // raw params object for method-specific extraction
    };

    // Result returned by CommandDispatcher::execute().
    struct DSDCPResponse
    {
        juce::String id;         // mirrors DSDCPCommand::id
        std::optional<juce::int64> seq; // mirrors DSDCPCommand::seq
        int          protocolVersion { DSDCP_VERSION_V1 };
        bool         success { false };
        // Populated only on failure:
        ErrorCode    errorCode { ErrorCode::InternalError };
        juce::String errorMessage;

        // v2 execution metadata (CTRL 4.3, 4.4)
        bool         hasAppliedSample { false };
        uint64_t     appliedAtSample { 0 };
        bool         hasLatencyMs { false };
        double       latencyMs { 0.0 };
        bool         hasRecallTiming { false };
        double       recallMs { 0.0 };
        bool         budgetExceeded { false };
        juce::String sourceTag;
        juce::var    data;

        static DSDCPResponse ok(const juce::String& commandId)
        {
            DSDCPResponse r;
            r.id      = commandId;
            r.success = true;
            return r;
        }

        static DSDCPResponse fail(const juce::String& commandId,
                                  ErrorCode           code,
                                  const juce::String& message)
        {
            DSDCPResponse r;
            r.id           = commandId;
            r.success      = false;
            r.errorCode    = code;
            r.errorMessage = message;
            return r;
        }

        static DSDCPResponse forCommandOk(const DSDCPCommand& cmd,
                                          juce::var resultData = {})
        {
            DSDCPResponse r;
            r.id              = cmd.id;
            r.seq             = cmd.seq;
            r.protocolVersion = cmd.protocolVersion;
            r.success         = true;
            r.data            = resultData;
            return r;
        }

        static DSDCPResponse forCommandFail(const DSDCPCommand& cmd,
                                            ErrorCode code,
                                            const juce::String& message)
        {
            DSDCPResponse r;
            r.id              = cmd.id;
            r.seq             = cmd.seq;
            r.protocolVersion = cmd.protocolVersion;
            r.success         = false;
            r.errorCode       = code;
            r.errorMessage    = message;
            return r;
        }
    };

    // -------------------------------------------------------------------------
    // Parameter validation helpers
    // -------------------------------------------------------------------------
    //
    // These return a populated DSDCPResponse on failure, or an empty optional
    // on success.  Using optional avoids exceptions in the dispatch path.

    /// Check that a required field exists in params.
    inline std::optional<DSDCPResponse>
    requireField(const juce::var& params, const char* field, const juce::String& cmdId)
    {
        if (!params.hasProperty(field))
            return DSDCPResponse::fail(cmdId,
                                       ErrorCode::MissingParameter,
                                       juce::String("Missing required parameter: ") + field);
        return std::nullopt;
    }

    /// Extract and validate a channel index (0 … NUM_CHANNELS_LEVEL1-1).
    inline std::optional<DSDCPResponse>
    requireChannelIndex(const juce::var& params, const juce::String& cmdId, int& outIndex)
    {
        if (auto err = requireField(params, "channel", cmdId)) return err;

        const juce::var& v = params["channel"];
        if (!v.isInt() && !v.isInt64())
            return DSDCPResponse::fail(cmdId, ErrorCode::InvalidParameterType,
                                       "Parameter 'channel' must be an integer");

        const int idx = static_cast<int>(v);
        if (idx < 0 || idx >= NUM_CHANNELS_LEVEL1)
            return DSDCPResponse::fail(cmdId, ErrorCode::ParameterOutOfRange,
                                       juce::String("Channel index ") + juce::String(idx) +
                                       " out of range [0, " +
                                       juce::String(NUM_CHANNELS_LEVEL1 - 1) + "]");
        outIndex = idx;
        return std::nullopt;
    }

    /// Extract and validate an output index (0 … NUM_OUTPUT_BUSES_LEVEL1-1).
    inline std::optional<DSDCPResponse>
    requireOutputIndex(const juce::var& params, const juce::String& cmdId, int& outIndex)
    {
        if (auto err = requireField(params, "output", cmdId)) return err;

        const juce::var& v = params["output"];
        if (!v.isInt() && !v.isInt64())
            return DSDCPResponse::fail(cmdId, ErrorCode::InvalidParameterType,
                                       "Parameter 'output' must be an integer");

        const int idx = static_cast<int>(v);
        if (idx < 0 || idx >= NUM_OUTPUT_BUSES_LEVEL1)
            return DSDCPResponse::fail(cmdId, ErrorCode::ParameterOutOfRange,
                                       juce::String("Output index ") + juce::String(idx) +
                                       " out of range [0, " +
                                       juce::String(NUM_OUTPUT_BUSES_LEVEL1 - 1) + "]");
        outIndex = idx;
        return std::nullopt;
    }

    /// Extract and validate the "value" field as a boolean.
    inline std::optional<DSDCPResponse>
    requireBoolValue(const juce::var& params, const juce::String& cmdId, bool& outValue)
    {
        if (auto err = requireField(params, "value", cmdId)) return err;

        const juce::var& v = params["value"];
        if (!v.isBool())
            return DSDCPResponse::fail(cmdId, ErrorCode::InvalidParameterType,
                                       "Parameter 'value' must be a boolean");
        outValue = static_cast<bool>(v);
        return std::nullopt;
    }

    /// Extract and validate the "value" field as a float within [minVal, maxVal].
    inline std::optional<DSDCPResponse>
    requireFloatValue(const juce::var& params, const juce::String& cmdId,
                      float minVal, float maxVal, float& outValue)
    {
        if (auto err = requireField(params, "value", cmdId)) return err;

        const juce::var& v = params["value"];
        if (!v.isDouble() && !v.isInt() && !v.isInt64())
            return DSDCPResponse::fail(cmdId, ErrorCode::InvalidParameterType,
                                       "Parameter 'value' must be a number");

        const float fv = static_cast<float>(static_cast<double>(v));
        if (fv < minVal || fv > maxVal)
            return DSDCPResponse::fail(cmdId, ErrorCode::ParameterOutOfRange,
                                       juce::String("Parameter 'value' ") + juce::String(fv) +
                                       " out of range [" + juce::String(minVal) + ", " + juce::String(maxVal) + "]");
        outValue = fv;
        return std::nullopt;
    }

    /// Extract and validate the "value" field as a string.
    inline std::optional<DSDCPResponse>
    requireStringValue(const juce::var& params, const juce::String& cmdId, juce::String& outValue)
    {
        if (auto err = requireField(params, "value", cmdId)) return err;

        const juce::var& v = params["value"];
        if (!v.isString())
            return DSDCPResponse::fail(cmdId, ErrorCode::InvalidParameterType,
                                       "Parameter 'value' must be a string");
        outValue = v.toString();
        return std::nullopt;
    }

} // namespace dsd::control
