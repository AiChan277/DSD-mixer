#include "Params/ParamStore.h"
#include <algorithm>
#include <bit>
#include <cmath>

namespace dsd
{
    ParamStore::ParamStore()
        : slots(std::make_unique<std::array<AtomicSlot, kMaxParams>>()),
          targets(std::make_unique<std::array<RuntimeTarget, kMaxParams>>())
    {
        descriptors.reserve(1024);
        for (auto& w : dirtyBits)
            w.store(0ull, std::memory_order_relaxed);
    }

    uint32_t ParamStore::registerParam(ParamDescriptor desc)
    {
        const auto parsedOpt = ParsedParamId::parse(desc.id);
        if (!parsedOpt)
            return UINT32_MAX;
        desc.parsedId = *parsedOpt;

        std::lock_guard<std::mutex> lock(registryMutex);
        if (const auto it = idToIndex.find(desc.id); it != idToIndex.end())
        {
            const uint32_t idx = it->second;
            descriptors[idx].applyTarget = desc.applyTarget;
            descriptors[idx].applyFn = desc.applyFn;
            descriptors[idx].rampApplyFn = desc.rampApplyFn;
            auto& rt = (*targets)[idx];
            rt.target.store(desc.applyTarget, std::memory_order_release);
            rt.fn.store(desc.applyFn, std::memory_order_release);
            rt.rampFn.store(desc.rampApplyFn, std::memory_order_release);
            return idx;
        }

        const size_t next = descriptors.size();
        if (next >= kMaxParams)
            return UINT32_MAX;

        const uint32_t idx = static_cast<uint32_t>(next);
        desc.index = idx;

        float clampedDef = desc.defaultValue;
        if (desc.type == ParamType::Bool)
            clampedDef = (clampedDef >= 0.5f) ? 1.0f : 0.0f;
        else if (desc.type == ParamType::Int)
            clampedDef = std::round(std::clamp(clampedDef, desc.minValue, desc.maxValue));
        else
            clampedDef = std::clamp(clampedDef, desc.minValue, desc.maxValue);

        (*slots)[idx].value.store(clampedDef, std::memory_order_relaxed);
        (*slots)[idx].sequence.store(0, std::memory_order_relaxed);
        (*slots)[idx].source.store(static_cast<uint8_t>(ParamWriteSource::Internal), std::memory_order_relaxed);

        auto& rt = (*targets)[idx];
        rt.type = desc.type;
        rt.taper = desc.taper;
        rt.recallClass = desc.recallClass;
        rt.scope = desc.parsedId.scope;
        rt.index1Based = static_cast<int16_t>(desc.parsedId.index1Based);
        rt.minValue = desc.minValue;
        rt.maxValue = desc.maxValue;
        rt.target.store(desc.applyTarget, std::memory_order_release);
        rt.fn.store(desc.applyFn, std::memory_order_release);
        rt.rampFn.store(desc.rampApplyFn, std::memory_order_release);

        descriptors.push_back(std::move(desc));
        idToIndex.emplace(descriptors.back().id, idx);
        paramCount.store(descriptors.size(), std::memory_order_release);
        return idx;
    }

    uint32_t ParamStore::ensurePluginParam(int channel1Based,
                                           int slot1Based,
                                           int pluginParamIndex,
                                           float minValue,
                                           float maxValue,
                                           float defaultValue,
                                           const std::string& unit)
    {
        if (channel1Based < 1 || slot1Based < 1 || pluginParamIndex < 0)
            return UINT32_MAX;

        ParamDescriptor desc;
        desc.id = "ch." + std::to_string(channel1Based)
                + ".plugin." + std::to_string(slot1Based)
                + ".param." + std::to_string(pluginParamIndex);
        desc.type = ParamType::Float;
        desc.minValue = minValue;
        desc.maxValue = maxValue;
        desc.defaultValue = defaultValue;
        desc.unit = unit;
        desc.taper = ParamTaper::Linear;
        desc.defaultRampMs = 0.0f;
        desc.recallClass = RecallClass::Processing;
        return registerParam(std::move(desc));
    }

    std::optional<uint32_t> ParamStore::findIndex(const std::string& id) const
    {
        std::lock_guard<std::mutex> lock(registryMutex);
        const auto it = idToIndex.find(id);
        if (it == idToIndex.end())
            return std::nullopt;
        return it->second;
    }

    bool ParamStore::hasId(const std::string& id) const
    {
        return findIndex(id).has_value();
    }

    std::optional<ParamDescriptor> ParamStore::getDescriptor(uint32_t index) const
    {
        std::lock_guard<std::mutex> lock(registryMutex);
        if (index < descriptors.size())
            return descriptors[index];
        return std::nullopt;
    }

    namespace
    {
        bool matchGlob(const char* pattern, const char* text) noexcept
        {
            const char* starP = nullptr;
            const char* starT = nullptr;
            while (*text != '\0')
            {
                if (*pattern == '?' || *pattern == *text)
                {
                    ++pattern;
                    ++text;
                }
                else if (*pattern == '*')
                {
                    starP = pattern++;
                    starT = text;
                }
                else if (starP != nullptr)
                {
                    pattern = starP + 1;
                    text = ++starT;
                }
                else
                {
                    return false;
                }
            }
            while (*pattern == '*')
                ++pattern;
            return *pattern == '\0';
        }
    }

    std::vector<ParamDescriptor> ParamStore::listDescriptorsMatching(const std::string& pattern) const
    {
        std::vector<ParamDescriptor> out;
        std::lock_guard<std::mutex> lock(registryMutex);
        for (const auto& d : descriptors)
        {
            if (pattern.empty() || matchGlob(pattern.c_str(), d.id.c_str()))
                out.push_back(d);
        }
        return out;
    }

    void ParamStore::linkExclusiveBoolPair(uint32_t indexA, uint32_t indexB) noexcept
    {
        const size_t n = paramCount.load(std::memory_order_acquire);
        if (indexA >= n || indexB >= n || indexA == indexB)
            return;
        (*targets)[indexA].exclusiveSibling.store(indexB, std::memory_order_release);
        (*targets)[indexB].exclusiveSibling.store(indexA, std::memory_order_release);
    }

    float ParamStore::normalizeAndClamp(uint32_t index, float raw) const noexcept
    {
        const auto& rt = (*targets)[index];
        if (rt.type == ParamType::Bool)
            return (raw >= 0.5f) ? 1.0f : 0.0f;
        if (rt.type == ParamType::Int)
            return std::round(std::clamp(raw, rt.minValue, rt.maxValue));
        return std::clamp(raw, rt.minValue, rt.maxValue);
    }

    bool ParamStore::setFloat(uint32_t index,
                              float value,
                              ParamWriteSource source,
                              uint64_t sequence) noexcept
    {
        if (index >= paramCount.load(std::memory_order_acquire))
            return false;

        const float clamped = normalizeAndClamp(index, value);
        const uint64_t seq = (sequence != 0) ? sequence
                                             : internalSeqGen.fetch_add(1, std::memory_order_relaxed);

        auto& slot = (*slots)[index];
        slot.value.store(clamped, std::memory_order_relaxed);
        slot.sequence.store(seq, std::memory_order_relaxed);
        slot.source.store(static_cast<uint8_t>(source), std::memory_order_relaxed);

        dirtyBits[index >> 6].fetch_or(1ull << (index & 63u), std::memory_order_release);

        const auto& rt = (*targets)[index];
        if (rt.type == ParamType::Bool && clamped >= 0.5f)
        {
            const uint32_t sibling = rt.exclusiveSibling.load(std::memory_order_acquire);
            if (sibling < paramCount.load(std::memory_order_acquire))
            {
                auto& sibSlot = (*slots)[sibling];
                sibSlot.value.store(0.0f, std::memory_order_relaxed);
                sibSlot.sequence.store(seq, std::memory_order_relaxed);
                sibSlot.source.store(static_cast<uint8_t>(source), std::memory_order_relaxed);
                dirtyBits[sibling >> 6].fetch_or(1ull << (sibling & 63u), std::memory_order_release);
            }
        }

        if (const auto fn = rt.fn.load(std::memory_order_acquire))
            fn(rt.target.load(std::memory_order_acquire), clamped);

        return true;
    }

    bool ParamStore::setFloatWithRamp(uint32_t index,
                                      float value,
                                      float rampMs,
                                      bool dbDomain,
                                      ParamWriteSource source,
                                      uint64_t sequence) noexcept
    {
        if (index >= paramCount.load(std::memory_order_acquire))
            return false;

        const float clamped = normalizeAndClamp(index, value);
        const uint64_t seq = (sequence != 0) ? sequence
                                             : internalSeqGen.fetch_add(1, std::memory_order_relaxed);

        auto& slot = (*slots)[index];
        slot.value.store(clamped, std::memory_order_relaxed);
        slot.sequence.store(seq, std::memory_order_relaxed);
        slot.source.store(static_cast<uint8_t>(source), std::memory_order_relaxed);

        dirtyBits[index >> 6].fetch_or(1ull << (index & 63u), std::memory_order_release);

        const auto& rt = (*targets)[index];
        if (const auto rfn = rt.rampFn.load(std::memory_order_acquire))
            rfn(rt.target.load(std::memory_order_acquire), clamped, rampMs, dbDomain);
        else if (const auto fn = rt.fn.load(std::memory_order_acquire))
            fn(rt.target.load(std::memory_order_acquire), clamped);

        return true;
    }

    bool ParamStore::hasSampleAccurateRamp(uint32_t index) const noexcept
    {
        if (index >= paramCount.load(std::memory_order_acquire))
            return false;
        return (*targets)[index].rampFn.load(std::memory_order_acquire) != nullptr;
    }

    ParamType ParamStore::getTypeFast(uint32_t index) const noexcept
    {
        return (index < paramCount.load(std::memory_order_acquire)) ? (*targets)[index].type : ParamType::Float;
    }

    ParamTaper ParamStore::getTaperFast(uint32_t index) const noexcept
    {
        return (index < paramCount.load(std::memory_order_acquire)) ? (*targets)[index].taper : ParamTaper::Linear;
    }

    RecallClass ParamStore::getRecallClassFast(uint32_t index) const noexcept
    {
        return (index < paramCount.load(std::memory_order_acquire)) ? (*targets)[index].recallClass : RecallClass::Mix;
    }

    ParamScope ParamStore::getScopeFast(uint32_t index) const noexcept
    {
        return (index < paramCount.load(std::memory_order_acquire)) ? (*targets)[index].scope : ParamScope::Sys;
    }

    int ParamStore::getScopeIndex1BasedFast(uint32_t index) const noexcept
    {
        return (index < paramCount.load(std::memory_order_acquire)) ? static_cast<int>((*targets)[index].index1Based) : 0;
    }

    void ParamStore::syncValueWithoutApply(uint32_t index,
                                           float value,
                                           ParamWriteSource source,
                                           uint64_t sequence) noexcept
    {
        if (index >= paramCount.load(std::memory_order_acquire))
            return;

        const float clamped = normalizeAndClamp(index, value);
        const uint64_t seq = (sequence != 0) ? sequence
                                             : internalSeqGen.fetch_add(1, std::memory_order_relaxed);

        auto& slot = (*slots)[index];
        slot.value.store(clamped, std::memory_order_relaxed);
        slot.sequence.store(seq, std::memory_order_relaxed);
        slot.source.store(static_cast<uint8_t>(source), std::memory_order_relaxed);

        dirtyBits[index >> 6].fetch_or(1ull << (index & 63u), std::memory_order_release);
    }

    float ParamStore::getFloat(uint32_t index) const noexcept
    {
        if (index >= paramCount.load(std::memory_order_acquire))
            return 0.0f;
        return (*slots)[index].value.load(std::memory_order_relaxed);
    }

    int ParamStore::getInt(uint32_t index) const noexcept
    {
        return static_cast<int>(std::llround(getFloat(index)));
    }

    uint64_t ParamStore::getSequence(uint32_t index) const noexcept
    {
        if (index >= paramCount.load(std::memory_order_acquire))
            return 0;
        return (*slots)[index].sequence.load(std::memory_order_relaxed);
    }

    ParamWriteSource ParamStore::getLastSource(uint32_t index) const noexcept
    {
        if (index >= paramCount.load(std::memory_order_acquire))
            return ParamWriteSource::Internal;
        return static_cast<ParamWriteSource>((*slots)[index].source.load(std::memory_order_relaxed));
    }

    bool ParamStore::setFloatById(const std::string& id,
                                  float value,
                                  ParamWriteSource source,
                                  uint64_t sequence)
    {
        const auto idx = findIndex(id);
        if (!idx)
            return false;
        return setFloat(*idx, value, source, sequence);
    }

    bool ParamStore::setBoolById(const std::string& id,
                                 bool value,
                                 ParamWriteSource source,
                                 uint64_t sequence)
    {
        return setFloatById(id, value ? 1.0f : 0.0f, source, sequence);
    }

    bool ParamStore::setIntById(const std::string& id,
                                int value,
                                ParamWriteSource source,
                                uint64_t sequence)
    {
        return setFloatById(id, static_cast<float>(value), source, sequence);
    }

    float ParamStore::getFloatById(const std::string& id, float fallback) const
    {
        const auto idx = findIndex(id);
        if (!idx)
            return fallback;
        return getFloat(*idx);
    }

    bool ParamStore::getBoolById(const std::string& id, bool fallback) const
    {
        const auto idx = findIndex(id);
        if (!idx)
            return fallback;
        return getBool(*idx);
    }

    int ParamStore::getIntById(const std::string& id, int fallback) const
    {
        const auto idx = findIndex(id);
        if (!idx)
            return fallback;
        return getInt(*idx);
    }

    uint32_t ParamStore::registerStringParam(const std::string& id,
                                             RecallClass recallClass,
                                             const std::string& defaultValue,
                                             void* applyTarget,
                                             StringApplyFn applyFn)
    {
        ParamDescriptor desc;
        desc.id = id;
        desc.type = ParamType::String;
        desc.minValue = 0.0f;
        desc.maxValue = 0.0f;
        desc.defaultValue = 0.0f;
        desc.recallClass = recallClass;

        const uint32_t idx = registerParam(std::move(desc));
        if (idx == UINT32_MAX)
            return UINT32_MAX;

        std::lock_guard<std::mutex> lock(stringMutex);
        auto& entry = stringParams[id];
        entry.paramIndex = idx;
        if (entry.value.empty())
            entry.value = defaultValue;
        entry.target = applyTarget;
        entry.applyFn = applyFn;
        return idx;
    }

    bool ParamStore::setStringById(const std::string& id,
                                   const std::string& value,
                                   ParamWriteSource source,
                                   uint64_t sequence)
    {
        uint32_t idx = UINT32_MAX;
        void* tgt = nullptr;
        StringApplyFn fn = nullptr;
        {
            std::lock_guard<std::mutex> lock(stringMutex);
            auto it = stringParams.find(id);
            if (it == stringParams.end())
                return false;
            it->second.value = value;
            idx = it->second.paramIndex;
            tgt = it->second.target;
            fn = it->second.applyFn;
        }

        const uint64_t seq = (sequence != 0) ? sequence
                                             : internalSeqGen.fetch_add(1, std::memory_order_relaxed);
        (*slots)[idx].sequence.store(seq, std::memory_order_relaxed);
        (*slots)[idx].source.store(static_cast<uint8_t>(source), std::memory_order_relaxed);
        dirtyBits[idx >> 6].fetch_or(1ull << (idx & 63u), std::memory_order_release);

        if (fn != nullptr)
            fn(tgt, value);
        return true;
    }

    void ParamStore::syncStringWithoutApply(const std::string& id,
                                          const std::string& value,
                                          ParamWriteSource source,
                                          uint64_t sequence)
    {
        uint32_t idx = UINT32_MAX;
        {
            std::lock_guard<std::mutex> lock(stringMutex);
            auto it = stringParams.find(id);
            if (it == stringParams.end())
                return;
            it->second.value = value;
            idx = it->second.paramIndex;
        }

        const uint64_t seq = (sequence != 0) ? sequence
                                             : internalSeqGen.fetch_add(1, std::memory_order_relaxed);
        (*slots)[idx].sequence.store(seq, std::memory_order_relaxed);
        (*slots)[idx].source.store(static_cast<uint8_t>(source), std::memory_order_relaxed);
        dirtyBits[idx >> 6].fetch_or(1ull << (idx & 63u), std::memory_order_release);
    }

    std::string ParamStore::getStringById(const std::string& id, const std::string& fallback) const
    {
        std::lock_guard<std::mutex> lock(stringMutex);
        const auto it = stringParams.find(id);
        if (it == stringParams.end())
            return fallback;
        return it->second.value;
    }

    std::optional<std::string> ParamStore::getStringParamExact(const std::string& id) const
    {
        std::lock_guard<std::mutex> lock(stringMutex);
        const auto it = stringParams.find(id);
        if (it == stringParams.end())
            return std::nullopt;
        return it->second.value;
    }

    std::vector<std::string> ParamStore::listStringParamIdsMatching(const std::string& pattern) const
    {
        std::vector<std::string> out;
        std::lock_guard<std::mutex> lock(stringMutex);
        for (const auto& [k, _] : stringParams)
        {
            if (pattern.empty() || matchGlob(pattern.c_str(), k.c_str()))
                out.push_back(k);
        }
        return out;
    }

    void ParamStore::addListener(Listener* listener)
    {
        if (listener == nullptr)
            return;
        std::lock_guard<std::mutex> lock(listenerMutex);
        if (std::find(listeners.begin(), listeners.end(), listener) == listeners.end())
            listeners.push_back(listener);
    }

    void ParamStore::removeListener(Listener* listener)
    {
        std::lock_guard<std::mutex> lock(listenerMutex);
        listeners.erase(std::remove(listeners.begin(), listeners.end(), listener), listeners.end());
    }

    size_t ParamStore::flushDirtyNotifications()
    {
        const size_t total = paramCount.load(std::memory_order_acquire);
        std::vector<uint32_t> changedIndices;

        const size_t numWords = (total + 63) / 64;
        for (size_t w = 0; w < numWords; ++w)
        {
            uint64_t bits = dirtyBits[w].exchange(0ull, std::memory_order_acq_rel);
            while (bits != 0ull)
            {
                const int tz = std::countr_zero(bits);
                const uint32_t idx = static_cast<uint32_t>(w * 64 + static_cast<size_t>(tz));
                if (idx < total)
                    changedIndices.push_back(idx);
                bits &= (bits - 1ull);
            }
        }

        if (changedIndices.empty())
            return 0;

        std::vector<ParamChangeEvent> events;
        events.reserve(changedIndices.size());
        {
            std::lock_guard<std::mutex> lock(registryMutex);
            for (uint32_t idx : changedIndices)
            {
                if (idx >= descriptors.size())
                    continue;
                ParamChangeEvent ev;
                ev.index = idx;
                ev.id = descriptors[idx].id;
                ev.value = (*slots)[idx].value.load(std::memory_order_relaxed);
                ev.source = static_cast<ParamWriteSource>((*slots)[idx].source.load(std::memory_order_relaxed));
                ev.sequence = (*slots)[idx].sequence.load(std::memory_order_relaxed);
                events.push_back(std::move(ev));
            }
        }

        std::vector<Listener*> snapshot;
        {
            std::lock_guard<std::mutex> lock(listenerMutex);
            snapshot = listeners;
        }
        for (auto* l : snapshot)
        {
            if (l != nullptr)
                l->onParamsChanged(events);
        }

        return events.size();
    }
} // namespace dsd
