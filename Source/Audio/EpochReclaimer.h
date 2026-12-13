#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

namespace dsd
{
    /** Lock-free reader / mutex-serialized writer epoch-based reclaimer (ARCH RT-2, section 4).
        Audio threads enter a ReaderGuard before loading RCU-published pointers; writer threads
        retire old pointers after swapping and free them once no active reader holds an older epoch. */
    class EpochReclaimer
    {
    public:
        static constexpr size_t kMaxReaderSlots = 64;

        EpochReclaimer()
        {
            for (auto& slot : readerEpochs)
                slot.value.store(0, std::memory_order_relaxed);
        }

        ~EpochReclaimer()
        {
            drainAll();
        }

        EpochReclaimer(const EpochReclaimer&) = delete;
        EpochReclaimer& operator=(const EpochReclaimer&) = delete;

        /** Wait-free/bounded-slot critical-section guard for audio and worker threads. */
        class ReaderGuard
        {
        public:
            explicit ReaderGuard(EpochReclaimer& owner) noexcept
                : reclaimer(owner)
            {
                slotIndex = reclaimer.enterRead(usedOverflow);
            }

            ~ReaderGuard() noexcept
            {
                reclaimer.exitRead(slotIndex, usedOverflow);
            }

            ReaderGuard(const ReaderGuard&) = delete;
            ReaderGuard& operator=(const ReaderGuard&) = delete;

        private:
            EpochReclaimer& reclaimer;
            size_t slotIndex{0};
            bool usedOverflow{false};
        };

        /** Retires an object after the caller has already published the replacement pointer
            with seq_cst ordering. Non-RT threads only (allocates in retired queue). */
        template <typename T>
        void retire(std::unique_ptr<T> obj)
        {
            if (obj == nullptr)
                return;

            auto* raw = obj.release();
            retireRaw(raw, [](void* p) { delete static_cast<T*>(p); });
        }

        void retireRaw(void* ptr, void (*deleter)(void*))
        {
            if (ptr == nullptr || deleter == nullptr)
                return;

            // Advance epoch AFTER caller replaced the published pointer so every reader
            // that entered before the swap carries an epoch strictly less than safeAfterEpoch.
            const uint64_t safeAfterEpoch = globalEpoch.fetch_add(1, std::memory_order_seq_cst) + 1;

            {
                std::lock_guard<std::mutex> lock(retireMutex);
                retired.push_back({ ptr, deleter, safeAfterEpoch });
            }

            reclaimReady();
        }

        /** Reclaims all retired objects whose readers have moved past their retirement epoch.
            Non-RT threads only. */
        size_t reclaimReady()
        {
            std::vector<RetiredItem> toDelete;

            {
                std::lock_guard<std::mutex> lock(retireMutex);
                if (retired.empty())
                    return 0;

                if (overflowReaders.load(std::memory_order_seq_cst) > 0)
                    return 0;

                uint64_t minActiveEpoch = (std::numeric_limits<uint64_t>::max)();
                for (const auto& slot : readerEpochs)
                {
                    const uint64_t val = slot.value.load(std::memory_order_seq_cst);
                    if (val != 0 && val < minActiveEpoch)
                        minActiveEpoch = val;
                }

                size_t writeIdx = 0;
                for (size_t i = 0; i < retired.size(); ++i)
                {
                    if (retired[i].safeAfterEpoch <= minActiveEpoch)
                    {
                        toDelete.push_back(retired[i]);
                    }
                    else
                    {
                        if (writeIdx != i)
                            retired[writeIdx] = retired[i];
                        ++writeIdx;
                    }
                }
                retired.resize(writeIdx);
            }

            for (const auto& item : toDelete)
                item.deleter(item.ptr);

            return toDelete.size();
        }

        /** Reclaims all retired objects unconditionally once readers have quiesced (shutdown). */
        void drainAll()
        {
            while (reclaimReady() > 0) {}

            std::vector<RetiredItem> remaining;
            {
                std::lock_guard<std::mutex> lock(retireMutex);
                remaining.swap(retired);
            }
            for (const auto& item : remaining)
                item.deleter(item.ptr);
        }

        size_t getRetiredCount() const
        {
            std::lock_guard<std::mutex> lock(retireMutex);
            return retired.size();
        }

    private:
        struct alignas(64) PaddedEpochSlot
        {
            std::atomic<uint64_t> value{0};
        };

        struct RetiredItem
        {
            void* ptr{nullptr};
            void (*deleter)(void*){nullptr};
            uint64_t safeAfterEpoch{0};
        };

        size_t enterRead(bool& outOverflow) noexcept
        {
            const size_t startIdx = std::hash<std::thread::id>{}(std::this_thread::get_id()) % kMaxReaderSlots;
            const uint64_t epoch = globalEpoch.load(std::memory_order_acquire);

            for (size_t offset = 0; offset < kMaxReaderSlots; ++offset)
            {
                const size_t idx = (startIdx + offset) % kMaxReaderSlots;
                uint64_t expected = 0;
                if (readerEpochs[idx].value.compare_exchange_strong(
                        expected, epoch, std::memory_order_seq_cst, std::memory_order_relaxed))
                {
                    outOverflow = false;
                    return idx;
                }
            }

            overflowReaders.fetch_add(1, std::memory_order_seq_cst);
            outOverflow = true;
            return 0;
        }

        void exitRead(size_t slotIndex, bool wasOverflow) noexcept
        {
            if (wasOverflow)
                overflowReaders.fetch_sub(1, std::memory_order_release);
            else
                readerEpochs[slotIndex].value.store(0, std::memory_order_release);
        }

        std::atomic<uint64_t> globalEpoch{1};
        std::atomic<uint32_t> overflowReaders{0};
        std::array<PaddedEpochSlot, kMaxReaderSlots> readerEpochs{};

        mutable std::mutex retireMutex;
        std::vector<RetiredItem> retired;
    };
} // namespace dsd
