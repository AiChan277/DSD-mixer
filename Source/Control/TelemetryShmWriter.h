#pragma once

#include "Control/TelemetryShmLayout.h"
#include "Control/LocalSecurityWin32.h"

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>

namespace dsd
{
    class AudioEngine;
}

namespace dsd::control
{
    /**
     * Publishes engine telemetry (32 channels + inputs, 22 buses, 8 outputs, 10 loudness slots,
     * and system DSP/latency counters) into a Windows shared-memory section at 60 Hz using a
     * seqlock on TelemetryHeader.sequence. Runs on its own telemetry thread (never the audio thread).
     */
    class TelemetryShmWriter
    {
    public:
        explicit TelemetryShmWriter(AudioEngine& engine,
                                    const std::string& shmNameOverride = {},
                                    int publishHz = 60);
        ~TelemetryShmWriter();

        TelemetryShmWriter(const TelemetryShmWriter&) = delete;
        TelemetryShmWriter& operator=(const TelemetryShmWriter&) = delete;

        bool start();
        void stop();
        bool isRunning() const noexcept { return running_.load(std::memory_order_acquire); }

        void setRemoteServerRunning(bool running) noexcept
        {
            remoteServerRunning_.store(running, std::memory_order_relaxed);
        }

        // Writes one telemetry frame immediately (thread-safe via writerMutex_).
        bool writeFrameNow();

        const std::string& getShmName() const noexcept { return shmName_; }
        uint32_t getVersion() const noexcept { return DSD_TELEMETRY_SHM_VERSION; }
        uint32_t getSizeBytes() const noexcept { return static_cast<uint32_t>(sizeof(TelemetryShmBlock)); }

        void* getMappingHandleForTesting() const noexcept { return mappingHandle_; }

    private:
        void runLoop();
        void populateBlock(TelemetryShmBlock& scratch) const noexcept;
        void commitSeqlockFrame(const TelemetryShmBlock& scratch) noexcept;

        AudioEngine& engine_;
        std::string shmName_;
        int publishHz_{60};
        std::atomic<bool> remoteServerRunning_{false};

        UserOnlySecurityDescriptor securityDesc_;
        void* mappingHandle_{nullptr};
        TelemetryShmBlock* mappedBlock_{nullptr};
        uint64_t nextEvenSeq_{0};

        std::mutex writerMutex_;
        std::mutex threadMutex_;
        std::condition_variable wakeCv_;
        std::atomic<bool> running_{false};
        std::thread writerThread_;
    };
} // namespace dsd::control
