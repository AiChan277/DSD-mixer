#include "Params/SnapshotEngine.h"
#include "Audio/AudioEngine.h"
#include "Audio/EpochReclaimer.h"
#include "Graph/GraphCompiler.h"
#include <juce_core/juce_core.h>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace dsd
{
    namespace
    {
        thread_local int64_t gNetworkReceiveQpcTicks = 0;

        int64_t captureEnqueueOrReceiveQpcTicks() noexcept
        {
            return (gNetworkReceiveQpcTicks != 0)
                       ? gNetworkReceiveQpcTicks
                       : juce::Time::getHighResolutionTicks();
        }

        double ticksToMs(int64_t startTicks, int64_t endTicks) noexcept
        {
            if (startTicks <= 0 || endTicks <= startTicks)
                return 0.0;
            return juce::Time::highResolutionTicksToSeconds(endTicks - startTicks) * 1000.0;
        }

        void copyPresetId(std::array<char, 64>& dst, const std::string& src) noexcept
        {
            dst.fill('\0');
            if (!src.empty())
            {
                const size_t n = std::min(src.size(), dst.size() - 1);
                std::memcpy(dst.data(), src.data(), n);
                dst[n] = '\0';
            }
        }

        float clampEntryTarget(const ParamDescriptor& desc, float raw) noexcept
        {
            if (desc.type == ParamType::Bool)
                return (raw >= 0.5f) ? 1.0f : 0.0f;
            if (desc.type == ParamType::Int)
                return std::round(std::clamp(raw, desc.minValue, desc.maxValue));
            return std::clamp(raw, desc.minValue, desc.maxValue);
        }

        bool isDbGainDescriptor(const ParamDescriptor& desc) noexcept
        {
            if (desc.taper == ParamTaper::Fader)
                return true;
            return desc.unit == "dB" && (desc.parsedId.path == "gain"
                                      || desc.parsedId.path == "fader"
                                      || desc.parsedId.path == "level"
                                      || desc.parsedId.path == "pfl_level"
                                      || desc.parsedId.path == "dim_db");
        }
    } // namespace

    CompiledSnapshot::~CompiledSnapshot()
    {
        delete precompiledPlan;
        precompiledPlan = nullptr;
        delete oldPlanToRetire;
        oldPlanToRetire = nullptr;
    }

    RecallSafeState::RecallSafeState()
    {
        for (auto& w : paramSafeBits)
            w.store(0ull, std::memory_order_relaxed);
    }

    void RecallSafeState::resetDefaults(const ParamStore& store)
    {
        clearAll();

        // SPEC_PRESET_SWITCHER section 5: Monitor level, PFL level, dim, mute are safe by default.
        static constexpr const char* kDefaultSafeIds[] = {
            "mon.level",
            "mon.pfl_level",
            "mon.dim",
            "mon.dim_db",
            "mon.mute"
        };

        for (const char* id : kDefaultSafeIds)
        {
            if (const auto idx = store.findIndex(id))
                setParamSafe(*idx, true);
        }
    }

    void RecallSafeState::setChannelSafe(int channel1Based, bool safe) noexcept
    {
        if (channel1Based < 1 || channel1Based > 64)
            return;
        const uint64_t bit = 1ull << static_cast<uint32_t>(channel1Based - 1);
        if (safe)
            channelSafeMask.fetch_or(bit, std::memory_order_release);
        else
            channelSafeMask.fetch_and(~bit, std::memory_order_release);
    }

    bool RecallSafeState::isChannelSafe(int channel1Based) const noexcept
    {
        if (channel1Based < 1 || channel1Based > 64)
            return false;
        const uint64_t bit = 1ull << static_cast<uint32_t>(channel1Based - 1);
        return (channelSafeMask.load(std::memory_order_acquire) & bit) != 0ull;
    }

    void RecallSafeState::setParamSafe(uint32_t paramIndex, bool safe) noexcept
    {
        if (paramIndex >= ParamStore::kMaxParams)
            return;
        const size_t word = paramIndex >> 6u;
        const uint64_t bit = 1ull << (paramIndex & 63u);
        if (safe)
            paramSafeBits[word].fetch_or(bit, std::memory_order_release);
        else
            paramSafeBits[word].fetch_and(~bit, std::memory_order_release);
    }

    bool RecallSafeState::isParamSafe(uint32_t paramIndex) const noexcept
    {
        if (paramIndex >= ParamStore::kMaxParams)
            return false;
        const size_t word = paramIndex >> 6u;
        const uint64_t bit = 1ull << (paramIndex & 63u);
        return (paramSafeBits[word].load(std::memory_order_acquire) & bit) != 0ull;
    }

    void RecallSafeState::clearAll() noexcept
    {
        channelSafeMask.store(0ull, std::memory_order_release);
        for (auto& w : paramSafeBits)
            w.store(0ull, std::memory_order_release);
    }

    bool SnapshotEngine::RetiredSnapshotRing::tryPush(CompiledSnapshot* snap) noexcept
    {
        const size_t w = writeIdx.load(std::memory_order_relaxed);
        const size_t next = (w + 1) % kRetiredQueueCapacity;
        if (next == readIdx.load(std::memory_order_acquire))
            return false;
        buffer[w] = snap;
        writeIdx.store(next, std::memory_order_release);
        return true;
    }

    bool SnapshotEngine::RetiredSnapshotRing::tryPop(CompiledSnapshot*& out) noexcept
    {
        const size_t r = readIdx.load(std::memory_order_relaxed);
        if (r == writeIdx.load(std::memory_order_acquire))
            return false;
        out = buffer[r];
        buffer[r] = nullptr;
        readIdx.store((r + 1) % kRetiredQueueCapacity, std::memory_order_release);
        return true;
    }

    SnapshotEngine::SnapshotEngine()
        : commandRing(std::make_unique<CommandRing>()),
          eventRing(std::make_unique<EventRing>()),
          retiredRing(std::make_unique<RetiredSnapshotRing>()),
          blockScratch(std::make_unique<std::array<EngineCommand, CommandRing::kCapacity>>()),
          activeRamps(std::make_unique<std::array<ActiveFloatRamp, kMaxActiveFloatRamps>>()),
          clientSeqSlots(std::make_unique<std::array<ClientSequenceSlot, kMaxTrackedClients>>())
    {
    }

    SnapshotEngine::~SnapshotEngine()
    {
        EngineCommand cmd;
        while (commandRing->tryPop(cmd))
        {
            delete cmd.snapshot;
            cmd.snapshot = nullptr;
        }

        CompiledSnapshot* snap = nullptr;
        while (retiredRing->tryPop(snap))
            delete snap;
    }

    void SnapshotEngine::prepare(double sr) noexcept
    {
        sampleRate = (sr > 0.0) ? sr : DEFAULT_SAMPLE_RATE;
    }

    void SnapshotEngine::registerDefaultSafes(const ParamStore& store)
    {
        recallSafe.resetDefaults(store);
    }

    bool SnapshotEngine::appendEntryById(PresetDefinition& def,
                                         const ParamStore& store,
                                         const std::string& paramId,
                                         float targetValue,
                                         float rampMs,
                                         RampDomainMode domain)
    {
        const auto idx = store.findIndex(paramId);
        if (!idx.has_value())
            return false;

        SnapshotEntrySpec spec;
        spec.paramIndex = *idx;
        spec.targetValue = targetValue;
        spec.rampMs = rampMs;
        spec.rampDomain = domain;
        def.entries.push_back(spec);
        return true;
    }

    std::unique_ptr<CompiledSnapshot> SnapshotEngine::compile(const PresetDefinition& def,
                                                              const ParamStore& store,
                                                              bool pdcEnabled,
                                                              uint64_t planVersion) const
    {
        auto compiled = std::make_unique<CompiledSnapshot>();
        copyPresetId(compiled->presetId, def.id);
        compiled->scope = def.scope;
        compiled->defaultFadeMs = def.fadeMs;
        compiled->ignoreRecallSafe = def.ignoreRecallSafe;
        compiled->compileGeneration = nextCompileGen.fetch_add(1, std::memory_order_relaxed);
        compiled->entries.reserve(def.entries.size());

        for (const auto& spec : def.entries)
        {
            const auto descOpt = store.getDescriptor(spec.paramIndex);
            if (!descOpt.has_value())
                continue;
            const auto& desc = *descOpt;
            if (desc.type == ParamType::String)
                continue;
            if (!def.scope.includesClass(desc.recallClass))
                continue;
            if (!def.scope.includesScope(desc.parsedId.scope, desc.parsedId.index1Based))
                continue;

            CompiledEntry entry;
            entry.paramIndex = desc.index;
            entry.targetValue = clampEntryTarget(desc, spec.targetValue);
            entry.type = desc.type;
            entry.taper = desc.taper;
            entry.recallClass = desc.recallClass;
            entry.scope = desc.parsedId.scope;
            entry.scopeIndex1Based = static_cast<uint8_t>(std::clamp(desc.parsedId.index1Based, 0, 255));
            entry.sampleAccurateRamp = store.hasSampleAccurateRamp(desc.index);

            // Resolve per-domain ramp time (SPEC_PRESET_SWITCHER PR-2)
            if (spec.rampMs >= 0.0f)
            {
                entry.rampMs = spec.rampMs;
            }
            else if (desc.type != ParamType::Float)
            {
                // Switches / ints / enums apply cleanly at block start; DSP crossfades (3 ms)
                entry.rampMs = 0.0f;
            }
            else if (desc.parsedId.path == "delay")
            {
                // Per-channel delay executes its own internal 3 ms tap crossfade
                entry.rampMs = 0.0f;
            }
            else if (def.fadeMs >= 0.0)
            {
                entry.rampMs = static_cast<float>(def.fadeMs);
            }
            else
            {
                entry.rampMs = desc.defaultRampMs;
            }

            // Resolve ramp curve domain
            switch (spec.rampDomain)
            {
                case RampDomainMode::Linear:
                    entry.dbDomain = false;
                    entry.logDomain = false;
                    break;
                case RampDomainMode::Db:
                    entry.dbDomain = true;
                    entry.logDomain = false;
                    break;
                case RampDomainMode::LogFreq:
                    entry.dbDomain = false;
                    entry.logDomain = true;
                    break;
                case RampDomainMode::Auto:
                default:
                    entry.dbDomain = isDbGainDescriptor(desc);
                    entry.logDomain = (desc.taper == ParamTaper::LogFreq);
                    break;
            }

            compiled->entries.push_back(entry);
        }

        // Stable sort by paramIndex; if caller supplied duplicates, keep the last occurrence.
        std::vector<std::pair<uint32_t, size_t>> order;
        order.reserve(compiled->entries.size());
        for (size_t i = 0; i < compiled->entries.size(); ++i)
            order.emplace_back(compiled->entries[i].paramIndex, i);

        std::stable_sort(order.begin(), order.end(), [](const auto& a, const auto& b)
        {
            return a.first < b.first;
        });

        std::vector<CompiledEntry> sorted;
        sorted.reserve(order.size());
        for (size_t i = 0; i < order.size(); ++i)
        {
            if (i + 1 < order.size() && order[i].first == order[i + 1].first)
                continue; // keep the latest entry for duplicate paramIndex
            sorted.push_back(compiled->entries[order[i].second]);
        }
        compiled->entries = std::move(sorted);

        // Precompile optional routing ExecutionPlan off the RT thread (SPEC_PRESET_SWITCHER PR-6)
        if (def.routingGraph != nullptr)
        {
            auto graphRes = GraphCompiler::compile(*def.routingGraph, pdcEnabled, planVersion);
            if (graphRes.success && graphRes.plan != nullptr)
                compiled->precompiledPlan = graphRes.plan.release();
        }

        return compiled;
    }

    bool SnapshotEngine::enqueueSnapshot(std::unique_ptr<CompiledSnapshot> snapshot,
                                         uint32_t clientId,
                                         uint64_t sequence,
                                         ParamWriteSource source,
                                         uint64_t* outAckToken) noexcept
    {
        if (snapshot == nullptr)
            return false;

        const uint64_t token = nextAckToken.fetch_add(1, std::memory_order_relaxed);
        EngineCommand cmd;
        cmd.type = EngineCommand::Type::SnapshotRecall;
        cmd.sequence = sequence;
        cmd.ackToken = token;
        cmd.clientId = clientId;
        cmd.source = source;
        cmd.snapshot = snapshot.get();
        cmd.enqueueQpcTicks = captureEnqueueOrReceiveQpcTicks();

        if (!commandRing->tryPush(cmd))
            return false;

        if (outAckToken != nullptr)
            *outAckToken = token;
        snapshot.release();
        return true;
    }

    bool SnapshotEngine::enqueueParamWrite(uint32_t paramIndex,
                                           float value,
                                           float rampMs,
                                           uint32_t clientId,
                                           uint64_t sequence,
                                           ParamWriteSource source,
                                           uint64_t* outAckToken) noexcept
    {
        const uint64_t token = nextAckToken.fetch_add(1, std::memory_order_relaxed);
        EngineCommand cmd;
        cmd.type = EngineCommand::Type::ParamSet;
        cmd.sequence = sequence;
        cmd.ackToken = token;
        cmd.clientId = clientId;
        cmd.source = source;
        cmd.paramIndex = paramIndex;
        cmd.value = value;
        cmd.rampMs = rampMs;
        cmd.enqueueQpcTicks = captureEnqueueOrReceiveQpcTicks();
        if (!commandRing->tryPush(cmd))
            return false;

        if (outAckToken != nullptr)
            *outAckToken = token;
        return true;
    }

    bool SnapshotEngine::isDuplicateOrStaleCommand(uint32_t clientId, EngineCommand::Type type, uint64_t sequence) noexcept
    {
        if (sequence == 0)
            return false;

        ++seqAccessClock;

        ClientSequenceSlot* matching = nullptr;
        ClientSequenceSlot* emptySlot = nullptr;
        ClientSequenceSlot* lruSlot = &(*clientSeqSlots)[0];

        for (auto& slot : *clientSeqSlots)
        {
            if (slot.used)
            {
                if (slot.clientId == clientId && slot.cmdType == type)
                {
                    matching = &slot;
                    break;
                }
                if (slot.lastAccessCounter < lruSlot->lastAccessCounter)
                    lruSlot = &slot;
            }
            else if (emptySlot == nullptr)
            {
                emptySlot = &slot;
            }
        }

        if (matching != nullptr)
        {
            if (sequence <= matching->lastSequence)
                return true;
            matching->lastSequence = sequence;
            matching->lastAccessCounter = seqAccessClock;
            return false;
        }

        ClientSequenceSlot* target = (emptySlot != nullptr) ? emptySlot : lruSlot;
        target->used = true;
        target->clientId = clientId;
        target->cmdType = type;
        target->lastSequence = sequence;
        target->lastAccessCounter = seqAccessClock;
        return false;
    }

    void SnapshotEngine::retireFromAudioThread(CompiledSnapshot* snap) noexcept
    {
        if (snap == nullptr)
            return;
        // SPSC lock-free push to non-RT reclamation thread; bounded capacity 4096.
        (void) retiredRing->tryPush(snap);
    }

    void SnapshotEngine::clearActiveFloatRampRt(uint32_t paramIndex) noexcept
    {
        for (auto& r : *activeRamps)
        {
            if (r.active && r.paramIndex == paramIndex)
            {
                r.active = false;
                return;
            }
        }
    }

    void SnapshotEngine::upsertActiveFloatRampRt(uint32_t paramIndex,
                                                 float startValue,
                                                 float targetValue,
                                                 ParamTaper taper,
                                                 bool dbDomain,
                                                 bool logDomain,
                                                 float rampMs,
                                                 uint64_t sequence) noexcept
    {
        ActiveFloatRamp* freeSlot = nullptr;
        for (auto& r : *activeRamps)
        {
            if (r.active && r.paramIndex == paramIndex)
            {
                freeSlot = &r;
                break;
            }
            if (!r.active && freeSlot == nullptr)
                freeSlot = &r;
        }

        if (freeSlot == nullptr)
            return;

        const int total = std::max(1, static_cast<int>(std::llround(sampleRate * (static_cast<double>(rampMs) / 1000.0))));
        freeSlot->paramIndex = paramIndex;
        freeSlot->startValue = startValue;
        freeSlot->targetValue = targetValue;
        freeSlot->taper = taper;
        freeSlot->dbDomain = dbDomain;
        freeSlot->logDomain = logDomain;
        freeSlot->elapsedSamples = 0;
        freeSlot->totalSamples = total;
        freeSlot->sequence = sequence;
        freeSlot->active = true;
    }

    void SnapshotEngine::advanceActiveFloatRampsRt(ParamStore& store, int numSamples) noexcept
    {
        if (numSamples <= 0)
            return;

        for (auto& r : *activeRamps)
        {
            if (!r.active)
                continue;

            r.elapsedSamples = std::min(r.totalSamples, r.elapsedSamples + numSamples);
            const double t = (r.totalSamples > 0)
                                 ? static_cast<double>(r.elapsedSamples) / static_cast<double>(r.totalSamples)
                                 : 1.0;

            float value = r.targetValue;
            if (r.elapsedSamples < r.totalSamples && t < 1.0)
            {
                if (r.logDomain && r.startValue > 0.0f && r.targetValue > 0.0f)
                {
                    const double ratio = static_cast<double>(r.targetValue) / static_cast<double>(r.startValue);
                    value = static_cast<float>(static_cast<double>(r.startValue) * std::pow(ratio, t));
                }
                else
                {
                    value = static_cast<float>(static_cast<double>(r.startValue)
                                               + t * (static_cast<double>(r.targetValue) - static_cast<double>(r.startValue)));
                }
            }

            store.setFloat(r.paramIndex, value, ParamWriteSource::Snapshot, r.sequence);

            if (r.elapsedSamples >= r.totalSamples)
                r.active = false;
        }
    }

    void SnapshotEngine::applySingleEntryRt(ParamStore& store, const CompiledEntry& entry, uint64_t sequence) noexcept
    {
        if (entry.sampleAccurateRamp)
        {
            clearActiveFloatRampRt(entry.paramIndex);
            store.setFloatWithRamp(entry.paramIndex,
                                   entry.targetValue,
                                   entry.rampMs,
                                   entry.dbDomain,
                                   ParamWriteSource::Snapshot,
                                   sequence);
            return;
        }

        if (entry.type != ParamType::Float)
        {
            clearActiveFloatRampRt(entry.paramIndex);
            store.setFloat(entry.paramIndex, entry.targetValue, ParamWriteSource::Snapshot, sequence);
            return;
        }

        const float currentVal = store.getFloat(entry.paramIndex);
        if (entry.rampMs <= 0.0f || std::abs(currentVal - entry.targetValue) <= 1.0e-6f)
        {
            clearActiveFloatRampRt(entry.paramIndex);
            store.setFloat(entry.paramIndex, entry.targetValue, ParamWriteSource::Snapshot, sequence);
            return;
        }

        upsertActiveFloatRampRt(entry.paramIndex,
                                currentVal,
                                entry.targetValue,
                                entry.taper,
                                entry.dbDomain,
                                entry.logDomain,
                                entry.rampMs,
                                sequence);
    }

    bool SnapshotEngine::applyAtBlockStart(AudioEngine& engine,
                                           int numSamples,
                                           uint64_t blockStartSample,
                                           int64_t blockStartQpcTicks) noexcept
    {
        auto& store = engine.getParamStore();

        // Collect all currently queued commands up to bounded ring capacity so
        // multiple SnapshotRecall commands inside a single block obey later-wins (PR-4).
        auto& scratch = *blockScratch;
        size_t count = 0;
        size_t lastSnapshotPos = kRetiredQueueCapacity; // sentinel: none

        for (size_t i = 0; i < CommandRing::kCapacity; ++i)
        {
            EngineCommand cmd;
            if (!commandRing->tryPop(cmd))
                break;

            if (isDuplicateOrStaleCommand(cmd.clientId, cmd.type, cmd.sequence))
            {
                EngineAckEvent ack;
                ack.kind = (cmd.type == EngineCommand::Type::SnapshotRecall)
                               ? EngineAckEvent::Kind::SnapshotAck
                               : EngineAckEvent::Kind::ParamAck;
                ack.sequence = cmd.sequence;
                ack.ackToken = cmd.ackToken;
                ack.clientId = cmd.clientId;
                ack.source = cmd.source;
                ack.appliedAtSample = blockStartSample;
                ack.enqueueQpcTicks = cmd.enqueueQpcTicks;
                ack.appliedQpcTicks = blockStartQpcTicks;
                ack.latencyMs = ticksToMs(cmd.enqueueQpcTicks, blockStartQpcTicks);
                ack.duplicateIgnored = true;
                ack.ok = true;
                if (cmd.snapshot != nullptr)
                    ack.presetId = cmd.snapshot->presetId;
                eventRing->tryPush(ack);

                retireFromAudioThread(cmd.snapshot);
                continue;
            }

            if (cmd.type == EngineCommand::Type::SnapshotRecall)
                lastSnapshotPos = count;
            scratch[count++] = cmd;
        }

        bool appliedAnySnapshot = false;
        const double blockDeadlineMs = (sampleRate > 0.0 && numSamples > 0)
                                           ? (static_cast<double>(numSamples) / sampleRate * 1000.0)
                                           : 10.0;

        for (size_t i = 0; i < count; ++i)
        {
            EngineCommand& cmd = scratch[i];

            if (cmd.type == EngineCommand::Type::ParamSet)
            {
                const int64_t workStart = juce::Time::getHighResolutionTicks();
                bool ok = false;
                if (store.hasSampleAccurateRamp(cmd.paramIndex) && cmd.rampMs >= 0.0f)
                {
                    clearActiveFloatRampRt(cmd.paramIndex);
                    const bool dbDom = (store.getTaperFast(cmd.paramIndex) == ParamTaper::Fader);
                    ok = store.setFloatWithRamp(cmd.paramIndex, cmd.value, cmd.rampMs, dbDom, cmd.source, cmd.sequence);
                }
                else
                {
                    clearActiveFloatRampRt(cmd.paramIndex);
                    ok = store.setFloat(cmd.paramIndex, cmd.value, cmd.source, cmd.sequence);
                }
                const int64_t workEnd = juce::Time::getHighResolutionTicks();

                EngineAckEvent ack;
                ack.kind = EngineAckEvent::Kind::ParamAck;
                ack.sequence = cmd.sequence;
                ack.ackToken = cmd.ackToken;
                ack.clientId = cmd.clientId;
                ack.source = cmd.source;
                ack.appliedAtSample = blockStartSample;
                ack.enqueueQpcTicks = cmd.enqueueQpcTicks;
                ack.appliedQpcTicks = workEnd;
                ack.latencyMs = ticksToMs(cmd.enqueueQpcTicks, workEnd);
                ack.appliedCount = ok ? 1u : 0u;
                ack.budgetExceeded = (ticksToMs(workStart, workEnd) > blockDeadlineMs);
                ack.ok = ok;
                eventRing->tryPush(ack);
                continue;
            }

            if (i != lastSnapshotPos)
            {
                // Superseded by a later SnapshotRecall in this same audio block (PR-4).
                EngineAckEvent ack;
                ack.kind = EngineAckEvent::Kind::SnapshotAck;
                ack.sequence = cmd.sequence;
                ack.ackToken = cmd.ackToken;
                ack.clientId = cmd.clientId;
                ack.source = cmd.source;
                ack.appliedAtSample = blockStartSample;
                ack.enqueueQpcTicks = cmd.enqueueQpcTicks;
                ack.appliedQpcTicks = blockStartQpcTicks;
                ack.latencyMs = ticksToMs(cmd.enqueueQpcTicks, blockStartQpcTicks);
                ack.appliedCount = 0;
                ack.ok = true;
                if (cmd.snapshot != nullptr)
                    ack.presetId = cmd.snapshot->presetId;
                eventRing->tryPush(ack);

                retireFromAudioThread(cmd.snapshot);
                continue;
            }

            CompiledSnapshot* snap = cmd.snapshot;
            const int64_t workStart = juce::Time::getHighResolutionTicks();
            uint32_t appliedEntries = 0;

            if (snap != nullptr)
            {
                for (const auto& entry : snap->entries)
                {
                    if (!snap->ignoreRecallSafe)
                    {
                        if (recallSafe.isParamSafe(entry.paramIndex))
                            continue;
                        if (entry.scope == ParamScope::Ch && entry.scopeIndex1Based >= 1
                            && recallSafe.isChannelSafe(static_cast<int>(entry.scopeIndex1Based)))
                        {
                            continue;
                        }
                    }

                    applySingleEntryRt(store, entry, cmd.sequence);
                    ++appliedEntries;
                }

                if (snap->precompiledPlan != nullptr)
                {
                    ExecutionPlan* newPlan = snap->precompiledPlan;
                    snap->precompiledPlan = nullptr;
                    snap->oldPlanToRetire = engine.swapExecutionPlanFromAudioThread(newPlan);
                }
            }

            const int64_t workEnd = juce::Time::getHighResolutionTicks();
            const double workMs = ticksToMs(workStart, workEnd);
            const double totalMs = ticksToMs(cmd.enqueueQpcTicks, workEnd);

            EngineAckEvent ack;
            ack.kind = EngineAckEvent::Kind::SnapshotAck;
            ack.sequence = cmd.sequence;
            ack.ackToken = cmd.ackToken;
            ack.clientId = cmd.clientId;
            ack.source = cmd.source;
            ack.appliedAtSample = blockStartSample;
            ack.enqueueQpcTicks = cmd.enqueueQpcTicks;
            ack.appliedQpcTicks = workEnd;
            ack.latencyMs = totalMs;
            ack.appliedCount = appliedEntries;
            ack.budgetExceeded = (workMs > blockDeadlineMs) || (totalMs > 10.0);
            ack.ok = (snap != nullptr);
            if (snap != nullptr)
                ack.presetId = snap->presetId;
            eventRing->tryPush(ack);

            if (snap != nullptr)
            {
                appliedAnySnapshot = true;
                appliedSnapshotCount.fetch_add(1, std::memory_order_relaxed);
                lastAppliedSample.store(blockStartSample, std::memory_order_release);
            }

            retireFromAudioThread(snap);
        }

        // Advance any active multi-block non-GainProcessor ramps cleanly on Block 0 and subsequent blocks.
        advanceActiveFloatRampsRt(store, numSamples);

        return appliedAnySnapshot;
    }

    SnapshotEngine::ScopedReceiveTimestamp::ScopedReceiveTimestamp(int64_t qpcTicks) noexcept
        : previousTicks_(gNetworkReceiveQpcTicks)
    {
        gNetworkReceiveQpcTicks = (qpcTicks != 0) ? qpcTicks : juce::Time::getHighResolutionTicks();
    }

    SnapshotEngine::ScopedReceiveTimestamp::~ScopedReceiveTimestamp() noexcept
    {
        gNetworkReceiveQpcTicks = previousTicks_;
    }

    void SnapshotEngine::LatencyAccumulator::record(double ms)
    {
        if (!std::isfinite(ms) || ms < 0.0)
            return;

        ++count;
        lastMs = ms;
        if (ms > maxMs)
            maxMs = ms;

        size_t bucketIdx = kLatencyHistogramBuckets - 1u;
        for (size_t i = 0; i < kLatencyHistogramEdges; ++i)
        {
            if (ms <= kLatencyUpperEdgesMs[i])
            {
                bucketIdx = i;
                break;
            }
        }
        ++buckets[bucketIdx];

        if (recentMs.size() >= kWindowCap)
            recentMs.erase(recentMs.begin(), recentMs.begin() + static_cast<std::ptrdiff_t>(kWindowCap / 4u));
        recentMs.push_back(ms);
    }

    SnapshotEngine::RecallLatencySummary SnapshotEngine::LatencyAccumulator::summary() const
    {
        RecallLatencySummary s;
        s.count = count;
        s.maxMs = maxMs;
        s.lastMs = lastMs;
        s.bucketCounts = buckets;
        if (recentMs.empty())
            return s;

        std::vector<double> sorted = recentMs;
        std::sort(sorted.begin(), sorted.end());
        const size_t idx50 = static_cast<size_t>(std::floor(0.50 * static_cast<double>(sorted.size() - 1)));
        const size_t idx99 = static_cast<size_t>(std::ceil(0.99 * static_cast<double>(sorted.size() - 1)));
        s.p50Ms = sorted[idx50];
        s.p99Ms = sorted[idx99];
        return s;
    }

    void SnapshotEngine::LatencyAccumulator::reset()
    {
        buckets.fill(0);
        recentMs.clear();
        count = 0;
        maxMs = 0.0;
        lastMs = 0.0;
    }

    void SnapshotEngine::recordAckMetricsLocked(const EngineAckEvent& ev)
    {
        if (!ev.duplicateIgnored && ev.ok)
        {
            if (ev.kind == EngineAckEvent::Kind::SnapshotAck)
                recallMetrics.record(ev.latencyMs);
            else if (ev.kind == EngineAckEvent::Kind::ParamAck)
                commandMetrics.record(ev.latencyMs);
        }

        if (ev.ackToken != 0)
        {
            if (recentAcks.size() >= 512)
                recentAcks.erase(recentAcks.begin(), recentAcks.begin() + 256);
            recentAcks.push_back(ev);
        }
    }

    size_t SnapshotEngine::drainEventsNonRt()
    {
        std::lock_guard<std::mutex> lock(ackMutex);
        size_t drained = 0;
        EngineAckEvent ev;
        while (eventRing->tryPop(ev))
        {
            ++drained;
            recordAckMetricsLocked(ev);
        }
        return drained;
    }

    bool SnapshotEngine::waitForAckNonRt(uint64_t ackToken, int timeoutMs, EngineAckEvent& outAck)
    {
        if (ackToken == 0)
            return false;

        const auto deadline = juce::Time::getMillisecondCounter() + static_cast<juce::uint32>(std::max(0, timeoutMs));
        for (;;)
        {
            {
                std::lock_guard<std::mutex> lock(ackMutex);
                EngineAckEvent ev;
                while (eventRing->tryPop(ev))
                    recordAckMetricsLocked(ev);

                for (size_t i = 0; i < recentAcks.size(); ++i)
                {
                    if (recentAcks[i].ackToken == ackToken)
                    {
                        outAck = recentAcks[i];
                        recentAcks.erase(recentAcks.begin() + static_cast<std::ptrdiff_t>(i));
                        return true;
                    }
                }
            }

            if (timeoutMs <= 0 || juce::Time::getMillisecondCounter() >= deadline)
                return false;

            std::this_thread::sleep_for(std::chrono::microseconds(100));
        }
    }

    SnapshotEngine::RecallLatencySummary SnapshotEngine::getRecallLatencySummary() const
    {
        std::lock_guard<std::mutex> lock(ackMutex);
        return recallMetrics.summary();
    }

    SnapshotEngine::RecallLatencySummary SnapshotEngine::getCommandLatencySummary() const
    {
        std::lock_guard<std::mutex> lock(ackMutex);
        return commandMetrics.summary();
    }

    void SnapshotEngine::recordRecallLatencyNonRt(double ms)
    {
        std::lock_guard<std::mutex> lock(ackMutex);
        recallMetrics.record(ms);
    }

    void SnapshotEngine::recordCommandLatencyNonRt(double ms)
    {
        std::lock_guard<std::mutex> lock(ackMutex);
        commandMetrics.record(ms);
    }

    void SnapshotEngine::resetLatencyMetrics()
    {
        std::lock_guard<std::mutex> lock(ackMutex);
        recallMetrics.reset();
        commandMetrics.reset();
        recentAcks.clear();
    }

    size_t SnapshotEngine::reclaimRetiredSnapshots(AudioEngine& engine)
    {
        size_t reclaimed = 0;
        CompiledSnapshot* snap = nullptr;
        while (retiredRing->tryPop(snap))
        {
            if (snap != nullptr)
            {
                if (snap->oldPlanToRetire != nullptr)
                {
                    engine.retireOldExecutionPlanNonRt(snap->oldPlanToRetire);
                    snap->oldPlanToRetire = nullptr;
                }
                delete snap;
                ++reclaimed;
            }
        }
        return reclaimed;
    }

    void SnapshotEngine::drainAndCleanup(EpochReclaimer& planReclaimer)
    {
        EngineCommand cmd;
        while (commandRing->tryPop(cmd))
        {
            delete cmd.snapshot;
            cmd.snapshot = nullptr;
        }

        CompiledSnapshot* snap = nullptr;
        while (retiredRing->tryPop(snap))
        {
            if (snap != nullptr)
            {
                if (snap->oldPlanToRetire != nullptr)
                {
                    planReclaimer.retireRaw(snap->oldPlanToRetire, [](void* p)
                    {
                        delete static_cast<ExecutionPlan*>(p);
                    });
                    snap->oldPlanToRetire = nullptr;
                }
                delete snap;
            }
        }
    }
} // namespace dsd
