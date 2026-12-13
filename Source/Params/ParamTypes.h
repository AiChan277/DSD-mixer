#pragma once

#include <cstdint>
#include <optional>
#include <string>

namespace dsd
{
    enum class ParamType
    {
        Float = 0,
        Bool,
        Int,
        Enum,
        String
    };

    enum class ParamTaper
    {
        Linear = 0,
        Fader,
        LogFreq
    };

    enum class RecallClass
    {
        Mix = 0,
        Processing,
        Routing,
        System
    };

    enum class ParamWriteSource : uint8_t
    {
        Internal = 0,
        UI,
        Network,
        Snapshot,
        Automation,
        Session
    };

    enum class ParamScope
    {
        Ch = 0,
        Grp,
        Aux,
        Vca,
        Master,
        Mtx,
        Out,
        Mon,
        Sys
    };

    struct ParsedParamId
    {
        ParamScope scope{ParamScope::Ch};
        int index1Based{0}; // 1-based for indexed scopes; 0 for master/mon/sys
        std::string path;

        static bool isIndexedScope(ParamScope s) noexcept;
        static const char* scopeToString(ParamScope s) noexcept;
        static std::optional<ParamScope> scopeFromString(const std::string& s) noexcept;
        static std::optional<ParsedParamId> parse(const std::string& id);
        std::string toString() const;
    };

    using ParamApplyFn = void (*)(void* target, float value) noexcept;
    using ParamRampApplyFn = void (*)(void* target, float value, float rampMs, bool dbDomain) noexcept;

    struct ParamDescriptor
    {
        uint32_t index{0};
        std::string id;
        ParsedParamId parsedId;
        ParamType type{ParamType::Float};
        float minValue{0.0f};
        float maxValue{1.0f};
        float defaultValue{0.0f};
        std::string unit;
        ParamTaper taper{ParamTaper::Linear};
        float defaultRampMs{0.0f};
        RecallClass recallClass{RecallClass::Mix};
        void* applyTarget{nullptr};
        ParamApplyFn applyFn{nullptr};
        ParamRampApplyFn rampApplyFn{nullptr};
    };

    struct ParamChangeEvent
    {
        uint32_t index{0};
        std::string id;
        float value{0.0f};
        ParamWriteSource source{ParamWriteSource::Internal};
        uint64_t sequence{0};
    };
} // namespace dsd
