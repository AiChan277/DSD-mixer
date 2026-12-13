#pragma once

#include <atomic>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

namespace dsd
{
    class AudioEngine;

    struct UndoParamDelta
    {
        uint32_t paramIndex{0};
        float oldValue{0.0f};
        float newValue{0.0f};
    };

    struct UndoStringDelta
    {
        std::string paramId;
        std::string oldValue;
        std::string newValue;
    };

    struct UndoStep
    {
        std::string label;
        int64_t timestampMs{0};
        uint32_t coalesceParamIndex{0xFFFFFFFFu};
        std::vector<UndoParamDelta> paramDeltas;
        std::vector<UndoStringDelta> stringDeltas;

        bool hasPresetMetadata{false};
        std::string oldPresetId;
        std::string oldPresetName;
        bool oldModified{false};
        std::string newPresetId;
        std::string newPresetName;
        bool newModified{false};
    };

    struct UndoHistoryStatus
    {
        bool canUndo{false};
        bool canRedo{false};
        int undoCount{0};
        int redoCount{0};
        std::string undoLabel;
        std::string redoLabel;
    };

    /**
     * Thread-safe 200-step gesture-grouped Undo/Redo history for parameter edits and preset recalls (BCAST 10, M6-08).
     * Runs strictly on non-RT control/UI threads; execution delegates smooth transitions to SnapshotEngine.
     */
    class UndoManager
    {
    public:
        static constexpr size_t kMaxSteps = 200;
        static constexpr int64_t kGestureCoalesceWindowMs = 250;

        class ScopedSuppress
        {
        public:
            explicit ScopedSuppress(UndoManager& um) noexcept : manager(um)
            {
                manager.suppressDepth.fetch_add(1, std::memory_order_acq_rel);
            }
            ~ScopedSuppress() noexcept
            {
                manager.suppressDepth.fetch_sub(1, std::memory_order_acq_rel);
            }
            ScopedSuppress(const ScopedSuppress&) = delete;
            ScopedSuppress& operator=(const ScopedSuppress&) = delete;
        private:
            UndoManager& manager;
        };

        bool isSuppressed() const noexcept
        {
            return suppressDepth.load(std::memory_order_acquire) > 0;
        }

        void clear()
        {
            std::lock_guard<std::mutex> lock(mutex);
            undoStack.clear();
            redoStack.clear();
            stateEpoch.fetch_add(1, std::memory_order_release);
        }

        void recordSingleParamChange(uint32_t paramIndex,
                                     const std::string& label,
                                     float oldValue,
                                     float newValue,
                                     int64_t nowMs)
        {
            if (isSuppressed() || oldValue == newValue)
                return;

            std::lock_guard<std::mutex> lock(mutex);
            if (!undoStack.empty())
            {
                auto& top = undoStack.back();
                if (!top.hasPresetMetadata
                    && top.coalesceParamIndex == paramIndex
                    && top.paramDeltas.size() == 1
                    && (nowMs - top.timestampMs) <= kGestureCoalesceWindowMs)
                {
                    top.paramDeltas[0].newValue = newValue;
                    top.timestampMs = nowMs;
                    redoStack.clear();
                    stateEpoch.fetch_add(1, std::memory_order_release);
                    return;
                }
            }

            UndoStep step;
            step.label = label.empty() ? "Parameter Edit" : label;
            step.timestampMs = nowMs;
            step.coalesceParamIndex = paramIndex;
            step.paramDeltas.push_back(UndoParamDelta{ paramIndex, oldValue, newValue });
            pushStepLocked(std::move(step));
        }

        void recordStep(UndoStep step)
        {
            if (isSuppressed())
                return;
            if (step.paramDeltas.empty() && step.stringDeltas.empty() && !step.hasPresetMetadata)
                return;

            std::lock_guard<std::mutex> lock(mutex);
            pushStepLocked(std::move(step));
        }

        UndoHistoryStatus getStatus() const
        {
            std::lock_guard<std::mutex> lock(mutex);
            UndoHistoryStatus s;
            s.canUndo = !undoStack.empty();
            s.canRedo = !redoStack.empty();
            s.undoCount = static_cast<int>(undoStack.size());
            s.redoCount = static_cast<int>(redoStack.size());
            if (!undoStack.empty())
                s.undoLabel = undoStack.back().label;
            if (!redoStack.empty())
                s.redoLabel = redoStack.back().label;
            return s;
        }

        uint64_t getEpoch() const noexcept
        {
            return stateEpoch.load(std::memory_order_acquire);
        }

        // Defined in AudioEngine.cpp cleanly with access to ParamStore, SnapshotEngine, and PresetManager.
        bool undo(AudioEngine& engine, std::string& outLabel);
        bool redo(AudioEngine& engine, std::string& outLabel);

    private:
        void pushStepLocked(UndoStep step)
        {
            undoStack.push_back(std::move(step));
            while (undoStack.size() > kMaxSteps)
                undoStack.pop_front();
            redoStack.clear();
            stateEpoch.fetch_add(1, std::memory_order_release);
        }

        mutable std::mutex mutex;
        std::deque<UndoStep> undoStack;
        std::deque<UndoStep> redoStack;
        std::atomic<int> suppressDepth{0};
        std::atomic<uint64_t> stateEpoch{1};
    };
} // namespace dsd
