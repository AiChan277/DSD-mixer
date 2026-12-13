#pragma once

#include "Params/ParamTypes.h"
#include <array>
#include <atomic>
#include <cstdint>

namespace dsd
{
    struct CompiledSnapshot;

    struct EngineCommand
    {
        enum class Type : uint8_t
        {
            ParamSet = 0,
            SnapshotRecall = 1
        };

        Type type{Type::ParamSet};
        uint64_t sequence{0};
        uint64_t ackToken{0};
        uint32_t clientId{0};
        ParamWriteSource source{ParamWriteSource::Internal};
        uint32_t paramIndex{0};
        float value{0.0f};
        float rampMs{-1.0f};
        CompiledSnapshot* snapshot{nullptr};
        int64_t enqueueQpcTicks{0};
    };

    struct EngineAckEvent
    {
        enum class Kind : uint8_t
        {
            ParamAck = 0,
            SnapshotAck = 1
        };

        Kind kind{Kind::ParamAck};
        uint64_t sequence{0};
        uint64_t ackToken{0};
        uint32_t clientId{0};
        ParamWriteSource source{ParamWriteSource::Internal};
        uint64_t appliedAtSample{0};
        int64_t enqueueQpcTicks{0};
        int64_t appliedQpcTicks{0};
        double latencyMs{0.0};
        bool duplicateIgnored{false};
        bool budgetExceeded{false};
        bool ok{true};
        uint32_t appliedCount{0};
        std::array<char, 64> presetId{};
    };

    // Bounded MPSC lock-free command ring buffer (ARCHITECTURE section 4, capacity 4096).
    // Safe for concurrent producers on network/message threads and single consumer on audio thread.
    class CommandRing
    {
    public:
        static constexpr size_t kCapacity = 4096;
        static constexpr size_t kMask = kCapacity - 1;

        CommandRing()
        {
            for (size_t i = 0; i < kCapacity; ++i)
                cells[i].turn.store(i, std::memory_order_relaxed);
        }

        bool tryPush(const EngineCommand& cmd) noexcept
        {
            size_t pos = enqueuePos.load(std::memory_order_relaxed);
            for (;;)
            {
                Cell& cell = cells[pos & kMask];
                const size_t seq = cell.turn.load(std::memory_order_acquire);
                const intptr_t diff = static_cast<intptr_t>(seq) - static_cast<intptr_t>(pos);
                if (diff == 0)
                {
                    if (enqueuePos.compare_exchange_weak(pos, pos + 1, std::memory_order_relaxed))
                    {
                        cell.data = cmd;
                        cell.turn.store(pos + 1, std::memory_order_release);
                        return true;
                    }
                }
                else if (diff < 0)
                {
                    overflowCount.fetch_add(1, std::memory_order_relaxed);
                    return false;
                }
                else
                {
                    pos = enqueuePos.load(std::memory_order_relaxed);
                }
            }
        }

        bool tryPop(EngineCommand& out) noexcept
        {
            Cell& cell = cells[dequeuePos & kMask];
            const size_t seq = cell.turn.load(std::memory_order_acquire);
            const intptr_t diff = static_cast<intptr_t>(seq) - static_cast<intptr_t>(dequeuePos + 1);
            if (diff == 0)
            {
                out = cell.data;
                cell.data.snapshot = nullptr;
                cell.turn.store(dequeuePos + kCapacity, std::memory_order_release);
                ++dequeuePos;
                return true;
            }
            return false;
        }

        uint64_t getOverflowCount() const noexcept { return overflowCount.load(std::memory_order_relaxed); }

    private:
        struct alignas(64) Cell
        {
            std::atomic<size_t> turn{0};
            EngineCommand data;
        };

        std::array<Cell, kCapacity> cells{};
        alignas(64) std::atomic<size_t> enqueuePos{0};
        alignas(64) size_t dequeuePos{0};
        std::atomic<uint64_t> overflowCount{0};
    };

    // Bounded SPSC lock-free acknowledgement / event ring buffer (audio thread -> telemetry/UI).
    class EventRing
    {
    public:
        static constexpr size_t kCapacity = 4096;
        static constexpr size_t kMask = kCapacity - 1;

        bool tryPush(const EngineAckEvent& evt) noexcept
        {
            const size_t w = writeIdx.load(std::memory_order_relaxed);
            const size_t next = (w + 1) & kMask;
            if (next == readIdx.load(std::memory_order_acquire))
            {
                overflowCount.fetch_add(1, std::memory_order_relaxed);
                return false;
            }
            buffer[w] = evt;
            writeIdx.store(next, std::memory_order_release);
            return true;
        }

        bool tryPop(EngineAckEvent& out) noexcept
        {
            const size_t r = readIdx.load(std::memory_order_relaxed);
            if (r == writeIdx.load(std::memory_order_acquire))
                return false;
            out = buffer[r];
            readIdx.store((r + 1) & kMask, std::memory_order_release);
            return true;
        }

        uint64_t getOverflowCount() const noexcept { return overflowCount.load(std::memory_order_relaxed); }

    private:
        std::array<EngineAckEvent, kCapacity> buffer{};
        alignas(64) std::atomic<size_t> writeIdx{0};
        alignas(64) std::atomic<size_t> readIdx{0};
        std::atomic<uint64_t> overflowCount{0};
    };
} // namespace dsd
