#pragma once

#include "Params/ParamTypes.h"
#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace dsd
{
    // Central parameter store (ARCHITECTURE section 6, P-1..P-5):
    // - Flat fixed-capacity atomic value array (no relocation, lock-free reads/writes).
    // - Stable canonical string ID + dense 0-based integer index.
    // - Write source tags, monotonic sequence numbers, and lock-free dirty bitset
    //   coalesced by flushDirtyNotifications() for UI and telemetry listeners.
    class ParamStore
    {
    public:
        static constexpr size_t kMaxParams = 8192;
        static constexpr size_t kDirtyWords = kMaxParams / 64;

        class Listener
        {
        public:
            virtual ~Listener() = default;
            virtual void onParamsChanged(const std::vector<ParamChangeEvent>& changes) = 0;
        };

        ParamStore();
        ~ParamStore() = default;

        ParamStore(const ParamStore&) = delete;
        ParamStore& operator=(const ParamStore&) = delete;

        uint32_t registerParam(ParamDescriptor desc);

        uint32_t ensurePluginParam(int channel1Based,
                                   int slot1Based,
                                   int pluginParamIndex,
                                   float minValue,
                                   float maxValue,
                                   float defaultValue,
                                   const std::string& unit = {});

        std::optional<uint32_t> findIndex(const std::string& id) const;
        bool hasId(const std::string& id) const;
        std::optional<ParamDescriptor> getDescriptor(uint32_t index) const;
        std::vector<ParamDescriptor> listDescriptorsMatching(const std::string& pattern) const;
        size_t getNumParams() const noexcept { return paramCount.load(std::memory_order_acquire); }

        void linkExclusiveBoolPair(uint32_t indexA, uint32_t indexB) noexcept;

        // Wait-free indexed access (safe from audio, network, and UI threads).
        bool setFloat(uint32_t index,
                      float value,
                      ParamWriteSource source = ParamWriteSource::Internal,
                      uint64_t sequence = 0) noexcept;

        // Wait-free ramp-aware write (used by SnapshotEngine for sample-accurate dB ramps).
        bool setFloatWithRamp(uint32_t index,
                              float value,
                              float rampMs,
                              bool dbDomain,
                              ParamWriteSource source = ParamWriteSource::Snapshot,
                              uint64_t sequence = 0) noexcept;

        bool hasSampleAccurateRamp(uint32_t index) const noexcept;
        ParamType getTypeFast(uint32_t index) const noexcept;
        ParamTaper getTaperFast(uint32_t index) const noexcept;
        RecallClass getRecallClassFast(uint32_t index) const noexcept;
        ParamScope getScopeFast(uint32_t index) const noexcept;
        int getScopeIndex1BasedFast(uint32_t index) const noexcept;

        bool setBool(uint32_t index,
                     bool value,
                     ParamWriteSource source = ParamWriteSource::Internal,
                     uint64_t sequence = 0) noexcept
        {
            return setFloat(index, value ? 1.0f : 0.0f, source, sequence);
        }

        bool setInt(uint32_t index,
                    int value,
                    ParamWriteSource source = ParamWriteSource::Internal,
                    uint64_t sequence = 0) noexcept
        {
            return setFloat(index, static_cast<float>(value), source, sequence);
        }

        // Updates the stored atomic value and dirty bit without invoking the target callback
        // (used for session load or mutually exclusive sibling syncs).
        void syncValueWithoutApply(uint32_t index,
                                   float value,
                                   ParamWriteSource source = ParamWriteSource::Session,
                                   uint64_t sequence = 0) noexcept;

        float getFloat(uint32_t index) const noexcept;
        bool getBool(uint32_t index) const noexcept { return getFloat(index) >= 0.5f; }
        int getInt(uint32_t index) const noexcept;
        uint64_t getSequence(uint32_t index) const noexcept;
        ParamWriteSource getLastSource(uint32_t index) const noexcept;

        // String-ID convenience accessors (non-RT lookup).
        bool setFloatById(const std::string& id,
                          float value,
                          ParamWriteSource source = ParamWriteSource::Internal,
                          uint64_t sequence = 0);
        bool setBoolById(const std::string& id,
                         bool value,
                         ParamWriteSource source = ParamWriteSource::Internal,
                         uint64_t sequence = 0);
        bool setIntById(const std::string& id,
                        int value,
                        ParamWriteSource source = ParamWriteSource::Internal,
                        uint64_t sequence = 0);

        float getFloatById(const std::string& id, float fallback = 0.0f) const;
        bool getBoolById(const std::string& id, bool fallback = false) const;
        int getIntById(const std::string& id, int fallback = 0) const;

        // Non-audio string metadata parameters (e.g., channel/output labels).
        using StringApplyFn = void (*)(void* target, const std::string& value);
        uint32_t registerStringParam(const std::string& id,
                                     RecallClass recallClass,
                                     const std::string& defaultValue,
                                     void* applyTarget,
                                     StringApplyFn applyFn);
        bool setStringById(const std::string& id,
                           const std::string& value,
                           ParamWriteSource source = ParamWriteSource::Internal,
                           uint64_t sequence = 0);
        void syncStringWithoutApply(const std::string& id,
                                    const std::string& value,
                                    ParamWriteSource source = ParamWriteSource::Session,
                                    uint64_t sequence = 0);
        std::string getStringById(const std::string& id, const std::string& fallback = {}) const;
        std::optional<std::string> getStringParamExact(const std::string& id) const;
        std::vector<std::string> listStringParamIdsMatching(const std::string& pattern) const;

        void addListener(Listener* listener);
        void removeListener(Listener* listener);
        size_t flushDirtyNotifications();

    private:
        struct AtomicSlot
        {
            std::atomic<float> value{0.0f};
            std::atomic<uint64_t> sequence{0};
            std::atomic<uint8_t> source{0};
        };

        struct RuntimeTarget
        {
            std::atomic<void*> target{nullptr};
            std::atomic<ParamApplyFn> fn{nullptr};
            std::atomic<ParamRampApplyFn> rampFn{nullptr};
            ParamType type{ParamType::Float};
            ParamTaper taper{ParamTaper::Linear};
            RecallClass recallClass{RecallClass::Mix};
            ParamScope scope{ParamScope::Ch};
            int16_t index1Based{0};
            float minValue{0.0f};
            float maxValue{1.0f};
            std::atomic<uint32_t> exclusiveSibling{UINT32_MAX};
        };

        float normalizeAndClamp(uint32_t index, float raw) const noexcept;

        std::unique_ptr<std::array<AtomicSlot, kMaxParams>> slots;
        std::unique_ptr<std::array<RuntimeTarget, kMaxParams>> targets;
        std::array<std::atomic<uint64_t>, kDirtyWords> dirtyBits{};
        std::atomic<size_t> paramCount{0};
        std::atomic<uint64_t> internalSeqGen{1};

        mutable std::mutex registryMutex;
        std::vector<ParamDescriptor> descriptors;
        std::unordered_map<std::string, uint32_t> idToIndex;

        struct StringEntry
        {
            uint32_t paramIndex{0};
            std::string value;
            void* target{nullptr};
            StringApplyFn applyFn{nullptr};
        };
        mutable std::mutex stringMutex;
        std::unordered_map<std::string, StringEntry> stringParams;

        mutable std::mutex listenerMutex;
        std::vector<Listener*> listeners;
    };
} // namespace dsd
