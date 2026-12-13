#pragma once

#include "Audio/LockFreeQueues.h"
#include "Graph/GraphTypes.h"
#include "Params/ParamStore.h"
#include "Params/ParamTypes.h"
#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace dsd
{
    class AudioEngine;
    class EpochReclaimer;
    struct ExecutionPlan;

    enum class RampDomainMode : uint8_t
    {
        Auto = 0,
        Linear,
        Db,
        LogFreq
    };

    struct PresetScope
    {
        bool includeMix{true};
        bool includeProcessing{true};
        bool includeRouting{true};
        bool includeSystem{false};
        uint64_t channelMask{0xFFFFFFFFFFFFFFFFull};

        bool includesClass(RecallClass rc) const noexcept
        {
            switch (rc)
            {
                case RecallClass::Mix:        return includeMix;
                case RecallClass::Processing: return includeProcessing;
                case RecallClass::Routing:    return includeRouting;
                case RecallClass::System:     return includeSystem;
            }
            return true;
        }

        bool includesScope(ParamScope scope, int index1Based) const noexcept
        {
            if (scope == ParamScope::Ch && index1Based >= 1 && index1Based <= 64)
                return (channelMask & (1ull << static_cast<uint32_t>(index1Based - 1))) != 0ull;
            return true;
        }
    };

    struct SnapshotEntrySpec
    {
        uint32_t paramIndex{0};
        float targetValue{0.0f};
        float rampMs{-1.0f};
        RampDomainMode rampDomain{RampDomainMode::Auto};
    };

    struct PresetDefinition
    {
        std::string id;
        std::string name;
        double fadeMs{5.0};
        PresetScope scope{};
        bool ignoreRecallSafe{false};
        std::vector<SnapshotEntrySpec> entries;
        std::unique_ptr<SignalGraph> routingGraph;
    };

    struct CompiledEntry
    {
        uint32_t paramIndex{0};
        float targetValue{0.0f};
        float rampMs{0.0f};
        ParamType type{ParamType::Float};
        ParamTaper taper{ParamTaper::Linear};
        RecallClass recallClass{RecallClass::Mix};
        ParamScope scope{ParamScope::Sys};
        uint8_t scopeIndex1Based{0};
        bool dbDomain{false};
        bool logDomain{false};
        bool sampleAccurateRamp{false};
    };

    struct CompiledSnapshot
    {
        std::array<char, 64> presetId{};
        std::vector<CompiledEntry> entries;
        PresetScope scope{};
        double defaultFadeMs{5.0};
        bool ignoreRecallSafe{false};
        ExecutionPlan* precompiledPlan{nullptr};
        ExecutionPlan* oldPlanToRetire{nullptr};
        uint64_t compileGeneration{0};

        ~CompiledSnapshot();
    };

    // Wait-free RT-readable recall-safe bitsets (SPEC_PRESET_SWITCHER section 5).
    class RecallSafeState
    {
    public:
        RecallSafeState();

        void resetDefaults(const ParamStore& store);
        void setChannelSafe(int channel1Based, bool safe) noexcept;
        bool isChannelSafe(int channel1Based) const noexcept;
        void setParamSafe(uint32_t paramIndex, bool safe) noexcept;
        bool isParamSafe(uint32_t paramIndex) const noexcept;
        void clearAll() noexcept;

    private:
        std::atomic<uint64_t> channelSafeMask{0};
        std::array<std::atomic<uint64_t>, ParamStore::kDirtyWords> paramSafeBits{};
    };

    // Lock-free block-accurate preset / snapshot engine (SPEC_PRESET_SWITCHER, ARCHITECTURE section 7).
    class SnapshotEngine
    {
    public:
        static constexpr size_t kMaxActiveFloatRamps = 1024;
        static constexpr size_t kRetiredQueueCapacity = 4096;
        static constexpr size_t kMaxTrackedClients = 128;

        SnapshotEngine();
        ~SnapshotEngine();

        SnapshotEngine(const SnapshotEngine&) = delete;
        SnapshotEngine& operator=(const SnapshotEngine&) = delete;

        void prepare(double sampleRate) noexcept;
        void registerDefaultSafes(const ParamStore& store);

        RecallSafeState& getRecallSafe() noexcept { return recallSafe; }
        const RecallSafeState& getRecallSafe() const noexcept { return recallSafe; }

        // Off-RT compilation into immutable sorted parameter array + optional ExecutionPlan.
        std::unique_ptr<CompiledSnapshot> compile(const PresetDefinition& def,
                                                  const ParamStore& store,
                                                  bool pdcEnabled = false,
                                                  uint64_t planVersion = 0) const;

        // Helper for tests and non-RT callers building SnapshotEntrySpec from string IDs.
        static bool appendEntryById(PresetDefinition& def,
                                    const ParamStore& store,
                                    const std::string& paramId,
                                    float targetValue,
                                    float rampMs = -1.0f,
                                    RampDomainMode domain = RampDomainMode::Auto);

        // Lock-free submission from network/message/test threads into CommandRing.
        bool enqueueSnapshot(std::unique_ptr<CompiledSnapshot> snapshot,
                             uint32_t clientId = 0,
                             uint64_t sequence = 0,
                             ParamWriteSource source = ParamWriteSource::Snapshot,
                             uint64_t* outAckToken = nullptr) noexcept;

        bool enqueueParamWrite(uint32_t paramIndex,
                               float value,
                               float rampMs = -1.0f,
                               uint32_t clientId = 0,
                               uint64_t sequence = 0,
                               ParamWriteSource source = ParamWriteSource::Network,
                               uint64_t* outAckToken = nullptr) noexcept;

        // Single-consumer RT entry point called at the start of every audio block BEFORE DSP.
        bool applyAtBlockStart(AudioEngine& engine,
                               int numSamples,
                               uint64_t blockStartSample,
                               int64_t blockStartQpcTicks) noexcept;
        void advanceActiveRampsForChunk(ParamStore& store, int numSamples) noexcept { advanceActiveFloatRampsRt(store, numSamples); }

        // Non-RT ack retrieval, recall/command latency histograms, & retired snapshot/plan reclamation.
        static constexpr size_t kLatencyHistogramEdges = 12;
        static constexpr size_t kLatencyHistogramBuckets = kLatencyHistogramEdges + 1;
        static constexpr std::array<double, kLatencyHistogramEdges> kLatencyUpperEdgesMs{
            0.5, 1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, 9.0, 10.0, 15.0
        };

        struct RecallLatencySummary
        {
            uint64_t count{0};
            double p50Ms{0.0};
            double p99Ms{0.0};
            double maxMs{0.0};
            double lastMs{0.0};
            std::array<uint64_t, kLatencyHistogramBuckets> bucketCounts{};
        };

        // Captures network packet receipt QPC timestamp on network/dispatch threads (ARCH 7 step 5).
        class ScopedReceiveTimestamp
        {
        public:
            explicit ScopedReceiveTimestamp(int64_t qpcTicks = 0) noexcept;
            ~ScopedReceiveTimestamp() noexcept;
            ScopedReceiveTimestamp(const ScopedReceiveTimestamp&) = delete;
            ScopedReceiveTimestamp& operator=(const ScopedReceiveTimestamp&) = delete;
        private:
            int64_t previousTicks_{0};
        };

        bool popAck(EngineAckEvent& out) noexcept { return eventRing->tryPop(out); }
        size_t drainEventsNonRt();
        bool waitForAckNonRt(uint64_t ackToken, int timeoutMs, EngineAckEvent& outAck);
        RecallLatencySummary getRecallLatencySummary() const;
        RecallLatencySummary getCommandLatencySummary() const;
        void recordRecallLatencyNonRt(double ms);
        void recordCommandLatencyNonRt(double ms);
        void resetLatencyMetrics();
        size_t reclaimRetiredSnapshots(AudioEngine& engine);
        void drainAndCleanup(EpochReclaimer& planReclaimer);

        uint64_t getCommandOverflowCount() const noexcept { return commandRing->getOverflowCount(); }
        uint64_t getEventOverflowCount() const noexcept { return eventRing->getOverflowCount(); }
        uint64_t getAppliedSnapshotCount() const noexcept { return appliedSnapshotCount.load(std::memory_order_relaxed); }
        uint64_t getLastAppliedSample() const noexcept { return lastAppliedSample.load(std::memory_order_acquire); }

    private:
        struct ActiveFloatRamp
        {
            uint32_t paramIndex{0};
            float startValue{0.0f};
            float targetValue{0.0f};
            ParamTaper taper{ParamTaper::Linear};
            bool dbDomain{false};
            bool logDomain{false};
            int elapsedSamples{0};
            int totalSamples{0};
            uint64_t sequence{0};
            bool active{false};
        };

        struct ClientSequenceSlot
        {
            bool used{false};
            uint32_t clientId{0};
            EngineCommand::Type cmdType{EngineCommand::Type::ParamSet};
            uint64_t lastSequence{0};
            uint64_t lastAccessCounter{0};
        };

        class RetiredSnapshotRing
        {
        public:
            bool tryPush(CompiledSnapshot* snap) noexcept;
            bool tryPop(CompiledSnapshot*& out) noexcept;

        private:
            std::array<CompiledSnapshot*, kRetiredQueueCapacity> buffer{};
            alignas(64) std::atomic<size_t> writeIdx{0};
            alignas(64) std::atomic<size_t> readIdx{0};
        };

        bool isDuplicateOrStaleCommand(uint32_t clientId, EngineCommand::Type type, uint64_t sequence) noexcept;
        void applySingleEntryRt(ParamStore& store, const CompiledEntry& entry, uint64_t sequence) noexcept;
        void upsertActiveFloatRampRt(uint32_t paramIndex,
                                     float startValue,
                                     float targetValue,
                                     ParamTaper taper,
                                     bool dbDomain,
                                     bool logDomain,
                                     float rampMs,
                                     uint64_t sequence) noexcept;
        void clearActiveFloatRampRt(uint32_t paramIndex) noexcept;
        void advanceActiveFloatRampsRt(ParamStore& store, int numSamples) noexcept;
        void retireFromAudioThread(CompiledSnapshot* snap) noexcept;

        double sampleRate{48000.0};
        RecallSafeState recallSafe;
        std::unique_ptr<CommandRing> commandRing;
        std::unique_ptr<EventRing> eventRing;
        std::unique_ptr<RetiredSnapshotRing> retiredRing;
        std::unique_ptr<std::array<EngineCommand, CommandRing::kCapacity>> blockScratch;

        std::unique_ptr<std::array<ActiveFloatRamp, kMaxActiveFloatRamps>> activeRamps;
        std::unique_ptr<std::array<ClientSequenceSlot, kMaxTrackedClients>> clientSeqSlots;
        uint64_t seqAccessClock{0};
        mutable std::atomic<uint64_t> nextCompileGen{1};

        struct LatencyAccumulator
        {
            static constexpr size_t kWindowCap = 16384;
            std::array<uint64_t, kLatencyHistogramBuckets> buckets{};
            std::vector<double> recentMs;
            uint64_t count{0};
            double maxMs{0.0};
            double lastMs{0.0};

            void record(double ms);
            RecallLatencySummary summary() const;
            void reset();
        };

        void recordAckMetricsLocked(const EngineAckEvent& ev);

        std::atomic<uint64_t> nextAckToken{1};
        mutable std::mutex ackMutex;
        std::vector<EngineAckEvent> recentAcks;
        LatencyAccumulator recallMetrics;
        LatencyAccumulator commandMetrics;

        std::atomic<uint64_t> appliedSnapshotCount{0};
        std::atomic<uint64_t> lastAppliedSample{0};
    };
} // namespace dsd
