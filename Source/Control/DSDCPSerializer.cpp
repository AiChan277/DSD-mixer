#include "Control/DSDCPSerializer.h"
#include "Audio/AudioEngine.h"

namespace dsd::control
{
    namespace
    {
        inline constexpr int kMaxJsonNestingDepth = 64;

        bool exceedsJsonNestingLimit(const juce::String& jsonText, int maxDepth) noexcept
        {
            const char* p = jsonText.toRawUTF8();
            if (p == nullptr)
                return false;

            int depth = 0;
            char quoteChar = 0;
            bool escaped = false;

            for (; *p != '\0'; ++p)
            {
                const char c = *p;
                if (quoteChar != 0)
                {
                    if (escaped)
                    {
                        escaped = false;
                        continue;
                    }
                    if (c == '\\')
                    {
                        escaped = true;
                        continue;
                    }
                    if (c == quoteChar)
                        quoteChar = 0;
                    continue;
                }

                if (c == '"' || c == '\'')
                {
                    quoteChar = c;
                    continue;
                }

                if (c == '{' || c == '[')
                {
                    ++depth;
                    if (depth > maxDepth)
                        return true;
                }
                else if (c == '}' || c == ']')
                {
                    if (depth > 0)
                        --depth;
                }
            }
            return false;
        }
    }

    // =========================================================================
    // Parsing helpers
    // =========================================================================

    ParseResult parseFrame(const juce::String& jsonText, size_t maxMessageBytes)
    {
        ParseResult result;

        if (jsonText.getNumBytesAsUTF8() > maxMessageBytes)
        {
            result.parseError = "Message exceeds "
                              + juce::String(static_cast<juce::int64>((maxMessageBytes + 1023u) / 1024u))
                              + " KiB DSDCP size limit";
            return result;
        }

        if (exceedsJsonNestingLimit(jsonText, kMaxJsonNestingDepth))
        {
            result.parseError = "JSON nesting depth exceeds limit";
            return result;
        }

        juce::var parsed = juce::JSON::parse(jsonText);
        if (parsed.isVoid() || !parsed.isObject())
        {
            result.parseError = "Frame is not a valid JSON object";
            return result;
        }

        result.root = parsed;

        const juce::var& typeVar = parsed["type"];
        if (!typeVar.isString())
        {
            result.parseError = "Missing or non-string 'type' field";
            return result;
        }

        result.type = messageTypeFromString(typeVar.toString());
        return result;
    }

    std::optional<DSDCPResponse> extractCommand(const ParseResult& frame,
                                                DSDCPCommand&      outCommand,
                                                int                clientProtocolVersion)
    {
        juce::String cmdId;
        if (frame.root.hasProperty("id"))
            cmdId = frame.root["id"].toString();

        std::optional<juce::int64> cmdSeq;
        if (frame.root.hasProperty("seq"))
        {
            const auto& seqVar = frame.root["seq"];
            if (seqVar.isInt() || seqVar.isInt64())
                cmdSeq = static_cast<juce::int64>(seqVar);
        }

        const int effectiveVer = (clientProtocolVersion >= DSDCP_VERSION_V2
                                  || (cmdSeq.has_value() && cmdId.isEmpty()))
                                     ? DSDCP_VERSION_V2
                                     : DSDCP_VERSION_V1;

        auto makeFail = [&](ErrorCode code, const juce::String& msg)
        {
            DSDCPResponse r = DSDCPResponse::fail(cmdId, code, msg);
            r.seq = cmdSeq;
            r.protocolVersion = effectiveVer;
            return r;
        };

        // Validate method field
        if (!frame.root.hasProperty("method"))
            return makeFail(ErrorCode::MissingParameter, "Command message missing 'method' field");

        const juce::String methodStr = frame.root["method"].toString();
        const CommandMethod method   = commandMethodFromString(methodStr);

        if (method == CommandMethod::Unknown)
            return makeFail(ErrorCode::UnknownMethod, "Unknown command method: " + methodStr);

        // params is optional at the envelope level; individual command handlers
        // validate what they actually need.
        juce::var params;
        if (frame.root.hasProperty("params"))
            params = frame.root["params"];
        else
            params = juce::var(new juce::DynamicObject()); // empty object

        outCommand.id              = cmdId;
        outCommand.seq             = cmdSeq;
        outCommand.protocolVersion = effectiveVer;
        outCommand.method          = method;
        outCommand.params          = params;
        return std::nullopt; // success
    }

    // =========================================================================
    // Serialisation helpers
    // =========================================================================

    juce::String serialiseResponse(const DSDCPResponse& response)
    {
        auto obj = std::make_unique<juce::DynamicObject>();

        if (response.protocolVersion >= DSDCP_VERSION_V2)
        {
            if (response.success)
            {
                obj->setProperty("type", "response");
                if (response.seq.has_value())
                    obj->setProperty("seq", *response.seq);
                if (response.id.isNotEmpty())
                    obj->setProperty("id", response.id);
                obj->setProperty("ok", true);
                if (response.hasAppliedSample)
                    obj->setProperty("appliedAtSample", static_cast<juce::int64>(response.appliedAtSample));
                if (response.hasLatencyMs)
                    obj->setProperty("latencyMs", response.latencyMs);
                if (response.hasRecallTiming)
                {
                    obj->setProperty("recallMs", response.recallMs);
                    obj->setProperty("budgetExceeded", response.budgetExceeded);
                }
                if (response.sourceTag.isNotEmpty())
                    obj->setProperty("source", response.sourceTag);
                if (!response.data.isVoid())
                    obj->setProperty("result", response.data);
            }
            else
            {
                obj->setProperty("type", "error");
                if (response.seq.has_value())
                    obj->setProperty("seq", *response.seq);
                if (response.id.isNotEmpty())
                    obj->setProperty("id", response.id);
                obj->setProperty("code", static_cast<int>(response.errorCode));
                obj->setProperty("message", response.errorMessage);
            }
            return juce::JSON::toString(juce::var(obj.release()), false);
        }

        obj->setProperty("type", "response");
        obj->setProperty("id",   response.id);
        obj->setProperty("success", response.success);

        if (!response.success)
        {
            auto errObj = std::make_unique<juce::DynamicObject>();
            errObj->setProperty("code",    static_cast<int>(response.errorCode));
            errObj->setProperty("message", response.errorMessage);
            obj->setProperty("error", juce::var(errObj.release()));
        }

        return juce::JSON::toString(juce::var(obj.release()), false);
    }

    juce::String serialiseWelcome(const juce::String& clientId,
                                  const juce::var&    capabilities,
                                  int                 protocolVersion,
                                  const juce::String& role,
                                  const juce::String& deviceToken,
                                  const juce::String& deviceId)
    {
        auto serverObj = std::make_unique<juce::DynamicObject>();
        serverObj->setProperty("name",    "DSD Mixer");
        serverObj->setProperty("version", "2.0.0");

        auto sessionObj = std::make_unique<juce::DynamicObject>();
        sessionObj->setProperty("clientId",     clientId);
        sessionObj->setProperty("role",         role.isNotEmpty() ? role : juce::String("control"));
        sessionObj->setProperty("capabilities", capabilities);
        if (deviceId.isNotEmpty())
            sessionObj->setProperty("deviceId", deviceId);
        if (deviceToken.isNotEmpty())
            sessionObj->setProperty("deviceToken", deviceToken);

        auto root = std::make_unique<juce::DynamicObject>();
        root->setProperty("type",     "welcome");
        root->setProperty("protocol", "DSDCP");
        root->setProperty("version",  protocolVersion);
        root->setProperty("server",   juce::var(serverObj.release()));
        root->setProperty("session",  juce::var(sessionObj.release()));

        return juce::JSON::toString(juce::var(root.release()), false);
    }

    juce::String serialiseV2Event(const juce::String& topic,
                                  const juce::String& sourceTag,
                                  const juce::var&    payload)
    {
        auto root = std::make_unique<juce::DynamicObject>();
        root->setProperty("type",   "event");
        root->setProperty("event",  topic);
        root->setProperty("source", sourceTag.isNotEmpty() ? sourceTag : juce::String("internal"));
        if (auto* payloadObj = payload.getDynamicObject())
        {
            for (const auto& prop : payloadObj->getProperties())
                root->setProperty(prop.name, prop.value);
        }
        else if (!payload.isVoid())
        {
            root->setProperty("data", payload);
        }
        return juce::JSON::toString(juce::var(root.release()), false);
    }

    juce::String serialisePing(juce::int64 timestampMs)
    {
        auto obj = std::make_unique<juce::DynamicObject>();
        obj->setProperty("type",      "ping");
        obj->setProperty("timestamp", timestampMs);
        return juce::JSON::toString(juce::var(obj.release()), false);
    }

    juce::String serialisePong(juce::int64 timestampMs)
    {
        auto obj = std::make_unique<juce::DynamicObject>();
        obj->setProperty("type",      "pong");
        obj->setProperty("timestamp", timestampMs);
        return juce::JSON::toString(juce::var(obj.release()), false);
    }

    juce::String serialiseGoodbye(const juce::String& reason)
    {
        auto obj = std::make_unique<juce::DynamicObject>();
        obj->setProperty("type", "goodbye");
        if (reason.isNotEmpty())
            obj->setProperty("reason", reason);
        return juce::JSON::toString(juce::var(obj.release()), false);
    }

    juce::String serialiseError(ErrorCode code, const juce::String& message)
    {
        auto errObj = std::make_unique<juce::DynamicObject>();
        errObj->setProperty("code",    static_cast<int>(code));
        errObj->setProperty("message", message);

        auto root = std::make_unique<juce::DynamicObject>();
        root->setProperty("type",  "error");
        root->setProperty("error", juce::var(errObj.release()));

        return juce::JSON::toString(juce::var(root.release()), false);
    }

    juce::var serialiseLatencyHistogramVar(const dsd::SnapshotEngine::RecallLatencySummary& summary)
    {
        juce::Array<juce::var> edgesArr;
        for (double edge : dsd::SnapshotEngine::kLatencyUpperEdgesMs)
            edgesArr.add(edge);

        juce::Array<juce::var> bucketsArr;
        for (uint64_t c : summary.bucketCounts)
            bucketsArr.add(static_cast<juce::int64>(c));

        auto obj = std::make_unique<juce::DynamicObject>();
        obj->setProperty("count", static_cast<juce::int64>(summary.count));
        obj->setProperty("p50Ms", summary.p50Ms);
        obj->setProperty("p99Ms", summary.p99Ms);
        obj->setProperty("maxMs", summary.maxMs);
        obj->setProperty("upperEdgesMs", edgesArr);
        obj->setProperty("buckets", bucketsArr);
        return juce::var(obj.release());
    }

    juce::var serialiseLatencyReportVar(const dsd::ConsoleLatencySummary& summary)
    {
        const auto& h = summary.headlinePath;
        auto obj = std::make_unique<juce::DynamicObject>();
        obj->setProperty("deviceInputSamples", h.deviceInputLatencySamples);
        obj->setProperty("deviceInputMs", h.deviceInputLatencyMs());
        obj->setProperty("captureFifoSamples", h.captureFifoSamples);
        obj->setProperty("captureFifoMs", h.captureFifoMs());
        obj->setProperty("dspBlockSamples", h.blockSamples);
        obj->setProperty("dspBlockMs", h.blockMs());
        obj->setProperty("pluginLatencySamples", h.pluginLatencySamples);
        obj->setProperty("pluginLatencyMs", h.pluginLatencyMs());
        obj->setProperty("pluginPdcSamples", h.pdcLatencySamples);
        obj->setProperty("pluginPdcMs", h.pdcLatencyMs());
        obj->setProperty("limiterLookAheadSamples", h.limiterLookAheadSamples);
        obj->setProperty("limiterLookAheadMs", h.limiterLookAheadMs());
        obj->setProperty("outputFifoSamples", h.outputFifoSamples);
        obj->setProperty("outputFifoMs", h.outputFifoMs());
        obj->setProperty("deviceOutputSamples", h.deviceOutputLatencySamples);
        obj->setProperty("deviceOutputMs", h.deviceOutputLatencyMs());
        obj->setProperty("userDelaySamples", h.userDelaySamples);
        obj->setProperty("userDelayMs", h.userDelayMs());
        obj->setProperty("outputEstimatedMs", h.totalMs());
        obj->setProperty("totalInputToOutputSamples", h.totalSamples());
        obj->setProperty("totalInputToOutputMs", h.totalMs());

        juce::Array<juce::var> pathsArr;
        for (const auto& p : summary.paths)
        {
            auto pObj = std::make_unique<juce::DynamicObject>();
            pObj->setProperty("channel", p.channelIndex + 1);
            pObj->setProperty("output", p.outputIndex + 1);
            pObj->setProperty("routed", p.isRouted);
            pObj->setProperty("deviceInputSamples", p.deviceInputLatencySamples);
            pObj->setProperty("captureFifoSamples", p.captureFifoSamples);
            pObj->setProperty("blockSamples", p.blockSamples);
            pObj->setProperty("pluginSamples", p.pluginLatencySamples);
            pObj->setProperty("pdcSamples", p.pdcLatencySamples);
            pObj->setProperty("limiterSamples", p.limiterLookAheadSamples);
            pObj->setProperty("outputFifoSamples", p.outputFifoSamples);
            pObj->setProperty("deviceOutputSamples", p.deviceOutputLatencySamples);
            pObj->setProperty("userDelaySamples", p.userDelaySamples);
            pObj->setProperty("totalSamples", p.totalSamples());
            pObj->setProperty("totalMs", p.totalMs());
            pathsArr.add(juce::var(pObj.release()));
        }
        obj->setProperty("paths", pathsArr);
        return juce::var(obj.release());
    }

} // namespace dsd::control
